#include "source.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

#include <algorithm>
#include <cmath>

namespace lv::audio {
namespace {

void check(int code, const std::string& what) {
    if (code >= 0) return;
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    throw Error(what + ": " + text);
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

class NativeSource : public Source {
    struct CloseInput { void operator()(AVFormatContext* p) const { avformat_close_input(&p); } };
    struct FreeCodec { void operator()(AVCodecContext* p) const { avcodec_free_context(&p); } };
    struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
    struct FreeFrame { void operator()(AVFrame* p) const { av_frame_free(&p); } };

    std::unique_ptr<AVFormatContext, CloseInput> file_;
    std::unique_ptr<AVCodecContext, FreeCodec> codec_;
    std::unique_ptr<AVPacket, FreePacket> packet_{av_packet_alloc()};
    std::unique_ptr<AVFrame, FreeFrame> frame_{av_frame_alloc()};
    AVStream* stream_ = nullptr;
    TrackInfo info_;
    std::string path_;
    int64_t target_ = -1; // sample to resume at after a seek
    bool draining_ = false;

    int64_t streamStart() const { return stream_->start_time == AV_NOPTS_VALUE ? 0 : stream_->start_time; }

    void addTags(const AVDictionary* d) {
        const AVDictionaryEntry* e = nullptr;
        while ((e = av_dict_get(d, "", e, AV_DICT_IGNORE_SUFFIX))) {
            std::string name = lower(e->key);
            if (name == "album_artist") name = "album artist";
            if (name == "track") name = "tracknumber";
            if (name == "disc") name = "discnumber";
            if (std::none_of(info_.tags.begin(), info_.tags.end(), [&](auto& t) { return t.first == name; })) info_.tags.emplace_back(name, e->value);
        }
    }

    bool nextFrame() {
        for (;;) {
            const int got = avcodec_receive_frame(codec_.get(), frame_.get());
            if (got == 0) return true;
            if (got == AVERROR_EOF) return false;
            if (got != AVERROR(EAGAIN)) check(got, "cannot decode " + path_);
            if (draining_) return false;
            av_packet_unref(packet_.get());
            const int read = av_read_frame(file_.get(), packet_.get());
            if (read == AVERROR_EOF) {
                draining_ = true;
                check(avcodec_send_packet(codec_.get(), nullptr), "cannot decode " + path_);
                continue;
            }
            check(read, "cannot read " + path_);
            if (packet_->stream_index != stream_->index) continue;
            const int sent = avcodec_send_packet(codec_.get(), packet_.get());
            if (sent != AVERROR_INVALIDDATA) check(sent, "cannot decode " + path_); // one bad packet is not the end
        }
    }

public:
    explicit NativeSource(const Track& track) : path_(track.path) {
        if (track.subsong) throw Error("no such track in " + path_);
        av_log_set_level(AV_LOG_FATAL);
        AVFormatContext* raw = nullptr;
        check(avformat_open_input(&raw, ("file:" + path_).c_str(), nullptr, nullptr), "cannot open " + path_);
        file_.reset(raw);
        check(avformat_find_stream_info(raw, nullptr), "cannot read " + path_);
        const AVCodec* decoder = nullptr;
        const int index = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, -1, &decoder, 0);
        check(index, "no playable audio in " + path_);
        stream_ = raw->streams[index];
        for (unsigned i = 0; i < raw->nb_streams; ++i) if (int(i) != index) raw->streams[i]->discard = AVDISCARD_ALL;

        codec_.reset(avcodec_alloc_context3(decoder));
        check(avcodec_parameters_to_context(codec_.get(), stream_->codecpar), "cannot decode " + path_);
        codec_->pkt_timebase = stream_->time_base;
        check(avcodec_open2(codec_.get(), decoder, nullptr), "cannot decode " + path_);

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
        info_.canSeek = !raw->pb || (raw->pb->seekable & AVIO_SEEKABLE_NORMAL);
        if (stream_->duration != AV_NOPTS_VALUE) info_.length = double(stream_->duration) * av_q2d(stream_->time_base);
        else if (raw->duration != AV_NOPTS_VALUE) info_.length = double(raw->duration) / AV_TIME_BASE;
        addTags(raw->metadata);
        addTags(stream_->metadata);
        info_.gain.read(info_.tags);
    }

    const TrackInfo& info() const override { return info_; }

    bool read(Block& out) override {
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
    }
};

} // namespace

std::unique_ptr<Source> openNative(const Track& track) { return std::make_unique<NativeSource>(track); }

uint32_t defaultMask(uint32_t channels) {
    constexpr uint32_t masks[] = {0, 0x4, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x70F, 0x63F};
    return channels < std::size(masks) ? masks[channels] : 0;
}

} // namespace lv::audio
