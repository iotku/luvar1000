#include "ogg_songs.h"

#include <cstring>

namespace lv::audio {

Fields vorbisComment(const uint8_t* p, size_t size) {
    Fields out;
    size_t at = 0;
    const auto number = [&](size_t& n) {
        if (size - at < 4) return false;
        n = size_t(p[at]) | size_t(p[at + 1]) << 8 | size_t(p[at + 2]) << 16 | size_t(p[at + 3]) << 24;
        at += 4;
        return true;
    };
    size_t length = 0, count = 0;
    if (!number(length) || length > size - at) return out;
    at += length; // the name of the encoder
    if (!number(count)) return out;
    for (; count && number(length) && length <= size - at; --count, at += length) {
        const std::string field(reinterpret_cast<const char*>(p + at), length);
        const size_t equals = field.find('=');
        if (equals == field.npos) continue;
        std::string name = field.substr(0, equals);
        for (char& c : name) if (c >= 'A' && c <= 'Z') c = char(c + 32);
        out.emplace_back(name, field.substr(equals + 1));
    }
    return out;
}

std::vector<Fields> OggSongs::add(const uint8_t* data, size_t size) {
    std::vector<Fields> out;
    waiting_.append(reinterpret_cast<const char*>(data), size);
    size_t at = 0;
    for (;;) {
        const size_t found = waiting_.find("OggS", at);
        if (found == waiting_.npos) { at = std::max(at, waiting_.size() - std::min<size_t>(3, waiting_.size())); break; }
        at = found;
        if (waiting_.size() - at < 27) break;
        if (waiting_[at + 4]) { at += 4; continue; } // the version; this only looks like a page
        const size_t segments = uint8_t(waiting_[at + 26]);
        if (waiting_.size() - at < 27 + segments) break;
        size_t body = 0;
        for (size_t i = 0; i < segments; ++i) body += uint8_t(waiting_[at + 27 + i]);
        if (waiting_.size() - at < 27 + segments + body) break;
        page(at, segments, out);
        at += 27 + segments + body;
    }
    waiting_.erase(0, at);
    return out;
}

void OggSongs::page(size_t header, size_t segments, std::vector<Fields>& out) {
    if (waiting_[header + 5] & 2) { packets_ = 0; packet_.clear(); } // the first of a stream
    if (packets_ < 0) return;
    size_t at = header + 27 + segments;
    for (size_t i = 0; i < segments && packets_ >= 0; ++i) {
        const size_t length = uint8_t(waiting_[header + 27 + i]);
        packet_.append(waiting_, at, length);
        at += length;
        if (packet_.size() > kMost) packets_ = -1;
        if (length == 255 || packets_ < 0) continue;
        if (packets_++) { // the first tells the format
            const auto* p = reinterpret_cast<const uint8_t*>(packet_.data());
            const size_t skip = !packet_.compare(0, 7, "\3vorbis") ? 7 : !packet_.compare(0, 8, "OpusTags") ? 8 : packet_.size() > 4 && (p[0] & 0x7F) == 4 ? 4 : 0; // the last is FLAC
            if (skip) out.push_back(vorbisComment(p + skip, packet_.size() - skip));
            if (skip || packets_ > 4) packets_ = -1;
        }
        packet_.clear();
    }
}

} // namespace lv::audio
