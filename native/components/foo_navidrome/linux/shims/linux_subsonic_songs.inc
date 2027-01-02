// Included into SubsonicCore.cpp on Linux in place of upstream's buffered getAllSongs / getAllSongsCached.
// Streams pages in batches of kParallelPages (4 pages = ~2 MB instead of buffering all ~200 MB in RAM),
// streams snapshots directly to/from disk, and avoids keeping a permanent ~225 MB copy in m_songsData.

std::vector<Song> SubsonicCore::fetchAllSongsStreaming(
        std::string& outError, int pageSize, long long expected,
        const std::function<void(const std::string&)>& onPage) {
    auto pageURL = [&](const std::string& folderId, int offset) {
        const std::string params = "query=&artistCount=0&albumCount=0&songCount=" +
                                   std::to_string(pageSize) +
                                   "&songOffset=" + std::to_string(offset);
        return buildURL("search3.view", appendMusicFolderParam(params, folderId));
    };
    auto fetch = [&](const std::string& folderId) -> std::vector<Song> {
        std::vector<Song> result;
        std::unordered_set<std::string> seen;
        if (folderId.empty() && expected > 0) {
            const auto hint = static_cast<std::size_t>(expected);
            result.reserve(hint);
            seen.reserve(hint);
        }

        const int parallelPages = (folderId.empty() && expected > pageSize)
            ? static_cast<int>((expected + pageSize - 1) / pageSize) : 0;

        int page = 0;
        while (page < parallelPages) {
            const int batch = (std::min)(kParallelPages, parallelPages - page);
            std::vector<HttpResult> group(static_cast<std::size_t>(batch));
            std::vector<std::thread> workers;
            workers.reserve(static_cast<std::size_t>(batch));
            for (int i = 0; i < batch; ++i)
                workers.emplace_back([&, i, offset = (page + i) * pageSize] {
                    group[static_cast<std::size_t>(i)] = getWithRetry(pageURL(folderId, offset));
                });
            for (auto& w : workers) w.join();

            bool done = false;
            for (int i = 0; i < batch; ++i) {
                auto& r = group[static_cast<std::size_t>(i)];
                m_lastError = r.error;
                if (!r.error.ok()) {
                    outError = r.error.message;
                    return {};
                }
                if (r.body.empty()) return {};
                auto root = checkResponse(r.body, outError);
                if (root.isNull()) return {};

                int pageCount = 0;
                bool anyNew = false;
                for (auto* s : root["searchResult3"]["song"].items()) {
                    ++pageCount;
                    Song so = parseSong(*s);
                    if (!so.id.empty() && !seen.insert(so.id).second) continue;
                    anyNew = true;
                    result.push_back(std::move(so));
                }
                if (onPage) onPage(r.body);
                r.body.clear();
                r.body.shrink_to_fit();
                if (pageCount < pageSize) { done = true; break; }
                if (!anyNew) {
                    NAVIDROME_WARN("API", "getAllSongs: server repeated a page at offset " +
                                   std::to_string((page + i) * pageSize) + " — stopping at " +
                                   std::to_string(result.size()) + " songs");
                    done = true;
                    break;
                }
            }
            page += batch;
            if (done) return result;
        }

        for (int offset = page * pageSize;; offset += pageSize) {
            std::string body = httpGet(pageURL(folderId, offset), outError);
            if (body.empty()) return {};
            auto root = checkResponse(body, outError);
            if (root.isNull()) return {};

            int pageCount = 0;
            bool anyNew = false;
            for (auto* s : root["searchResult3"]["song"].items()) {
                ++pageCount;
                Song so = parseSong(*s);
                if (!so.id.empty() && !seen.insert(so.id).second) continue;
                anyNew = true;
                result.push_back(std::move(so));
            }
            if (onPage) onPage(body);
            if (pageCount < pageSize) break;
            if (!anyNew) {
                NAVIDROME_WARN("API", "getAllSongs: server repeated a page at offset " +
                               std::to_string(offset) + " — stopping at " +
                               std::to_string(result.size()) + " songs");
                break;
            }
        }
        return result;
    };

    auto songs = mergeFanOut<Song>(activeMusicFolderIds(), fetch,
                                   [](const Song& s) { return s.id; });
    if (!outError.empty()) return {};
    NAVIDROME_LOG("API", "getAllSongs: " + std::to_string(songs.size()) + " songs");
    return songs;
}

