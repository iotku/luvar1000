// The library of the server as a tree
#include "client.h"
#include "page.h"
#include "system.h"
#include "NavidromeAudioMuse.h"
#include "NavidromeBrowserEnqueue.h"
#include "NavidromeBrowserModel.h"
#include "NavidromeGuids.h"
#include "NavidromeLastFm.h"
#include "NavidromeLibraryPlatform.h"
#include "NavidromeOfflineCache.h"
#include "NavidromePlaylistSync.h"
#include "NavidromeSdkGlue.h"
#include "NavidromeSettings.h"
#include "SubsonicParsers.h"
#include <SDK/album_art_helpers.h>
#include <algorithm>
#include <fcntl.h>
#include <mutex>
#include <pwd.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

namespace core = navidrome;

namespace lv::navidrome {
namespace {
using core::BrowserNode;
using node_ptr = std::shared_ptr<const BrowserNode>; // never changed once it is in the tree: several threads read it
using std::to_string;

class browser;
std::mutex g_open_mutex;
std::set<browser*> g_open;

// Runs it in the main thread and waits
void in_main_thread(std::function<void()> what, abort_callback& abort) {
    struct shared { pfc::event done; std::exception_ptr error; };
    const auto state = std::make_shared<shared>();
    fb2k::inMainThread([state, what = std::move(what)] {
        try { what(); } catch (...) { state->error = std::current_exception(); }
        state->done.set_state(true);
    });
    abort.waitForEvent(state->done);
    if (state->error) std::rethrow_exception(state->error);
}

std::string detail_of(const core::NodeDisplay& all, const BrowserNode& node, const BrowserNode* above) {
    std::string out;
    const auto add = [&](const std::string& part) { if (!part.empty()) out += (out.empty() ? "" : "  ") + part; };
    if (core::songRowShowsArtist(node, above) || node.type == BrowserNode::Playlist || node.type == BrowserNode::Genre) add(all.subtitle);
    add(all.ratingStars);
    add(all.bookmarkText);
    add(all.infoText);
    return out;
}

// Saves the original file of a song, without ever replacing one. Says what went wrong
std::string download(const BrowserNode& song, const std::string& folder) {
    const std::string name = core::downloadFileName(song);
    const size_t dot = song.suffix.empty() ? name.size() : name.size() - song.suffix.size() - 1;
    std::string path = folder + "/" + name;
    int file = -1;
    for (int i = 2; (file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644)) < 0; ++i) {
        if (errno != EEXIST || i > 999) return path + ": " + strerror(errno);
        path = folder + "/" + name.substr(0, dot) + " (" + to_string(i) + ")" + name.substr(dot);
    }
    std::string problem;
    request what;
    what.url = core::libraryCore().downloadURL(song.id);
    what.headers = core::cfg_custom_headers.get().c_str();
    what.to = [&](const char* data, size_t size) {
        while (size) {
            const ssize_t written = write(file, data, size);
            if (written < 0 && errno == EINTR) continue;
            if (written < 0) throw std::runtime_error(strerror(errno));
            data += written;
            size -= size_t(written);
        }
    };
    const answer got = send(what);
    if (!got.error.ok()) problem = got.error.message;
    else if (got.type.starts_with("application/json") || got.type.starts_with("text/xml") || got.type.starts_with("application/xml")) problem = "the server refused"; // Subsonic says 200 for its errors too
    if (close(file) && problem.empty()) problem = strerror(errno);
    if (!problem.empty()) unlink(path.c_str());
    return problem;
}

class browser : public luvar::tree_instance {
public:
    explicit browser(luvar::tree_host::ptr host) : host_(std::move(host)) {
        std::lock_guard lock(g_open_mutex);
        g_open.insert(this);
    }
    ~browser() {
        std::lock_guard lock(g_open_mutex);
        g_open.erase(this);
    }
    void reload() {
        { std::lock_guard lock(mutex_); again_.clear(); }
        host_->refresh_row("");
    }

