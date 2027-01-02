#include "tracks.h"

namespace lv::ui::script {

std::shared_ptr<Tracks> Tracks::of(Controller* controller) {
    static std::map<Controller*, std::weak_ptr<Tracks>> all;
    std::erase_if(all, [](auto& i) { return i.second.expired(); });
    auto t = all[controller].lock();
    if (!t) all[controller] = t = std::make_shared<Tracks>(controller);
    return t;
}
Tracks::Tracks(Controller* controller) : c_(controller) {
    connect(c_, &Controller::listsChanged, this, [this] { refresh(false); });
    connect(c_, &Controller::libraryChanged, this, [this] { refresh(true); });
}
std::string Tracks::key(const core::Track& t) { return t.path.str() + '\n' + std::to_string(t.subsong()) + '\n' + std::to_string(t.start()); }

HandleRef Tracks::handle(const core::TrackRef& track) {
    if (!track) return nullptr;
    auto& known = handles_[key(*track)];
    if (auto h = known.lock()) return h;
    auto h = std::make_shared<Handle>(track);
    known = h;
    if (handles_.size() > clean_) { std::erase_if(handles_, [](auto& i) { return i.second.expired(); }); clean_ = std::max<size_t>(1000, handles_.size() * 2); }
    return h;
}
std::shared_ptr<HandleList> Tracks::list(const std::vector<core::TrackRef>& tracks) {
    auto l = std::make_shared<HandleList>();
    l->items.reserve(tracks.size());
    for (auto& t : tracks) l->items.push_back(handle(t));
    return l;
}
size_t Tracks::held() { return size_t(std::count_if(handles_.begin(), handles_.end(), [](auto& i) { return !i.second.expired(); })); }

void Tracks::refresh(bool library) {
    std::vector<HandleRef> fresh;
    std::set<const Handle*> found;
    const auto use = [&](const core::TrackRef& t) {
        const auto i = handles_.find(key(*t));
        const auto h = i == handles_.end() ? nullptr : i->second.lock();
        if (!h || !found.insert(h.get()).second) return;
        const auto before = std::exchange(h->track, t);
        if (before != t && !(before->tags == t->tags && before->info == t->info)) fresh.push_back(h);
    };
    std::erase_if(handles_, [](auto& i) { return i.second.expired(); });
    for (auto& p : c_->lists().all()) {
        if (std::exchange(seen_[p.id], p.revision) == p.revision && !library) continue;
        if (!handles_.empty()) for (auto& i : p.items) use(i.track);
    }
    if (library && !handles_.empty()) {
        const auto all = c_->library().tracks();
        for (auto& t : *all) use({all, &t});
        // What is in neither gets a copy, or it would keep the whole library as it was
        for (auto& [k, weak] : handles_) if (const auto h = weak.lock(); h && !found.count(h.get())) h->track = std::make_shared<const core::Track>(*h->track);
    }
    if (!fresh.empty()) emit changed(fresh);
}

} // namespace lv::ui::script
