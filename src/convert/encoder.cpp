#include "encoder.h"
#include "program.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>

namespace lv::convert {

using audio::Error;

namespace {

struct Details {
    FormatInfo info;
    const char *codec, *muxer;
    double quality; // where it is not a bitrate
    int bitrate;    // default, for encoders without a quality scale
};
const std::vector<Details>& details() {
    static const std::vector<Details> all = {
        {{"flac", ".flac", true, {}}, "flac", "flac", kFlacLevel, 0},
        {{"wav", ".wav", true, {}}, "", "wav", 0, 0},
        {{"wavpack", ".wv", true, {}}, "wavpack", "wv", 1, 0},
        {{"alac", ".m4a", true, {}}, "alac", "ipod", 2, 0},
        {{"mp3", ".mp3", false, {48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000}}, "libmp3lame", "mp3", 0, 0},
        {{"opus", ".opus", false, {48000}}, "libopus", "opus", 0, 160},
        {{"vorbis", ".ogg", false, {192000, 96000, 88200, 48000, 44100, 32000, 24000, 22050, 16000, 11025, 8000}}, "libvorbis", "ogg", 6, 0},
        {{"aac", ".m4a", false, {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000}}, "aac", "ipod", 0, 256}};
    return all;
}
const Details& find(const std::string& name) {
    for (auto& d : details()) if (d.info.name == name) return d;
    throw Error("unknown format \"" + name + "\"");
}

int check(int code, const std::string& what) {
    if (code >= 0) return code;
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    throw Error(what + ": " + text);
}

} // namespace

const std::vector<FormatInfo>& formats() {
    static const std::vector<FormatInfo> all = [] { std::vector<FormatInfo> v; for (auto& d : details()) v.push_back(d.info); return v; }();
    return all;
}
const FormatInfo& formatInfo(const std::string& name) { return find(name).info; }
std::string extension(const Encoding& e) {
    if (e.format != kCustom) return formatInfo(e.format).extension;
    checkCommand(e.command);
    const std::string name = e.extension.substr(std::min(e.extension.find_first_not_of('.'), e.extension.size()));
    if (name.empty()) throw Error("the files of a custom encoder need an extension");
    if (name.find_first_of("/\\ ") != name.npos) throw Error("not a file extension: " + e.extension);
    return "." + name;
}

const char* officialProgram(const std::string& format) {
    static const std::vector<std::pair<std::string, const char*>> all = {{"mp3", "lame"}, {"flac", "flac"}, {"wavpack", "wavpack"}, {"opus", "opusenc"}, {"vorbis", "oggenc"}};
    for (auto& [name, program] : all) if (name == format) return program;
    return nullptr;
}
Encoding byProgram(const Encoding& e) {
    if (!e.official) return e;
    const Details& d = find(e.format);
    const std::string name = d.info.name;
    if (!officialProgram(name)) throw Error("there is no official program for " + name);
    const auto number = [](double v) { char text[32]; return std::string(text, std::to_chars(text, text + sizeof text, v).ptr); }; // whatever the language
    const std::string quality = number(e.quality >= 0 ? e.quality : d.quality), bitrate = std::to_string(e.bitrate ? e.bitrate : d.bitrate);
    Encoding out;
    out.format = kCustom;
    out.extension = d.info.extension;
    out.bits = !d.info.lossless ? 24 : name == "wavpack" ? e.bits : e.bits ? std::min(e.bits, 24u) : 24; // floating point is not for all of them
    // As one would call them. They read the file themselves, as some do less with what comes through a pipe
    if (name == "mp3") out.command = "lame --quiet " + (e.bitrate ? "--cbr -b " + bitrate : "-V " + quality) + " %s %d";
    else if (name == "flac") out.command = "flac -s -" + quality + " -o %d %s";
    else if (name == "wavpack") out.command = "wavpack -q %s -o %d";
    else if (name == "opus") out.command = "opusenc --quiet --bitrate " + bitrate + " %s %d";
    else out.command = "oggenc -Q " + (e.bitrate ? "-b " + bitrate : "-q " + quality) + " -o %d %s";
    return out;
}

struct Encoder::State {
    std::string path;
    audio::Format in;
    uint32_t bits = 0; // 0: floating point
    AVFormatContext* file = nullptr;
    AVCodecContext* codec = nullptr;
    AVStream* stream = nullptr;
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    std::vector<double> waiting; // less than a frame
    uint32_t waitingBits = 1;    // the most precise block in there; 0 is floating point
    int64_t position = 0;
    audio::Quantiser quantiser;
    std::vector<int32_t> integers;