    void get_rows(const char* below, const char* search, luvar::row_sink& to, abort_callback& abort) override {
        const give_up_with scope(abort);
        const std::string parent = *below ? below : core::isSearchQuery(search) ? "s" : "b"; // two trees that do not mix up their rows
        const node_ptr above = node(parent);
        for (const auto& [id, node] : rows(parent, above, search, abort)) {
            core::NodeDisplay all = core::nodeDisplay(*node);
            if (node->starred && node->type != BrowserNode::Category && all.name.starts_with("★ "))
                all.name.erase(0, std::strlen("★ ")); // the player draws that one
            const std::string detail = detail_of(all, *node, above.get());
            luvar::row row;
            row.id = id.c_str();
            row.text = all.name.c_str();
            row.detail = detail.c_str();
            row.picture = node->coverArtId.c_str();
            if (!core::isLeaf(*node)) row.flags |= luvar::row_opens;
            if (parent == "s") row.flags |= luvar::row_open;
            if (node->type == BrowserNode::Error) row.flags |= luvar::row_problem;
            else if (node->type != BrowserNode::Loading && (node->type != BrowserNode::Song || !node->id.empty())) row.flags |= luvar::row_plays;
            if (node->starred) row.flags |= luvar::row_starred;
            to.add(row);
        }
    }

    void get_tracks(const char* const* ids, size_t count, metadb_handle_list_ref out, abort_callback& abort) override {
        const give_up_with scope(abort);
        std::string error;
        const auto songs = core::collectSelectionSongs(core::libraryClient(), copies(nodes(ids, count)), &error);
        abort.check();
        if (!error.empty()) NAVIDROME_WARN("UI", "tracks: " + error);
        const bool reloads = core::shouldReloadAfterEmptyCollect(!songs.empty(), !error.empty(), core::browserTreeIsStale(loaded_at_, core::browserNowMs()));
        const std::string problem = core::queueProblemMessage(!songs.empty(), error, reloads);
        if (reloads) reload();
        if (songs.empty()) throw std::runtime_error(problem);
        if (!problem.empty()) fb2k::inMainThread([problem] { core::showBrowserQueueError(problem); });

        std::map<std::string, std::string> stations;
        if (std::any_of(songs.begin(), songs.end(), [](const auto& s) { return s->type == BrowserNode::Radio; }))
            for (const auto& s : core::libraryCore().getRadioStations(error)) stations[s.id] = s.streamUrl;
        const auto tracks = std::make_shared<metadb_handle_list>(); // shared: if we give up, the main thread may still be at it
        in_main_thread([tracks, songs, stations] {
            *tracks = core::makeTrackHandles(songs, [&](const std::string& id) {
                const auto at = stations.find(id);
                return at == stations.end() ? std::string() : at->second;
            });
        }, abort);
        out.add_items(*tracks);
    }

    album_art_data::ptr get_picture(const char* picture, uint32_t pixels, abort_callback& abort) override {
        int size = 64; // few sizes, so that the cache has them
        while (size < 1024 && uint32_t(size) < pixels) size *= 2;
        const auto bytes = core::libraryFetchCover(picture, size, abort);
        if (bytes.empty()) return nullptr;
        return album_art_data_impl::g_create(bytes.data(), bytes.size());
    }