std::vector<Song> SubsonicCore::getAllSongs(std::string& outError, int pageSize, long long expected,
                                            std::vector<std::string>* pages) {
    return fetchAllSongsStreaming(outError, pageSize, expected,
                                  pages ? std::function<void(const std::string&)>(
                                      [pages](const std::string& body) { pages->push_back(body); })
                                        : std::function<void(const std::string&)>{});
}

std::vector<Song> SubsonicCore::songsFromPages(const std::vector<std::string>& pages, std::string& outError) {
    std::vector<Song> songs;
    std::unordered_set<std::string> seen;
    for (const auto& body : pages) {
        auto root = checkResponse(body, outError);
        if (root.isNull()) return {};
        for (auto* s : root["searchResult3"]["song"].items()) {
            Song so = parseSong(*s);
            if (!so.id.empty() && !seen.insert(so.id).second) continue;
            songs.push_back(std::move(so));
        }
    }
    return songs;
}

std::string SubsonicCore::songSnapshotKey() const {
    const SubsonicSettings s = m_settings.load();
    return s.serverUrl + "|" + s.username + "|" + (s.libraryFilter ? s.libraryIdsCsv : std::string("*")) + "|" +
           std::to_string(kAllSongsPageSize);
}

std::vector<Song> SubsonicCore::getAllSongsCached(const std::string& snapshotFile, bool useSnapshot,
                                                  bool& fromSnapshot, std::string& outError) {
    fromSnapshot = false;
    const std::string key = songSnapshotKey();

    auto readStreaming = [&](const std::string* expectedStamp, std::string& gotStamp) -> std::vector<Song> {
        std::vector<Song> songs;
        std::unordered_set<std::string> seen;
        std::string parseError;
        const bool ok = streamSongSnapshot(snapshotFile, key, expectedStamp, gotStamp,
                                           [&](const std::string& body) {
            auto root = checkResponse(body, parseError);
            if (root.isNull()) return false;
            for (auto* s : root["searchResult3"]["song"].items()) {
                Song so = parseSong(*s);
                if (!so.id.empty() && !seen.insert(so.id).second) continue;
                songs.push_back(std::move(so));
            }
            return true;
        });
        if (!ok || !parseError.empty()) return {};
        return songs;
    };

    if (useSnapshot && !snapshotFile.empty()) {
        std::string stamp;
        auto songs = readStreaming(nullptr, stamp);
        if (!songs.empty()) {
            fromSnapshot = true;
            NAVIDROME_LOG("API", "getAllSongs: " + std::to_string(songs.size()) +
                          " songs from the snapshot of " + stamp);
            return songs;
        }
    }

    std::lock_guard<std::mutex> load(m_songsLoadMutex);
    std::string statusError;
    const ScanStatus status = getScanStatus(statusError);
    const std::string stamp = statusError.empty() && !status.scanning && !status.lastScan.empty()
        ? status.lastScan + "|" + std::to_string(status.count) : std::string();

    if (!stamp.empty() && !snapshotFile.empty()) {
        std::string gotStamp;
        auto songs = readStreaming(&stamp, gotStamp);
        if (!songs.empty()) return songs;
    }

    std::unique_ptr<SongSnapshotWriter> writer;
    if (!stamp.empty() && !snapshotFile.empty())
        writer = std::make_unique<SongSnapshotWriter>(snapshotFile, key, stamp);
    auto songs = fetchAllSongsStreaming(outError, kAllSongsPageSize,
                                        statusError.empty() ? status.count : 0,
                                        writer ? std::function<void(const std::string&)>(
                                            [&](const std::string& body) { writer->addPage(body); })
                                               : std::function<void(const std::string&)>{});
    if (!outError.empty()) return songs;
    if (writer) writer->commit();
    return songs;
}