    ~State() {
        if (file && file->pb) avio_closep(&file->pb);
        avformat_free_context(file);
        avcodec_free_context(&codec);
        av_frame_free(&frame);
        av_packet_free(&packet);
    }

    void send(const AVFrame* f) {
        check(avcodec_send_frame(codec, f), "cannot encode " + path);
        for (;;) {
            const int got = avcodec_receive_packet(codec, packet);
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return;
            check(got, "cannot encode " + path);
            av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
            packet->stream_index = stream->index;
            check(av_interleaved_write_frame(file, packet), "cannot write " + path);
        }
    }

    void encode(size_t start, size_t frames) { // of waiting
        const uint32_t channels = in.channels;
        audio::Block b{in, {waiting.begin() + long(start * channels), waiting.begin() + long((start + frames) * channels)}};
        b.format.bits = waitingBits;
        av_frame_unref(frame);
        frame->nb_samples = int(frames);
        frame->format = codec->sample_fmt;
        frame->sample_rate = codec->sample_rate;
        check(av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout), "cannot encode " + path);
        check(av_frame_get_buffer(frame, 0), "cannot encode " + path);
        const bool planar = av_sample_fmt_is_planar(codec->sample_fmt);
        const auto put = [&]<class T>(T, auto value) {
            for (uint32_t c = 0; c < channels; ++c) {
                T* out = reinterpret_cast<T*>(frame->extended_data[planar ? c : 0]) + (planar ? 0 : c);
                for (size_t i = 0; i < frames; ++i) out[i * (planar ? 1 : channels)] = value(i * channels + c);
            }
        };
        if (bits) quantiser.convert(b, bits, integers);
        switch (av_get_packed_sample_fmt(codec->sample_fmt)) {
        case AV_SAMPLE_FMT_S16: put(int16_t{}, [&](size_t i) { return int16_t(integers[i] >> 16); }); break;
        case AV_SAMPLE_FMT_S32: put(int32_t{}, [&](size_t i) { return integers[i]; }); break;
        default: put(float{}, [&](size_t i) { return float(b.samples[i]); }); break;
        }
        frame->pts = position;
        position += int64_t(frames);
        send(frame);
    }

    void encodeWaiting(bool all) {
        const bool any = codec->codec->capabilities & AV_CODEC_CAP_VARIABLE_FRAME_SIZE;
        const size_t size = any || !codec->frame_size ? 4096 : size_t(codec->frame_size), have = waiting.size() / in.channels;
        size_t at = 0;
        for (; have - at >= size; at += size) encode(at, size);
        if (all && have > at) { encode(at, have - at); at = have; }
        waiting.erase(waiting.begin(), waiting.begin() + long(at * in.channels));
        if (waiting.empty()) waitingBits = 1;
    }
};