    void get_menu(const char* const* ids, size_t count, luvar::menu_sink& to) override {
        const auto chosen = nodes(ids, count);
        const auto any = [&](auto... types) { return std::any_of(chosen.begin(), chosen.end(), [&](const auto& n) { return ((n->type == types) || ...); }); };
        const auto one = [&](auto type) { return chosen.size() == 1 && chosen[0]->type == type; };
        const auto off = [](bool on) { return on ? 0u : uint32_t(luvar::menu_off); };
        const auto line = [&] { to.add("", "", luvar::menu_separator); };
        const bool some = !chosen.empty(), songs = any(BrowserNode::Song);

        if (one(BrowserNode::Song) && chosen[0]->bookmarkPositionMs > 0) to.add("resume", (tr("Play Now") + ("  " + core::nodeDisplay(*chosen[0]).bookmarkText)).c_str());
        to.add("mix", tr("Instant Mix"), off(some && core::isSimilarEligible(*chosen[0])));
        if (core::audioMuseSettings().configured()) {
            to.add("alchemy", tr("Song Alchemy (AudioMuse-AI)"), off(any(BrowserNode::Song, BrowserNode::Artist)));
            to.add("smart_fade", tr("Smart Fade (AudioMuse-AI)"), off(songs));
        }
        to.add("artist_info", tr("Artist Info"), off(some && chosen[0]->type == BrowserNode::Artist));
        to.add("album_info", tr("Album Info"), off(some && !core::albumInfoTarget(*chosen[0]).albumId.empty()));
        line();
        const bool stars = any(BrowserNode::Song, BrowserNode::Album, BrowserNode::Artist);
        to.add("star", tr("Star"), off(stars));
        to.add("unstar", tr("Unstar"), off(stars));
        to.add("no_bookmark", tr("Remove Bookmark"), off(songs));
        to.begin(tr("Rating"));
        std::string text;
        for (int i = 0; i <= 5; ++i) {
            to.add(("rate" + to_string(i)).c_str(), i ? text.c_str() : tr("None"), off(songs));
            text += "★";
        }
        to.end();
        line();
        to.begin(tr("Add to Navidrome Playlist"));
        {
            std::lock_guard lock(mutex_);
            for (const auto& p : playlists_) to.add(("add_to:" + p.id).c_str(), p.name.c_str(), off(some));
            if (playlists_.empty()) to.add("", listing_ ? tr("Loading…") : tr("No playlists on server"), luvar::menu_off);
        }
        line();
        to.add("new_playlist", tr("New Playlist…"), off(some));
        to.end();
        to.add("remove", tr("Remove from Playlist"), off(!in_playlist(ids, count).places.empty()));
        to.add("rename", tr("Rename Playlist…"), off(one(BrowserNode::Playlist)));
        to.add("delete", tr("Delete Playlist…"), off(one(BrowserNode::Playlist)));
        line();
        to.add("new_radio", tr("New Radio Station…"));
        to.add("edit_radio", tr("Edit Radio Station…"), off(one(BrowserNode::Radio)));
        to.add("delete_radio", tr("Delete Radio Station…"), off(one(BrowserNode::Radio)));
        line();
        to.add("subscribe", tr("Subscribe to Podcast…"));
        to.add("unsubscribe", tr("Unsubscribe from Podcast…"), off(one(BrowserNode::PodcastChannel)));
        line();
        to.add("send", tr("Send Active Playlist to Navidrome"));
        to.add("random", tr("Random Mix"));
        to.add("download", tr("Download Original Files…"), off(some));
        to.add("offline", tr("Make Available Offline"), off(some));
        to.add("no_offline", tr("Remove Offline Copy"), off(some));
        line();
        to.add("refresh", tr("Refresh"));
        list_playlists(); // for the next time
    }

