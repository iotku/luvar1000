// Tracks and lists of them, as scripts hold them. The same track is the same handle for all panels, and stays up to date.
#pragma once
#include "../controller.h"
#include "value.h"

#include <unordered_map>

namespace lv::ui::script {

class Handle : public HostObject {
public:
    static constexpr char kKind[] = "FbMetadbHandle";
    explicit Handle(core::TrackRef t) : track(std::move(t)) {}
    const char* kind() const override { return kKind; }
    core::TrackRef track;
};
using HandleRef = std::shared_ptr<Handle>;

class HandleList : public HostObject {
public:
    static constexpr char kKind[] = "FbMetadbHandleList";
    explicit HandleList(std::vector<HandleRef> all = {}) : items(std::move(all)) {}
    const char* kind() const override { return kKind; }
    std::vector<core::TrackRef> tracks() const { std::vector<core::TrackRef> t; for (auto& i : items) t.push_back(i->track); return t; }
    std::vector<HandleRef> items;
};

class Tracks : public QObject { // one for all panels
    Q_OBJECT

public:
    static std::shared_ptr<Tracks> of(Controller* controller);
    explicit Tracks(Controller* controller);
    HandleRef handle(const core::TrackRef& track); // null for null
    std::shared_ptr<HandleList> list(const std::vector<core::TrackRef>& tracks);
    size_t held(); // by scripts

signals:
    void changed(const std::vector<lv::ui::script::HandleRef>& handles); // their tags

private:
    static std::string key(const core::Track& track);
    void refresh(bool library);
    Controller* c_;
    std::unordered_map<std::string, std::weak_ptr<Handle>> handles_;
    size_t clean_ = 1000; // when it is tidied up
    std::map<uint64_t, uint64_t> seen_; // revisions of playlists
};
using TracksRef = std::shared_ptr<Tracks>;

} // namespace lv::ui::script