Encoder::Encoder(const std::string& path, const Encoding& e, const audio::Format& in) : s_(std::make_unique<State>()) {
    State& s = *s_;
    const Details& d = find(e.format);
    const std::string name = d.info.name;
    if (in.dop || !in.channels || !in.rate) throw Error("cannot encode this audio");
    if (e.bits && e.bits != 16 && e.bits != 24 && e.bits != 32) throw Error("bits must be 16, 24 or 32");
    s.path = path;
    s.in = in;
    AVSampleFormat format = name == "opus" ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_FLTP;
    std::string codec = d.codec;
    if (d.info.lossless) {
        s.bits = e.bits ? e.bits : in.bits ? (in.bits <= 16 ? 16 : in.bits <= 24 ? 24 : 32) : name == "wav" ? 0 : 24;
        if (name == "flac" || name == "alac") s.bits = std::min(s.bits, 24u);
        if (name == "wav") codec = s.bits ? "pcm_s" + std::to_string(s.bits) + "le" : "pcm_f32le";
        const bool planar = name == "alac" || name == "wavpack";
        format = !s.bits ? AV_SAMPLE_FMT_FLT : s.bits == 16 ? (planar ? AV_SAMPLE_FMT_S16P : AV_SAMPLE_FMT_S16) : planar ? AV_SAMPLE_FMT_S32P : AV_SAMPLE_FMT_S32;
    }
    const AVCodec* encoder = avcodec_find_encoder_by_name(codec.c_str());
    if (!encoder) throw Error("this FFmpeg has no " + codec + " encoder");
    check(avformat_alloc_output_context2(&s.file, nullptr, d.muxer, path.c_str()), "cannot write " + path);
    s.codec = avcodec_alloc_context3(encoder);
    AVCodecContext& c = *s.codec;
    c.sample_fmt = format;
    c.sample_rate = int(in.rate);
    c.time_base = {1, c.sample_rate};
    if (s.bits) c.bits_per_raw_sample = int(s.bits);
    if (!in.mask || av_channel_layout_from_mask(&c.ch_layout, in.mask) < 0 || c.ch_layout.nb_channels != int(in.channels)) {
        av_channel_layout_uninit(&c.ch_layout);
        av_channel_layout_default(&c.ch_layout, int(in.channels));
    }
    const double quality = e.quality >= 0 ? e.quality : d.quality;
    if (d.info.lossless) c.compression_level = int(quality);
    else if (e.bitrate || d.bitrate) c.bit_rate = (e.bitrate ? e.bitrate : d.bitrate) * 1000LL;
    else { c.flags |= AV_CODEC_FLAG_QSCALE; c.global_quality = int(std::lround(quality * FF_QP2LAMBDA)); }
    if (s.file->oformat->flags & AVFMT_GLOBALHEADER) c.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(&c, encoder, nullptr), "cannot encode " + std::to_string(in.channels) + " channels at " + audio::rateName(in.rate) + " as " + name);
    s.stream = avformat_new_stream(s.file, nullptr);
    s.stream->time_base = c.time_base;
    check(avcodec_parameters_from_context(s.stream->codecpar, &c), "cannot write " + path);
    check(avio_open(&s.file->pb, ("file:" + path).c_str(), AVIO_FLAG_WRITE), "cannot write " + path);
    AVDictionary* options = nullptr;
    if (e.plain) s.file->flags |= AVFMT_FLAG_BITEXACT;
    else if (name == "wav") av_dict_set(&options, "rf64", "auto", 0); // beyond 4 GB
    const int begun = avformat_write_header(s.file, &options);
    av_dict_free(&options);
    check(begun, "cannot write " + path);
}
Encoder::~Encoder() = default;

void Encoder::write(const audio::Block& b) {
    State& s = *s_;
    if (!b.format.sameStream(s.in)) throw Error("the audio changes format midway, which " + s.path + " cannot hold");
    s.waiting.insert(s.waiting.end(), b.samples.begin(), b.samples.end());
    if (s.waitingBits) s.waitingBits = b.format.bits ? std::max(s.waitingBits, b.format.bits) : 0;
    s.encodeWaiting(false);
}

void Encoder::finish() {
    State& s = *s_;
    s.encodeWaiting(true);
    s.send(nullptr);
    check(av_write_trailer(s.file), "cannot write " + s.path);
    check(avio_closep(&s.file->pb), "cannot write " + s.path); // a full disk may show only here
}

} // namespace lv::convert