    void menu_command(const char* command, const char* const* ids, size_t count) override {
        const std::string what = command;
        const auto chosen = nodes(ids, count);
        const node_ptr first = chosen.empty() ? nullptr : chosen[0];
        const std::vector<std::string> rows(ids, ids + count);
        if (what == "refresh") reload();
        else if (what == "new_radio") station(tr("New Radio Station"), {}, false);
        else if (what == "subscribe") {
            ask_text(tr("Subscribe to Podcast"), tr("Podcast RSS feed URL:"), "", [self = ref(), this](const std::string& url) {
                if (url.empty()) return fail(tr("A feed URL is required"));
                change("subscribe to podcast", [url](std::string& error) { core::libraryCore().createPodcastChannel(url, error); return std::string(tr("Subscribed")); }, [this] { refresh(BrowserNode::CatPodcasts); });
            });
        } else if (what == "send") send_active();
        else if (what == "random") {
            host_->status(tr("Fetching random mix…"));
            in_background(ref(), "random mix", [] {
                std::string error;
                auto songs = core::fetchRandomMix(core::libraryClient(), 100, error);
                return std::pair(std::move(songs), error);
            }, [this](const auto& r) {
                if (!r.second.empty()) return fail(trf("Error: {0}", {r.second}));
                if (r.first.empty()) return fail(tr("No tracks found"));
                enqueue(r.first);
            });
        }
        if (!first) return;
        if (what == "resume") {
            enqueue(copies({first}));
        } else if (what == "mix") core::startInstantMix(copies({first})[0]);
        else if (what == "alchemy" || what == "smart_fade") {
            std::string label;
            if (what == "alchemy") {
                if (auto seeds = core::audiomuse::seedsFromNodes(copies(chosen), label); !seeds.empty()) core::audioMuseAlchemy(std::move(seeds), std::move(label));
            } else if (auto songs = core::audiomuse::smartFadeIdsFromNodes(copies(chosen), label); !songs.empty()) core::audioMuseSmartFade(std::move(songs), std::move(label));
        } else if (what == "artist_info" || what == "album_info") info(*first, what == "artist_info");
        else if (what == "star" || what == "unstar") {
            mark(rows, "star", [](const BrowserNode& n) { return n.type == BrowserNode::Song || n.type == BrowserNode::Album || n.type == BrowserNode::Artist; },
                [on = what == "star"](const auto& targets) { return core::applyStarredToNodes(core::libraryClient(), targets, on).error; }, what == "star" ? "Starred {0} item(s)" : "Unstarred {0} item(s)");
        } else if (what.starts_with("rate")) {
            mark(rows, "rate", [](const BrowserNode& n) { return n.type == BrowserNode::Song; },
                [stars = std::atoi(what.c_str() + 4)](const auto& targets) { return core::applyRatingToNodes(core::libraryClient(), targets, stars).error; }, "Rated {0} song(s)");
        } else if (what == "no_bookmark") {
            mark(rows, "remove bookmark", [](const BrowserNode& n) { return n.type == BrowserNode::Song; }, [](const auto& targets) {
                std::string error, one;
                for (const auto& n : targets) {
                    one.clear();
                    if (core::libraryCore().deleteBookmark(n->id, one)) n->bookmarkPositionMs = 0;
                    else if (error.empty()) error = one;
                }
                return error;
            }, "Removed {0} bookmark(s)", [this] { refresh(BrowserNode::CatBookmarks); });
        } else if (what.starts_with("add_to:")) {
            const std::string playlist = what.substr(7);
            std::string name;
            {
                std::lock_guard lock(mutex_);
                for (const auto& p : playlists_) if (p.id == playlist) name = p.name;
            }
            host_->status(tr("Resolving tracks…"));
            change("add to playlist", [playlist, name, chosen](std::string& error) {
                const auto songs = core::collectSelectionSongs(core::libraryClient(), copies(chosen), &error);
                std::vector<std::string> songs_ids;
                for (const auto& s : songs) if (!s->id.empty() && s->type == BrowserNode::Song) songs_ids.push_back(s->id);
                if (songs_ids.empty() && error.empty()) error = tr("No tracks in the selection");
                if (error.empty()) core::libraryCore().addToPlaylist(playlist, songs_ids, error);
                return trf("Added {0} track(s) to \"{1}\"", {to_string(songs_ids.size()), name});
            }, [this, playlist] { refresh_playlist(playlist); });
        } else if (what == "new_playlist") {
            ask_text(tr("New Navidrome playlist"), tr("Name for the new playlist:"), "", [self = ref(), this, chosen](const std::string& name) {
                if (name.empty()) return;
                host_->status(tr("Resolving tracks…"));
                change("new playlist", [name, chosen](std::string& error) {
                    const auto songs = core::collectSongIdsDeep(core::libraryClient(), copies(chosen));
                    core::libraryCore().createPlaylist(name, songs, error);
                    return trf("Created \"{0}\" ({1} track(s))", {name, to_string(songs.size())});
                }, [this] { refresh(BrowserNode::CatPlaylists); });
            });
        } else if (what == "remove") {
            const auto from = in_playlist(ids, count);
            if (from.places.empty()) return;
            host_->status(tr("Removing…"));
            change("remove from playlist", [from](std::string& error) {
                core::libraryCore().removeFromPlaylist(from.id, from.places, error);
                return trf("Removed {0} track(s) from \"{1}\"", {to_string(from.places.size()), from.name});
            }, [this, from] { refresh_playlist(from.id); });
        } else if (what == "rename" && first->type == BrowserNode::Playlist) {
            ask_text(tr("Rename playlist"), tr("New name:"), first->displayName, [self = ref(), this, first](const std::string& name) {
                if (name.empty() || name == first->displayName) return;
                change("rename playlist", [first, name](std::string& error) { core::libraryCore().renamePlaylist(first->id, name, error); return trf("Renamed to \"{0}\"", {name}); }, [this] { refresh(BrowserNode::CatPlaylists); });
            });
        } else if (what == "delete" && first->type == BrowserNode::Playlist) {
            ask_yes(tr("Delete playlist"), trf("Delete \"{0}\" from the server?\r\n\r\nThe playlist is removed for every client. The tracks themselves are not touched.", {first->displayName}),
                [self = ref(), this, first] {
                    change("delete playlist", [first](std::string& error) { core::libraryCore().deletePlaylist(first->id, error); return trf("Deleted \"{0}\"", {first->displayName}); }, [this] { refresh(BrowserNode::CatPlaylists); });
                });
        } else if (what == "edit_radio" && first->type == BrowserNode::Radio) {
            in_background(ref(), "radio stations", [id = first->id] {
                std::string error;
                core::RadioStation found;
                for (const auto& s : core::libraryCore().getRadioStations(error)) if (s.id == id) found = s;
                return std::pair(found, error);
            }, [this](const auto& r) {
                if (r.first.id.empty()) fail(trf("Failed: {0}", {r.second.empty() ? tr("unknown error") : r.second}));
                else station(tr("Edit Radio Station"), r.first, true);
            });
        } else if (what == "delete_radio" && first->type == BrowserNode::Radio) {
            ask_yes(tr("Delete radio station"), trf("Delete \"{0}\" from the server?\r\n\r\nThe station is removed for every client.", {first->displayName}), [self = ref(), this, first] {
                change("delete radio station", [first](std::string& error) { core::libraryCore().deleteRadioStation(first->id, error); return trf("Deleted \"{0}\"", {first->displayName}); }, [this] { refresh(BrowserNode::CatRadio); });
            });
        } else if (what == "unsubscribe" && first->type == BrowserNode::PodcastChannel) {
            ask_yes(tr("Unsubscribe from podcast"), trf("Unsubscribe from \"{0}\"?\r\n\r\nDownloaded episodes are removed from the server.", {first->displayName}), [self = ref(), this, first] {
                change("unsubscribe from podcast", [first](std::string& error) { core::libraryCore().deletePodcastChannel(first->id, error); return trf("Unsubscribed from \"{0}\"", {first->displayName}); }, [this] { refresh(BrowserNode::CatPodcasts); });
            });
        } else if (what == "offline" || what == "no_offline") {
            host_->status(tr("Resolving tracks…"));
            in_background(ref(), "offline", [chosen] {
                std::string error;
                auto songs = core::collectSelectionSongs(core::libraryClient(), copies(chosen), &error);
                return std::pair(std::move(songs), error);
            }, [this, make = what == "offline"](const auto& r) {
                if (r.first.empty()) return fail(r.second.empty() ? tr("No tracks found") : trf("Error: {0}", {r.second}));
                host_->status("");
                if (make) core::makeNodesAvailableOffline(r.first);
                else core::removeNodesOfflineCopies(r.first);
            });
        } else if (what == "download") {
            const passwd* user = getpwuid(getuid()); // the main thread is the only one that asks
            ask_folder(tr("Download Original Files…"), user ? std::string(user->pw_dir) + "/Music" : "", [self = ref(), this, chosen](const std::string& folder) { download_to(folder, chosen); });
        }
    }

private:
    using list = std::vector<std::pair<std::string, node_ptr>>;
    struct place { std::string parent; node_ptr node; };

