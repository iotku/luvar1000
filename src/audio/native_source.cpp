#include "download.h"
#include "ogg_songs.h"
#include "core/text.h"
#include "core/titleformat.h"
#include "registry.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

#include <netdb.h>
#include <sys/socket.h>

namespace lv::audio {

static std::mutex networkMutex;
static Network& network = *new Network; // stays to the very end: a connection that was left behind may still read it while the program exits
Network networkNow() { std::lock_guard lock(networkMutex); return network; }
void setNetwork(Network n) { std::lock_guard lock(networkMutex); network = std::move(n); }

static std::mutex optionsMutex;
static std::set<std::string>& options = *new std::set<std::string>; // likewise
static bool optionOn(const char* id) { std::lock_guard lock(optionsMutex); return options.count(id); }
void setFfmpegOptions(std::set<std::string> on) { std::lock_guard lock(optionsMutex); options = std::move(on); }

namespace {

void check(int code, const std::string& what) {
    if (code >= 0) return;
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    throw Error(what + ": " + text);
}

// Whom FFmpeg turns to for an address: its server, or the proxy for it. FFmpeg's own rules are followed, but for rare forms of no_proxy
struct Peer { std::string host, name; }; // name: as it is shown. That of a proxy is not, as it may come with a password
Peer peerOf(const std::string& address) {
    char host[256] = {};
    av_url_split(nullptr, 0, nullptr, 0, host, sizeof host, nullptr, nullptr, 0, address.c_str());
    const std::string server = host;
    std::string proxy;
    if (const auto set = networkNow().proxy) proxy = set->empty() ? "" : "http://" + *set;
    else if (const char* theirs = std::getenv("http_proxy")) {
        proxy = theirs;
        const char* list = std::getenv("no_proxy");
        std::string one;
        for (std::istringstream left(list ? list : ""); std::getline(left, one, ',');) {
            one.erase(0, one.find_first_not_of(" *."));
            one.erase(one.find_last_not_of(' ') + 1);
            if (one.empty() ? std::string(list).find('*') != std::string::npos : server == one || server.ends_with("." + one)) proxy.clear();
        }
    }
    if (proxy.rfind("http://", 0) != 0) return {server, server};
    av_url_split(nullptr, 0, nullptr, 0, host, sizeof host, nullptr, nullptr, 0, proxy.c_str());
    return {host, "the proxy"};
}
// What a failure of the network means, or "" if the code does not say. FFmpeg would only have "Input/output error" for most.
// connecting: that failed, so that the name may not have been found. Looking it up again takes a while
std::string networkProblem(int code, const std::string& address, bool connecting) {
    const Peer peer = peerOf(address);
    switch (code) {
    case AVERROR(ECONNREFUSED): return peer.name + " refuses the connection";
    case AVERROR(ENETDOWN): case AVERROR(ENETUNREACH): return "the network is not connected, or has no way to " + peer.name;
    case AVERROR(EHOSTUNREACH): return peer.name + " cannot be reached";
    case AVERROR(ETIMEDOUT): return peer.name + " does not answer";
    case AVERROR(ECONNRESET): case AVERROR(EPIPE): return peer.name + " broke the connection off";
    }
    if (code != AVERROR(EIO)) return "";
    if (!connecting) return "the connection broke off";
    addrinfo* found = nullptr;
    addrinfo wanted{};
    wanted.ai_socktype = SOCK_STREAM;
    const int result = getaddrinfo(peer.host.c_str(), nullptr, &wanted, &found);
    if (!result) { freeaddrinfo(found); return ""; }
    return "cannot find " + peer.name + (result == EAI_AGAIN ? ". Is the network connected?" : ". Is the address right, and the network connected?");
}
void checkWeb(int code, const std::string& what, const std::string& address, bool connecting) {
    if (code >= 0) return;
    if (const std::string why = isStream(address) ? networkProblem(code, address, connecting) : ""; !why.empty()) throw Error(what + ": " + why);
    check(code, what);
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c + 32);
    return s;
}

template <class T> void convert(const AVFrame& f, uint32_t channels, bool planar, double scale, double offset, size_t skip, std::vector<double>& out) {
    const auto frames = size_t(f.nb_samples);
    out.resize((frames - skip) * channels);
    for (uint32_t c = 0; c < channels; ++c) {
        auto p = reinterpret_cast<const T*>(f.extended_data[planar ? c : 0]) + (planar ? 0 : c);
        const size_t step = planar ? 1 : channels;
        for (size_t i = skip; i < frames; ++i) out[(i - skip) * channels + c] = (double(p[i * step]) - offset) * scale;
    }
}

std::string option(void* of, const char* name) { // of an open connection, however deep inside
    uint8_t* found = nullptr;
    if (av_opt_get(of, name, AV_OPT_SEARCH_CHILDREN, &found) < 0 || !found) return "";
    const std::string s(reinterpret_cast<char*>(found));
    av_free(found);
    return s;
}
std::string trimmed(std::string s) {
    s.erase(0, std::min(s.size(), s.find_first_not_of(" \t\r\n")));
    s.erase(s.find_last_not_of(" \t\r\n") + 1);
    return s;
}
// Stations send whatever their software is set to, and that is UTF-8 or Latin.
std::string readable(const std::string& s) {
    if (core::decode(s).find(0xFFFD) == std::u32string::npos) return trimmed(s);
    std::u32string wide;
    for (const char c : s) wide += char32_t(uint8_t(c));
    return trimmed(core::encode(wide));
}

// Not each FFmpeg finds the authorities that the system trusts.
std::string authorities() {
    std::error_code e;
    for (const char* name : {"SSL_CERT_FILE", "NIX_SSL_CERT_FILE"}) if (const char* v = std::getenv(name); v && std::filesystem::exists(v, e)) return v;
    for (const char* f : {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/ca-bundle.pem", "/etc/ssl/cert.pem"}) if (std::filesystem::exists(f, e)) return f;
    return "";
}
void addNetwork(AVDictionary** o) {
    const Network n = networkNow();
    if (n.proxy) av_dict_set(o, "http_proxy", n.proxy->empty() ? "" : ("http://" + *n.proxy).c_str(), 0);
    av_dict_set(o, "tls_verify", n.checkCertificates ? "1" : "0", 0);
    if (const std::string f = authorities(); n.checkCertificates && !f.empty()) av_dict_set(o, "ca_file", f.c_str(), 0);
}

AVDictionary* webOptions(const std::string& headers = "") {
    AVDictionary* o = nullptr;
    if (!headers.empty()) av_dict_set(&o, "headers", headers.c_str(), 0);
    av_dict_set(&o, "user_agent", APP_NAME "/" APP_VERSION, 0);
    av_dict_set(&o, "protocol_whitelist", "http,https,httpproxy,tcp,tls,crypto", 0); // what a server sends must not lead to files here
    addNetwork(&o);
    return o;
}
int asked(void* stop) { return (*static_cast<Stop*>(stop))(); }
int askedLater(void* interrupt) { return static_cast<Interrupt*>(interrupt)->stop(); }

// The parts of an HLS stream, for which FFmpeg forgets most options
int (*openPart)(AVFormatContext*, AVIOContext**, const char*, int, AVDictionary**) = nullptr;
int openPartToo(AVFormatContext* s, AVIOContext** to, const char* address, int flags, AVDictionary** options) {
    AVDictionary* own = nullptr;
    if (!options) options = &own;
    addNetwork(options);
    const int result = openPart(s, to, address, flags, options);
    av_dict_free(&own);
    return result;
}

// If the server can be reached without a check of its certificate, that was the reason, which FFmpeg does not say.
void checkConnected(int code, const std::string& address, const AVIOInterruptCB& interrupt) {
    if (code >= 0) return;
    const std::string what = "cannot open " + address;
    if (const std::string why = networkProblem(code, address, true); !why.empty()) throw Error(what + ": " + why);
    if (code != AVERROR_EXIT && address.rfind("https://", 0) == 0 && networkNow().checkCertificates) {
        char host[256];
        int port = -1;
        av_url_split(nullptr, 0, nullptr, 0, host, sizeof host, &port, nullptr, 0, address.c_str());
        const std::string name = std::string(host).find(':') == std::string::npos ? host : "[" + std::string(host) + "]";
        const auto reached = [&](bool any) { // nothing is sent
            AVDictionary* o = webOptions();
            if (any) av_dict_set(&o, "tls_verify", "0", 0);
            AVIOContext* c = nullptr;
            const int result = avio_open2(&c, ("tls://" + name + ":" + std::to_string(port < 0 ? 443 : port)).c_str(), AVIO_FLAG_READ_WRITE, &interrupt, &o);
            av_dict_free(&o);
            avio_closep(&c);
            return result >= 0;
        };
        if (!reached(false) && reached(true)) throw Error(what + ": the server's certificate is not trusted (see Networking in the preferences)");
    }
    if (code == AVERROR(EIO)) throw Error(what + ": the connection failed");
    check(code, what);
}

} // namespace

void CloseWeb::operator()(AVIOContext* c) const { avio_closep(&c); }
void setStop(Web& web, Stop stop) { web.interrupt->stop = std::move(stop); }
Web openWeb(const std::string& address, const std::string& headers, const Stop& stop) {
    Web web{std::make_shared<Interrupt>(Interrupt{stop}), nullptr};
    const AVIOInterruptCB interrupt{askedLater, web.interrupt.get()};
    AVDictionary* options = webOptions(headers);
    AVIOContext* io = nullptr;
    const int connected = avio_open2(&io, address.c_str(), AVIO_FLAG_READ, &interrupt, &options);
    av_dict_free(&options);
    checkConnected(connected, address, interrupt);
    web.io.reset(io);
    return web;
}

namespace {

// How the frames of an MP3 file are, by the mark that encoders leave in the first one. FFmpeg keeps that to itself
std::string mp3Profile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::array<unsigned char, 10> head{};
    const auto read = [&](std::streamoff at, auto& into) { in.clear(); in.seekg(at); return bool(in.read(reinterpret_cast<char*>(into.data()), std::streamsize(into.size()))); };
    std::streamoff at = 0;
    if (!read(0, head)) return "";
    if (head[0] == 'I' && head[1] == 'D' && head[2] == '3') at = 10 + ((head[6] & 127) << 21 | (head[7] & 127) << 14 | (head[8] & 127) << 7 | (head[9] & 127)) + (head[5] & 16 ? 10 : 0);
    std::array<unsigned char, 48> frame{};
    if (!read(at, frame) || frame[0] != 0xFF || (frame[1] & 0xE0) != 0xE0) return "";
    const bool first = (frame[1] >> 3 & 3) == 3, mono = frame[3] >> 6 == 3; // MPEG 1
    const std::string_view all(reinterpret_cast<const char*>(frame.data()), frame.size());
    const auto mark = all.substr(first ? mono ? 21 : 36 : mono ? 13 : 21, 4);
    return mark == "Xing" || all.substr(36, 4) == "VBRI" ? "VBR" : "CBR";
}
// Such as "MP3 / CBR, 128 kbps, 44100Hz, 2ch"; with a number: "2: Commentary, eng, AAC / LC, 96 kbps, 48000Hz, 2ch"
std::string streamName(const AVStream& s, size_t number, int64_t bitrate, const std::string& path) {
    std::string out = number ? std::to_string(number) + ": " : "";
    if (number)
        for (auto* key : {"title", "language"})
            if (const auto* t = av_dict_get(s.metadata, key, nullptr, 0); t && *t->value && std::strcmp(t->value, "und")) out += std::string(t->value) + ", ";
    const auto& c = *s.codecpar;
    const char* profile = avcodec_profile_name(c.codec_id, c.profile);
    const std::string codec = codecName(avcodec_get_name(c.codec_id));
    return out + describe(codec, c.codec_id == AV_CODEC_ID_MP3 && !path.empty() ? mp3Profile(path) : profile ? profile : "", double(c.bit_rate > 0 ? c.bit_rate : bitrate) / 1000,
                          uint32_t(std::max(0, c.sample_rate)) * (codec == "DSD" ? 8 : 1), uint32_t(std::max(0, c.ch_layout.nb_channels)));
}

class NativeSource : public Connection {
    struct CloseInput { void operator()(AVFormatContext* p) const { avformat_close_input(&p); } };
    struct FreeCodec { void operator()(AVCodecContext* p) const { avcodec_free_context(&p); } };
    struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
    struct FreeFrame { void operator()(AVFrame* p) const { av_frame_free(&p); } };

    // Between the server and FFmpeg, whose newer versions leave out the tags of all Ogg songs but the first
    struct Tap {
        AVIOContext* from;
        AVIOContext* to = nullptr;
        OggSongs reader{};
        std::deque<Fields> songs{}; // not yet played
        explicit Tap(AVIOContext* web) : from(web) {
            constexpr int size = 4096;
            auto* buffer = static_cast<unsigned char*>(av_malloc(size));
            if (buffer) to = avio_alloc_context(buffer, size, 0, this, read, nullptr, nullptr);
            if (!to) { av_free(buffer); throw std::bad_alloc(); }
            to->seekable = 0;
        }
        Tap(const Tap&) = delete;
        ~Tap() { av_freep(&to->buffer); avio_context_free(&to); }
        static int read(void* self, uint8_t* out, int size) {
            Tap& t = *static_cast<Tap*>(self);
            const int n = avio_read_partial(t.from, out, size);
            if (n > 0) for (auto& song : t.reader.add(out, size_t(n))) t.songs.push_back(std::move(song));
            return n ? n : AVERROR_EOF;
        }
    };

    // What is copied here, for FFmpeg
    struct Copy {
        const std::shared_ptr<Download> from;
        const Stop& stop;
        const bool leads;
        int64_t at = 0;
        AVIOContext* to = nullptr;
        Copy(std::shared_ptr<Download> f, const Stop& s, bool l) : from(std::move(f)), stop(s), leads(l) {
            constexpr int size = 32 << 10;
            auto* buffer = static_cast<unsigned char*>(av_malloc(size));
            if (buffer) to = avio_alloc_context(buffer, size, 0, this, read, nullptr, seek);
            if (!to) { av_free(buffer); throw std::bad_alloc(); }
            to->seekable = from->seekable() ? AVIO_SEEKABLE_NORMAL : 0;
            from->enter();
        }
        Copy(const Copy&) = delete;
        ~Copy() { from->leave(); av_freep(&to->buffer); avio_context_free(&to); }
        static int read(void* self, uint8_t* out, int size) {
            Copy& c = *static_cast<Copy*>(self);
            const int n = c.from->read(c.at, out, size, c.stop, c.leads);
            if (n > 0) c.at += n;
            return n;
        }
        static int64_t seek(void* self, int64_t to, int whence) {
            Copy& c = *static_cast<Copy*>(self);
            if (whence & AVSEEK_SIZE) return c.from->size();
            whence &= ~AVSEEK_FORCE;
            const int64_t place = to + (whence == SEEK_CUR ? c.at : whence == SEEK_END ? c.from->size() : 0);
            return place < 0 ? AVERROR(EINVAL) : c.at = place;
        }
    };

    Stop stop_; // before what asks it
    Web web_;
    std::unique_ptr<Tap> tap_;
    std::unique_ptr<Copy> copy_;
    std::unique_ptr<AVFormatContext, CloseInput> file_;
    std::unique_ptr<AVCodecContext, FreeCodec> codec_;
    std::unique_ptr<AVPacket, FreePacket> packet_{av_packet_alloc()};
    std::unique_ptr<AVFrame, FreeFrame> frame_{av_frame_alloc()};
    AVStream* stream_ = nullptr;
    TrackInfo info_;
    std::string path_;
    int64_t target_ = -1; // sample to resume at after a seek
    bool draining_ = false;
    bool strict_ = false;
    size_t damaged_ = 0;  // parts that could not be decoded, counted if strict
    double first_ = 0;    // where the first one is
    const bool afar_;
    bool live_ = false;
    int64_t last_ = AV_NOPTS_VALUE;
    int late_ = 0; // packets since a song was read that has not begun
    std::shared_ptr<const Fields> song_;

    // DSD that is kept: not decoded, but packed as DoP. Two bytes of each channel, the oldest bit first, make a frame
    struct Dsd {
        bool on = false, planar = false, turned = false; // turned: the oldest bit is the lowest
        int64_t rate = 0;            // bytes of a channel in a second
        int64_t at = 0;              // the byte that comes next
        bool high = false;           // the marker that comes next
        std::vector<uint8_t> left{}; // the first half of a frame, for each channel
    } dsd_;

    int64_t streamStart() const { return stream_->start_time == AV_NOPTS_VALUE ? 0 : stream_->start_time; }

    void addTags(const AVDictionary* d) {
        const AVDictionaryEntry* e = nullptr;
        while ((e = av_dict_get(d, "", e, AV_DICT_IGNORE_SUFFIX))) {
            std::string name = lower(e->key);
            if (name == "album_artist") name = "album artist";
            if (name == "track") name = "tracknumber";
            if (name == "disc") name = "discnumber";
            if (afar_ && (name.rfind("icy-", 0) == 0 || name == "streamtitle" || name == "streamurl")) continue;
            if (std::none_of(info_.tags.begin(), info_.tags.end(), [&](auto& t) { return t.first == name; })) info_.tags.emplace_back(name, e->value);
        }
    }

    // The station itself goes to the tags, and what it plays to song().
    void readStation() {
        if (!web_.io) return;
        std::istringstream lines(option(web_.io.get(), "icy_metadata_headers"));
        Fields station;
        std::string rate;
        for (std::string line; std::getline(lines, line);) {
            const size_t colon = line.find(':');
            if (colon == line.npos) continue;
            const std::string name = lower(line.substr(0, colon)), value = readable(line.substr(colon + 1));
            if (value.empty()) continue;
            for (auto [theirs, ours] : {std::pair{"icy-name", "title"}, {"icy-genre", "genre"}, {"icy-description", "comment"}, {"icy-url", "www"}}) if (name == theirs) station.emplace_back(ours, value);
            if (name == "icy-br") rate = std::to_string(core::toInteger(value));
            live_ = true;
        }
        live_ = live_ && avio_size(web_.io.get()) <= 0; // some send these with files, too
        if (rate.empty() || rate == "0") rate = codec_->bit_rate > 0 ? std::to_string(codec_->bit_rate / 1000) : "";
        if (!rate.empty()) info_.tech.emplace_back("bitrate", rate);
        if (live_) info_.tags = station;
    }
    void readSong() {
        Fields now;
        const auto* e = av_dict_get(file_->metadata, "StreamTitle", nullptr, 0);
        if (e) { // "Artist - Title", by custom
            const std::string text = readable(e->value);
            const size_t dash = text.find(" - ");
            if (dash != text.npos && dash) now.emplace_back("artist", trimmed(text.substr(0, dash)));
            if (const std::string title = dash != text.npos && dash ? trimmed(text.substr(dash + 3)) : text; !title.empty()) now.emplace_back("title", title);
        }
        if (tap_) {
            // Read ahead of what is played. FFmpeg starts to count again with each song
            const int64_t at = packet_->pts;
            const bool next = !song_ || (at != AV_NOPTS_VALUE && at < last_) || ++late_ > 1000;
            if (at != AV_NOPTS_VALUE) last_ = at;
            if (tap_->songs.empty()) late_ = 0;
            if (tap_->songs.empty() || !next) return;
            for (const char* name : {"artist", "title", "album"})
                for (auto& [theirs, value] : tap_->songs.front()) if (theirs == name && !readable(value).empty()) { now.emplace_back(name, readable(value)); break; }
            tap_->songs.pop_front();
            late_ = 0;
        }
        if (song_ ? *song_ != now : !now.empty()) song_ = std::make_shared<const Fields>(std::move(now));
    }

    void damage() {
        if (!damaged_++ && packet_->pts != AV_NOPTS_VALUE) first_ = double(packet_->pts - streamStart()) * av_q2d(stream_->time_base);
    }
    bool nextFrame() {
        for (;;) {
            const int got = avcodec_receive_frame(codec_.get(), frame_.get());
            if (got == 0) return true;
            if (got == AVERROR_EOF) {
                if (damaged_) throw Error("is damaged " + (damaged_ == 1 ? std::string("in one place") : "in " + std::to_string(damaged_) + " places") + ", from " + core::formatTime(first_) + " on");
                return false;
            }
            if (got == AVERROR_INVALIDDATA && strict_) { damage(); continue; }
            if (got == AVERROR_INVALIDDATA && afar_) continue; // radio begins anywhere in the data
            if (got != AVERROR(EAGAIN)) check(got, "cannot decode " + path_);
            if (draining_) return false;
            av_packet_unref(packet_.get());
            const int read = av_read_frame(file_.get(), packet_.get());
            if (read == AVERROR_EOF) {
                draining_ = true;
                check(avcodec_send_packet(codec_.get(), nullptr), "cannot decode " + path_);
                continue;
            }
            checkWeb(read, "cannot read " + path_, path_, false);
            if (packet_->stream_index != stream_->index) continue;
            if (tap_ && codec_->codec_id == AV_CODEC_ID_FLAC && packet_->size && packet_->data[0] != 0xFF) continue; // some versions pass on the headers of the next song
            if (live_) readSong();
            const int sent = avcodec_send_packet(codec_.get(), packet_.get());
            if (strict_ && (sent == AVERROR_INVALIDDATA || (packet_->flags & AV_PKT_FLAG_CORRUPT))) damage();
            if (sent != AVERROR_INVALIDDATA) check(sent, "cannot decode " + path_); // one bad packet is not the end
        }
    }

    bool readDsd(Block& out) {
        const size_t channels = info_.format.channels;
        for (;;) {
            av_packet_unref(packet_.get());
            const int got = draining_ ? AVERROR_EOF : av_read_frame(file_.get(), packet_.get());
            std::vector<uint8_t> bytes = std::exchange(dsd_.left, {});
            if (got == AVERROR_EOF) {
                draining_ = true;
                if (bytes.empty()) return false;
                bytes.insert(bytes.end(), channels, 0x69); // silence
            } else {
                checkWeb(got, "cannot read " + path_, path_, false);
                if (packet_->stream_index != stream_->index) { dsd_.left = std::move(bytes); continue; }
                const size_t each = size_t(packet_->size) / channels;
                if (packet_->pts != AV_NOPTS_VALUE) {
                    const int64_t at = av_rescale_q(packet_->pts - streamStart(), stream_->time_base, AVRational{1, int(dsd_.rate)});
                    if (at != dsd_.at) bytes.clear(); // after a seek
                    dsd_.at = at;
                }
                const int64_t from = std::clamp<int64_t>(target_ * 2 - dsd_.at, 0, int64_t(each));
                if (from) bytes.clear();
                for (auto i = size_t(from); i < each; ++i)
                    for (size_t c = 0; c < channels; ++c) {
                        uint8_t b = packet_->data[dsd_.planar ? c * each + i : i * channels + c];
                        if (dsd_.turned) b = uint8_t((b * 0x0202020202ULL & 0x010884422010ULL) % 1023); // its bits in reverse
                        bytes.push_back(b);
                    }
                dsd_.at += int64_t(each);
                if (dsd_.at > target_ * 2) target_ = -1;
            }
            const size_t frames = bytes.size() / channels / 2;
            dsd_.left.assign(bytes.begin() + long(frames * channels * 2), bytes.end());
            if (!frames) continue;
            out.format = info_.format;
            out.samples.resize(frames * channels);
            for (size_t i = 0; i < frames; ++i, dsd_.high = !dsd_.high)
                for (size_t c = 0; c < channels; ++c) {
                    const uint32_t v = (dsd_.high ? 0xFA000000u : 0x05000000u) | uint32_t(bytes[i * channels * 2 + c]) << 16 | uint32_t(bytes[(i * 2 + 1) * channels + c]) << 8;
                    out.samples[i * channels + c] = int32_t(v) / 2147483648.0;
                }
            return true;
        }
    }

public:
    NativeSource(const Track& track, Stop stop) : stop_(std::move(stop)), path_(track.path), afar_(stop_ != nullptr) {
        if (track.subsong) throw Error("no such track in " + path_);
        av_log_set_level(AV_LOG_FATAL);
        AVFormatContext* raw = nullptr;
        AVDictionary* options = nullptr;
        if (afar_) {
            auto kept = Download::find(path_, track.headers);
            if (track.onlyKept && (!kept || !kept->usable())) throw Error("it is not kept here");
            if (kept && !track.onlyKept && kept->usable()) kept->resume(stop_);
            if (!kept || !kept->usable()) {
                web_ = openWeb(path_, track.headers, stop_);
                AVIOContext* io = web_.io.get();
                const std::string type = lower(option(io, "mime_type"));
                const int64_t size = avio_size(io);
                if (type.find("mpegurl") != type.npos || lower(path_.substr(0, path_.find_first_of("?#"))).ends_with(".m3u8")) web_.io.reset(); // many files, which FFmpeg opens itself
                else if ((type.find("ogg") != type.npos || type.find("opus") != type.npos) && size <= 0) tap_ = std::make_unique<Tap>(io);
                else if (!kept && size > 0 && size <= Download::kMost && option(io, "icy_metadata_headers").empty()) {
                    const bool seekable = io->seekable & AVIO_SEEKABLE_NORMAL;
                    kept = Download::begin(path_, track.headers, std::move(web_), size, seekable);
                }
            }
            if (kept && kept->usable()) copy_ = std::make_unique<Copy>(kept, stop_, !track.onlyKept);
            info_.kept = copy_ != nullptr;
            options = webOptions(track.headers);
            const AVIOInterruptCB interrupt{asked, &stop_};
            if (!(raw = avformat_alloc_context())) throw std::bad_alloc();
            raw->interrupt_callback = interrupt;
            openPart = raw->io_open; // always the same
            raw->io_open = openPartToo;
            raw->pb = copy_ ? copy_->to : tap_ ? tap_->to : web_.io.get();
        }
        const int opened = avformat_open_input(&raw, afar_ ? path_.c_str() : ("file:" + path_).c_str(), nullptr, &options); // frees raw if it fails
        av_dict_free(&options);
        checkWeb(opened, "cannot open " + path_, path_, true);
        file_.reset(raw);
        if (web_.io && !option(web_.io.get(), "icy_metadata_headers").empty()) raw->max_analyze_duration = AV_TIME_BASE; // a station is to start soon
        checkWeb(avformat_find_stream_info(raw, nullptr), "cannot read " + path_, path_, false);
        const AVCodec* decoder = nullptr;
        int index = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        check(index, "no playable audio in " + path_);
        std::vector<int> all;
        for (unsigned i = 0; i < raw->nb_streams; ++i) if (raw->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && avcodec_find_decoder(raw->streams[i]->codecpar->codec_id)) all.push_back(int(i));
        if (all.size() > 1) {
            if (track.stream >= 0 && size_t(track.stream) < all.size()) {
                index = all[size_t(track.stream)];
                decoder = avcodec_find_decoder(raw->streams[index]->codecpar->codec_id);
            }
            for (int i : all) {
                if (i == index) info_.stream = int(info_.streams.size());
                info_.streams.push_back(streamName(*raw->streams[i], info_.streams.size() + 1, 0, ""));
            }
        } else info_.streams.push_back(streamName(*raw->streams[index], 0, raw->bit_rate, afar_ ? "" : path_));
        stream_ = raw->streams[index];
        for (unsigned i = 0; i < raw->nb_streams; ++i) if (int(i) != index) raw->streams[i]->discard = AVDISCARD_ALL;

        codec_.reset(avcodec_alloc_context3(decoder));
        check(avcodec_parameters_to_context(codec_.get(), stream_->codecpar), "cannot decode " + path_);
        codec_->pkt_timebase = stream_->time_base;
        if ((strict_ = track.strict)) codec_->err_recognition |= AV_EF_CRCCHECK | AV_EF_EXPLODE;
        AVDictionary* how = nullptr;
        // Decoders that do not know these leave them alone
        av_dict_set(&how, "drc_scale", optionOn("compression") ? "1" : "0", 0); // FFmpeg would do it unasked
        if (optionOn("stereo")) av_dict_set(&how, "downmix", "stereo", 0);
        const int ready = avcodec_open2(codec_.get(), decoder, &how);
        av_dict_free(&how);
        check(ready, "cannot decode " + path_);

        Format& f = info_.format;
        f.rate = uint32_t(codec_->sample_rate);
        f.channels = uint32_t(codec_->ch_layout.nb_channels);
        // FFmpeg's channel bits are the WAVE ones.
        if (codec_->ch_layout.order == AV_CHANNEL_ORDER_NATIVE) f.mask = uint32_t(codec_->ch_layout.u.mask);
        if (!f.mask) f.mask = defaultMask(f.channels);
        const AVSampleFormat sample = av_get_packed_sample_fmt(codec_->sample_fmt);
        // Lossy codecs decode to float or to 16 bits; only lossless integers count as exact.
        if (sample != AV_SAMPLE_FMT_FLT && sample != AV_SAMPLE_FMT_DBL)
            f.bits = uint32_t(codec_->bits_per_raw_sample > 0 ? codec_->bits_per_raw_sample : av_get_bytes_per_sample(sample) * 8);
        info_.codec = avcodec_get_name(codec_->codec_id);
        const auto kind = codec_->codec_id;
        dsd_.planar = kind == AV_CODEC_ID_DSD_LSBF_PLANAR || kind == AV_CODEC_ID_DSD_MSBF_PLANAR;
        dsd_.turned = kind == AV_CODEC_ID_DSD_LSBF || kind == AV_CODEC_ID_DSD_LSBF_PLANAR;
        if (track.dsd && f.channels && (dsd_.planar || dsd_.turned || kind == AV_CODEC_ID_DSD_MSBF)) {
            dsd_.on = true;
            dsd_.rate = f.rate;
            f = {f.rate / 2, f.channels, f.mask, 24, true};
        }
        info_.divided = raw->nb_chapters > 2 && !std::strcmp(raw->iformat->name, "flac"); // its tracks, and where the last one ends
        info_.canSeek = !raw->pb || (raw->pb->seekable & AVIO_SEEKABLE_NORMAL);
        if (stream_->duration != AV_NOPTS_VALUE) info_.length = double(stream_->duration) * av_q2d(stream_->time_base);
        else if (raw->duration != AV_NOPTS_VALUE) info_.length = double(raw->duration) / AV_TIME_BASE;
        addTags(raw->metadata);
        addTags(stream_->metadata);
        if (afar_) readStation();
        if (live_) readSong();
        info_.gain.read(info_.tags);
    }

    const TrackInfo& info() const override { return info_; }
    bool live() const override { return live_; }
    std::shared_ptr<const Fields> song() const override { return song_; }

    bool read(Block& out) override {
        if (dsd_.on) return readDsd(out);
        while (nextFrame()) {
            const AVFrame& f = *frame_;
            size_t skip = 0;
            if (target_ >= 0 && f.best_effort_timestamp != AV_NOPTS_VALUE) {
                const int64_t at = av_rescale_q(f.best_effort_timestamp - streamStart(), stream_->time_base, AVRational{1, f.sample_rate});
                if (at + f.nb_samples <= target_) continue;
                skip = size_t(std::max<int64_t>(0, target_ - at));
            }
            target_ = -1;
            if (f.nb_samples <= 0) continue;
            out.format = info_.format;
            out.format.rate = uint32_t(f.sample_rate);
            if (uint32_t(f.ch_layout.nb_channels) != out.format.channels) {
                out.format.channels = uint32_t(f.ch_layout.nb_channels);
                out.format.mask = defaultMask(out.format.channels);
            }
            const auto kind = AVSampleFormat(f.format);
            const bool planar = av_sample_fmt_is_planar(kind);
            const uint32_t channels = out.format.channels;
            switch (av_get_packed_sample_fmt(kind)) {
            case AV_SAMPLE_FMT_U8: convert<uint8_t>(f, channels, planar, 1.0 / 128, 128, skip, out.samples); break;
            case AV_SAMPLE_FMT_S16: convert<int16_t>(f, channels, planar, 1.0 / 32768, 0, skip, out.samples); break;
            case AV_SAMPLE_FMT_S32: convert<int32_t>(f, channels, planar, 1.0 / 2147483648.0, 0, skip, out.samples); break;
            case AV_SAMPLE_FMT_FLT: convert<float>(f, channels, planar, 1, 0, skip, out.samples); break;
            case AV_SAMPLE_FMT_DBL: convert<double>(f, channels, planar, 1, 0, skip, out.samples); break;
            default: throw Error("unsupported sample format in " + path_);
            }
            return true;
        }
        return false;
    }

    void seek(double seconds) override {
        const auto sample = std::max<int64_t>(0, std::llround(seconds * info_.format.rate));
        // Lossy decoders need some audio before the point they are to be right from.
        const int64_t early = info_.format.bits ? sample : std::max<int64_t>(0, sample - info_.format.rate / 8);
        const int64_t at = streamStart() + av_rescale_q(early, AVRational{1, int(info_.format.rate)}, stream_->time_base);
        check(avformat_seek_file(file_.get(), stream_->index, INT64_MIN, at, at, 0), "cannot seek in " + path_);
        avcodec_flush_buffers(codec_.get());
        draining_ = false;
        target_ = sample;
        dsd_.left.clear();
        dsd_.at = av_rescale_q(at - streamStart(), stream_->time_base, AVRational{1, int(std::max<int64_t>(1, dsd_.rate))}); // unless the packet knows better
    }
};

} // namespace

std::unique_ptr<Source> openNative(const Track& track) {
    if (isStream(track.path)) return openStream(track);
    if (auto own = native::openDecoder(track)) return own;
    return std::make_unique<NativeSource>(track, Stop());
}
std::unique_ptr<Source> openFfmpeg(const Track& track) { return isStream(track.path) ? openStream(track) : std::make_unique<NativeSource>(track, Stop()); }
std::unique_ptr<Connection> connectTo(const Track& track, Stop stop) {
    Track t = track;
    t.path = core::normalAddress(t.path); // FFmpeg knows no HTTP://
    return std::make_unique<NativeSource>(t, std::move(stop));
}

struct CloseText { void operator()(AVIOContext* c) const { avio_closep(&c); } };
static std::unique_ptr<AVIOContext, CloseText> openText(const std::string& given, const AVIOInterruptCB& interrupt) {
    const std::string address = core::normalAddress(given);
    av_log_set_level(AV_LOG_FATAL);
    AVIOContext* raw = nullptr;
    AVDictionary* options = webOptions();
    const int opened = avio_open2(&raw, address.c_str(), AVIO_FLAG_READ, &interrupt, &options);
    av_dict_free(&options);
    checkConnected(opened, address, interrupt);
    return std::unique_ptr<AVIOContext, CloseText>(raw);
}

std::string textAt(const std::string& address, Stop stop) {
    const auto web = openText(address, {asked, &stop});
    std::string text;
    char part[1 << 14];
    int n;
    while ((n = avio_read(web.get(), reinterpret_cast<unsigned char*>(part), sizeof part)) > 0)
        if (text.append(part, size_t(n)).size() > 16 << 20) throw Error("too much at " + address);
    // FFmpeg also calls it an error if a server that did not say how much there is just ends
    if (n < 0 && n != AVERROR_EOF && (text.empty() || avio_size(web.get()) >= 0 || stop())) checkWeb(n, "cannot read " + address, address, false);
    return text;
}

std::string playlistAt(const std::string& address, Stop stop) {
    const auto web = openText(address, {asked, &stop});
    AVIOContext* raw = web.get();
    const std::string type = lower(option(raw, "mime_type")), path = lower(address.substr(0, address.find_first_of("?#")));
    const auto says = [&](const char* s) { return type.find(s) != type.npos; };
    const auto ends = [&](const char* s) { return path.ends_with(s); };
    if (!says("mpegurl") && !says("scpls") && !says("pls+xml") && type.rfind("text/", 0) != 0 && !ends(".m3u") && !ends(".m3u8") && !ends(".pls")) return "";
    std::string text(1 << 20, '\0'); // no real one comes near
    size_t size = 0;
    for (int n; size < text.size() && (n = avio_read(raw, reinterpret_cast<unsigned char*>(text.data() + size), int(text.size() - size))) > 0;) size += size_t(n);
    text.resize(size);
    if (text.find("#EXT-X-") != text.npos) return ""; // pieces of one stream, which is played as a whole
    const std::string small = lower(text);
    return small.find("#extm3u") != small.npos || small.find("[playlist]") != small.npos || small.rfind("http", 0) == 0 || small.find("\nhttp") != small.npos ? text : "";
}

} // namespace lv::audio