    service_ptr_t<service_base> ref() { return this; }
    void fail(const std::string& text) { host_->status(text.c_str(), true); }
    void enqueue(const std::vector<core::BrowserNodePtr>& nodes) {
        std::string status;
        core::enqueueBrowserNodes(nodes, true, true, nullptr, status);
        host_->status(status.c_str());
    }

    static std::vector<core::BrowserNodePtr> copies(const std::vector<node_ptr>& from) { // for the core, which may change them
        std::vector<core::BrowserNodePtr> out;
        for (const auto& n : from) out.push_back(std::make_shared<BrowserNode>(*n));
        return out;
    }
    node_ptr node(const std::string& id) {
        std::lock_guard lock(mutex_);
        const auto at = places_.find(id);
        return at == places_.end() ? nullptr : at->second.node;
    }
    std::vector<node_ptr> nodes(const char* const* ids, size_t count) {
        std::vector<node_ptr> out;
        for (size_t i = 0; i < count; ++i) if (auto n = node(ids[i])) out.push_back(std::move(n));
        return out;
    }

    static std::string root_summary(const std::vector<core::BrowserNodePtr>& found) { // not "0 artists" if they are hidden
        const bool any = std::any_of(found.begin(), found.end(), [](const auto& n) { return n->type == BrowserNode::Artist || n->type == BrowserNode::Library; });
        return any ? core::rootLoadSummary(found) : std::string();
    }
    list rows(const std::string& parent, const node_ptr& above, const std::string& search, abort_callback& abort) {
        const bool top = parent == "b" || parent == "s";
        {
            std::lock_guard lock(mutex_);
            if (const auto at = lists_.find(parent); again_.erase(parent) && at != lists_.end()) { // only their labels changed
                list out;
                for (const auto& id : at->second) if (const auto p = places_.find(id); p != places_.end()) out.emplace_back(id, p->second.node);
                return out;
            }
        }
        if (!top && !above) throw std::runtime_error(trf("Error: {0}", {tr("unknown error")})); // of a tree that is no longer there
        std::string error;
        std::vector<core::BrowserNodePtr> found;
        if (above && above->childrenLoaded) found = above->children; // the groups of a search
        else {
            found = parent == "b" ? core::buildRootNodes(core::libraryClient(), error)
                  : parent == "s" ? core::searchNodes(core::libraryClient(), search, error)
                                  : core::fetchChildren(core::libraryClient(), *above, error);
            abort.check();
            if (top) host_->status(!error.empty() ? "" : parent == "s" ? core::searchSummary(found).c_str() : root_summary(found).c_str());
            if (!error.empty()) {
                NAVIDROME_WARN("UI", "browser: " + error);
                throw std::runtime_error(trf("Error: {0}", {error}));
            }
            core::markOfflineAvailability(found);
            if (top) core::syncBrowserNodesToPlaylists(found);
            if (parent == "b") {
                loaded_at_ = core::browserNowMs();
                list_playlists();
            }
        }

        list out;
        std::set<std::string> now;
        for (const auto& n : found) {
            const std::string id = parent + "/" + core::percentEncode(core::browserNodeKey(*n));
            std::string different = id;
            for (int i = 2; !now.insert(different).second; ++i) different = id + "+" + to_string(i); // a playlist can have a song twice
            out.emplace_back(different, n);
        }
        std::lock_guard lock(mutex_);
        const auto gone = [&](const std::string& id) { return !now.contains(id.substr(0, id.find('/', parent.size() + 1))); };
        const auto clean = [&](auto& map) {
            for (auto at = map.lower_bound(parent + "/"); at != map.end() && at->first.starts_with(parent + "/");) at = gone(at->first) ? map.erase(at) : std::next(at);
        };
        clean(places_);
        clean(lists_);
        auto& ids = lists_[parent];
        ids.clear();
        for (const auto& [id, n] : out) {
            places_[id] = {parent, n};
            ids.push_back(id);
        }
        return out;
    }

    // The playlist that the first of these songs is in, and the places of all that are in it
    struct songs_of { std::string id, name; std::vector<int> places; };
    songs_of in_playlist(const char* const* ids, size_t count) {
        std::lock_guard lock(mutex_);
        std::string parent;
        songs_of out;
        for (size_t i = 0; i < count; ++i) {
            const auto at = places_.find(ids[i]);
            if (at == places_.end() || at->second.node->type != BrowserNode::Song) continue;
            const auto above = places_.find(at->second.parent);
            if (above == places_.end() || above->second.node->type != BrowserNode::Playlist || (!parent.empty() && parent != above->first)) continue;
            parent = above->first;
            out.id = above->second.node->id;
            out.name = above->second.node->displayName;
            const auto& all = lists_[parent];
            out.places.push_back(int(std::find(all.begin(), all.end(), at->first) - all.begin()));
        }
        return out;
    }

    void refresh(BrowserNode::CategoryKind kind) {
        BrowserNode category;
        category.type = BrowserNode::Category;
        category.category = kind;
        host_->refresh_row(("b/" + core::percentEncode(core::browserNodeKey(category))).c_str());
        if (kind == BrowserNode::CatPlaylists) list_playlists();
    }
    void refresh_playlist(const std::string& id) {
        std::vector<std::string> rows;
        {
            std::lock_guard lock(mutex_);
            for (const auto& [row, p] : places_) if (p.node->type == BrowserNode::Playlist && p.node->id == id) rows.push_back(row);
        }
        for (const auto& row : rows) host_->refresh_row(row.c_str());
    }
    void list_playlists() {
        {
            std::lock_guard lock(mutex_);
            if (std::exchange(listing_, true)) return;
        }
        std::thread([self = ref(), this] {
            std::string error;
            std::vector<core::Playlist> all;
            core::dbg::runGuarded("UI", "playlists", [&] { all = core::libraryCore().getPlaylists(error); });
            std::lock_guard lock(mutex_);
            listing_ = false;
            if (error.empty()) playlists_ = std::move(all);
        }).detach();
    }

    // Has the server do something, and then shows what is different
    // how() returns what to say then
    void change(const char* what, std::function<std::string(std::string&)> how, std::function<void()> then) {
        in_background(ref(), what, [what, how = std::move(how)] {
            std::string error;
            std::string done = how(error);
            if (!error.empty()) NAVIDROME_WARN("UI", std::string(what) + " failed: " + error);
            return std::pair(std::move(done), error);
        }, [this, then = std::move(then)](const auto& r) {
            if (!r.second.empty()) return fail(trf("Failed: {0}", {r.second}));
            host_->status(r.first.c_str());
            then();
        });
    }

    // The same for something that rows show. how() changes copies of their nodes, which then take their place
    void mark(const std::vector<std::string>& ids, const char* what, bool (*suits)(const BrowserNode&),
              std::function<std::string(const std::vector<core::BrowserNodePtr>&)> how, const char* says, std::function<void()> then = nullptr) {
        std::vector<std::string> rows;
        std::vector<core::BrowserNodePtr> targets;
        for (const auto& id : ids)
            if (const auto n = node(id); n && suits(*n)) {
                rows.push_back(id);
                targets.push_back(std::make_shared<BrowserNode>(*n));
            }
        if (targets.empty()) return;
        in_background(ref(), what, [what, targets, how = std::move(how)] {
            const std::string error = how(targets);
            if (!error.empty()) NAVIDROME_WARN("UI", std::string(what) + " failed: " + error);
            return error;
        }, [this, rows, targets, says, then = std::move(then)](const std::string& error) {
            std::set<std::string> parents;
            {
                std::lock_guard lock(mutex_);
                for (size_t i = 0; i < rows.size(); ++i)
                    if (const auto at = places_.find(rows[i]); at != places_.end()) {
                        at->second.node = targets[i];
                        parents.insert(at->second.parent);
                    }
                again_.insert(parents.begin(), parents.end());
            }
            for (const auto& p : parents) host_->refresh_row(p == "b" || p == "s" ? "" : p.c_str());
            if (then) then();
            if (!error.empty()) fail(trf("Error: {0}", {error}));
            else host_->status(trf(says, {to_string(targets.size())}).c_str());
        });
    }

    void station(const char* title, const core::RadioStation& now, bool exists) {
        ask_station(title, now, [self = ref(), this, exists](const core::RadioStation& s) {
            change("radio station", [s, exists](std::string& error) {
                if (exists) core::libraryCore().updateRadioStation(s.id, s.streamUrl, s.name, s.homePageUrl, error);
                else core::libraryCore().createRadioStation(s.streamUrl, s.name, s.homePageUrl, error);
                return trf(exists ? "Updated \"{0}\"" : "Created \"{0}\"", {s.name});
            }, [this] { refresh(BrowserNode::CatRadio); });
        });
    }

    void info(const BrowserNode& of, bool artist) {
        const auto album = core::albumInfoTarget(of);
        struct result { std::string title, text, url, error; };
        host_->status(artist ? tr("Fetching artist info…") : tr("Fetching album info…"));
        in_background(ref(), "info", [artist, album, id = of.id, name = of.displayName] {
            result r;
            if (artist) {
                const auto got = core::artistInfoForDisplay(id, name, r.error);
                r = {name, core::formatArtistBiography(got), got.lastFmUrl, r.error};
            } else {
                const auto got = core::libraryClient().getAlbumInfo(album.albumId, r.error);
                r = {album.title, core::formatAlbumNotes(got), got.lastFmUrl, r.error};
            }
            return r;
        }, [this](const result& r) {
            if (!r.error.empty()) return fail(trf("Error: {0}", {r.error}));
            host_->status("");
            show_text(r.title, "", r.url.empty() ? r.text : r.text + "\n\n" + r.url);
        });
    }

    void send_active() {
        const auto active = core::collectActivePlaylistIds();
        if (!active.hasPlaylist) return fail(tr("No active playlist"));
        if (active.songIds.empty()) return fail(tr("No Navidrome tracks in the active playlist"));
        host_->status(tr("Uploading playlist…"));
        change("send playlist", [active](std::string& error) {
            core::libraryCore().createPlaylist(active.name, active.songIds, error);
            return core::sentPlaylistSummary(active.name, active.songIds.size(), active.skipped);
        }, [this] { refresh(BrowserNode::CatPlaylists); });
    }

    void download_to(const std::string& folder, const std::vector<node_ptr>& chosen) {
        struct stat there;
        if (stat(folder.c_str(), &there) || !S_ISDIR(there.st_mode)) return fail(folder + ": " + strerror(ENOTDIR));
        struct result { size_t done = 0, failed = 0; std::string error; };
        host_->status(tr("Resolving tracks…"));
        in_background(ref(), "download", [host = host_, folder, chosen] {
            result r;
            const auto songs = core::collectSelectionSongs(core::libraryClient(), copies(chosen), &r.error);
            size_t at = 0;
            for (const auto& song : songs) {
                host->status(trf("Downloading {0}/{1}…", {to_string(++at), to_string(songs.size())}).c_str());
                if (song->type != BrowserNode::Song || song->id.empty()) continue;
                const std::string problem = download(*song, folder);
                ++(problem.empty() ? r.done : r.failed);
                if (!problem.empty()) NAVIDROME_WARN("UI", "download: " + problem);
            }
            return r;
        }, [this](const result& r) {
            if (!r.done && !r.failed) fail(r.error.empty() ? tr("No tracks found") : trf("Error: {0}", {r.error}));
            else host_->status(core::downloadSummary(r.done, r.failed).c_str(), r.failed > 0);
        });
    }

    const luvar::tree_host::ptr host_;
    std::atomic<long long> loaded_at_ = 0;
    std::mutex mutex_; // for what follows
    std::map<std::string, place> places_;                 // by row: the path of keys from the top
    std::map<std::string, std::vector<std::string>> lists_; // the rows below each, in order
    std::set<std::string> again_;                          // lists that need no server the next time
    std::vector<core::Playlist> playlists_;
    bool listing_ = false;
};

class browser_tree : public luvar::tree {
public:
    const char* get_name() override { return tr("Navidrome Browser"); }
    GUID get_guid() override { return core::guids::winUiElementBrowser; }
    luvar::tree_instance::ptr open(luvar::tree_host::ptr host) override { return fb2k::service_new<browser>(std::move(host)); }
};
service_factory_single_t<browser_tree> g_browser;
} // namespace

void reload_browsers() {
    fb2k::inMainThread([] { // where they are also closed
        std::vector<service_ptr_t<browser>> open;
        {
            std::lock_guard lock(g_open_mutex);
            for (auto* b : g_open) open.emplace_back(b);
        }
        for (const auto& b : open) b->reload();
    });
}
} // namespace lv::navidrome
