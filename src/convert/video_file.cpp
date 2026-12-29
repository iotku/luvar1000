#include "video_file.h"

#include "audio/output.h"
#include "audio/resampler.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>

namespace lv::convert {

using audio::Error;

namespace {

struct Kind {
    const char* name;
    AVHWDeviceType device; // that pictures have to be copied to; NONE if it does so itself
    AVPixelFormat pixels;
    std::vector<std::pair<const char*, const char*>> options; // meant to be about as good as x264's crf 18
    int64_t bitrate = 0;
};
const std::vector<Kind>& kinds() {
    static const std::vector<Kind> all = {
        {"h264_nvenc", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {{"preset", "p4"}, {"rc", "vbr"}, {"cq", "19"}, {"b", "0"}}},
        {"h264_vaapi", AV_HWDEVICE_TYPE_VAAPI, AV_PIX_FMT_NV12, {{"rc_mode", "CQP"}, {"qp", "20"}, {"async_depth", "4"}}},
        {"h264_qsv", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {{"global_quality", "20"}}},
        {"h264_videotoolbox", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {}, 20'000'000},
        {"libx264", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {{"preset", "veryfast"}, {"crf", "18"}}},
        {"libopenh264", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_YUV420P, {}, 16'000'000},
        {"av1_nvenc", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {{"preset", "p4"}, {"rc", "vbr"}, {"cq", "26"}, {"b", "0"}}},
        {"av1_vaapi", AV_HWDEVICE_TYPE_VAAPI, AV_PIX_FMT_NV12, {{"rc_mode", "CQP"}, {"global_quality", "90"}, {"async_depth", "4"}}}, // of 255
        {"av1_qsv", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_NV12, {{"global_quality", "26"}}},
        {"libsvtav1", AV_HWDEVICE_TYPE_NONE, AV_PIX_FMT_YUV420P, {{"preset", "10"}, {"crf", "26"}}}};
    return all;
}
bool isSoftware(const Kind& k) { return std::string_view(k.name).starts_with("lib"); }
std::string codecOf(const Kind& k) { return std::string_view(k.name).find("av1") == std::string_view::npos ? "h264" : "av1"; }

std::string reason(int code) {
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}
struct Timed { // from here to the end of the block
    double& to;
    const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    explicit Timed(double& t) : to(t) {}
    ~Timed() { to += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); }
};
int check(int code, const std::string& what) { if (code < 0) throw Error(what + ": " + reason(code)); return code; }

} // namespace

__attribute__((always_inline)) static inline void convertAll(const uint32_t* pixels, size_t across, int width, int height, uint8_t* bright, size_t brightAcross, uint8_t* colours, size_t coloursAcross) {
    // Plain loops over whole rows, which compilers turn into vector instructions
    const auto brightness = [width](const uint32_t* in, uint8_t* out) {
        for (int x = 0; x < width; ++x) {
            const uint32_t p = in[x];
            out[x] = uint8_t(16 + (((p >> 16 & 255) * 47 + (p >> 8 & 255) * 157 + (p & 255) * 16 + 128) >> 8));
        }
    };
    for (int y = 0; y < height; y += 2) {
        const uint32_t *a = pixels + size_t(y) * across, *b = a + across;
        brightness(a, bright + size_t(y) * brightAcross);
        brightness(b, bright + size_t(y + 1) * brightAcross);
        uint8_t* out = colours + size_t(y / 2) * coloursAcross;
        for (int x = 0; x < width / 2; ++x) {
            const uint32_t one = a[2 * x], two = a[2 * x + 1], three = b[2 * x], four = b[2 * x + 1];
            const auto mean = [&](int by) { return int(((one >> by & 255) + (two >> by & 255) + (three >> by & 255) + (four >> by & 255) + 2) >> 2); };
            const int red = mean(16), green = mean(8), blue = mean(0);
            out[2 * x] = uint8_t((-26 * red - 86 * green + 112 * blue + (128 << 8) + 128) >> 8);
            out[2 * x + 1] = uint8_t((112 * red - 102 * green - 10 * blue + (128 << 8) + 128) >> 8);
        }
    }
}

#ifdef __x86_64__ // where the usual instructions take several times as long
__attribute__((target("avx2"))) static void convertFast(const uint32_t* pixels, size_t across, int width, int height, uint8_t* bright, size_t brightAcross, uint8_t* colours, size_t coloursAcross) {
    convertAll(pixels, across, width, height, bright, brightAcross, colours, coloursAcross);
}
#endif
void toVideo(const uint32_t* pixels, size_t across, int width, int height, uint8_t* bright, size_t brightAcross, uint8_t* colours, size_t coloursAcross) {
#ifdef __x86_64__
    static const bool fast = __builtin_cpu_supports("avx2");
    if (fast) return convertFast(pixels, across, width, height, bright, brightAcross, colours, coloursAcross);
#endif
    convertAll(pixels, across, width, height, bright, brightAcross, colours, coloursAcross);
}

struct VideoFile::State {
    std::string path, encoder;
    std::vector<std::string> refused;
    VideoSettings settings;
    AVFormatContext* file = nullptr;
    struct Part {
        AVCodecContext* codec = nullptr;
        AVStream* stream = nullptr;
        int64_t position = 0;
    } pictures, music;
    AVBufferRef *device = nullptr, *surfaces = nullptr;
    AVPixelFormat pixels = AV_PIX_FMT_NV12;
    std::vector<AVFrame*> frames; // used again once the encoder has let go of them
    AVPacket* packet = av_packet_alloc();
    std::vector<uint8_t> mixed; // colours, where the encoder wants them apart
    audio::Format format; // of the music, after the resampler
    std::unique_ptr<audio::Resampler> resampler;
    audio::Quantiser quantiser;
    std::vector<double> waiting;
    std::vector<int32_t> integers;
    Spent spent;
    AVFrame* last = nullptr; // of frames

    // Encoding has a thread of its own, and so has copying to the graphics card, so that the next picture can be converted meanwhile
    using Frame = std::unique_ptr<AVFrame, void (*)(AVFrame*)>;
    using Item = std::variant<Frame, audio::Block>;
    static Frame owned(AVFrame* f) { return {f, [](AVFrame* x) { av_frame_free(&x); }}; }
    struct Line { // from one thread to the next
        static constexpr size_t kMost = 4; // pictures
        std::deque<Item> items;
        size_t pictures = 0; // among them
        bool complete = false;
    };
    std::mutex mutex; // for what follows
    std::condition_variable changed;
    Line made, copied; // the second only with a graphics card
    bool stopped = false;
    std::exception_ptr problem;
    std::thread copier, thread; // once the file is open. Until they end, uploaded and the second of spent belong to the first, and all above but for frames, last, mixed and the first of spent to the other
    Frame uploaded{nullptr, nullptr}; // the last one on the graphics card

    std::optional<Item> take(Line& from) { // none: that was all, or it ends early
        std::unique_lock lock(mutex);
        changed.wait(lock, [&] { return stopped || problem || from.complete || !from.items.empty(); });
        if (stopped || problem || from.items.empty()) return {};
        std::optional<Item> out(std::move(from.items.front()));
        from.items.pop_front();
        if (out->index() == 0) --from.pictures;
        lock.unlock();
        changed.notify_all();
        return out;
    }
    void put(Line& to, Item item) {
        {
            std::unique_lock lock(mutex);
            const bool picture = item.index() == 0;
            changed.wait(lock, [&] { return stopped || problem || !picture || to.pictures < Line::kMost; });
            if (problem) std::rethrow_exception(problem);
            to.pictures += picture;
            to.items.push_back(std::move(item));
        }
        changed.notify_all();
    }
    void end(Line& l) { { std::lock_guard lock(mutex); l.complete = true; } changed.notify_all(); }
    template <class F> void guarded(F f) {
        try { f(); }
        catch (...) {
            { std::lock_guard lock(mutex); if (!problem) problem = std::current_exception(); }
            changed.notify_all();
        }
    }
    void start() {
        if (surfaces) copier = std::thread([this] { guarded([this] {
            while (auto item = take(made)) {
                if (auto* f = std::get_if<Frame>(&*item)) *f = upload(f->get());
                put(copied, std::move(*item));
            }
            end(copied);
        }); });
        thread = std::thread([this] { guarded([this] {
            while (const auto item = take(surfaces ? copied : made)) {
                if (auto* f = std::get_if<Frame>(&*item)) { const Timed t(spent.encoding); send(pictures, f->get()); }
                else hear(std::get<audio::Block>(*item));
            }
        }); });
    }
    void join() { for (auto* t : {&copier, &thread}) if (t->joinable()) t->join(); }
    Frame upload(const AVFrame* f) {
        const Timed t(spent.copying);
        if (!f->opaque || !uploaded) {
            uploaded = owned(av_frame_alloc());
            check(av_hwframe_get_buffer(surfaces, uploaded.get(), 0), "no memory on the graphics card");
            check(av_hwframe_transfer_data(uploaded.get(), f, 0), "cannot copy a picture to the graphics card");
        }
        Frame there = owned(av_frame_clone(uploaded.get()));
        if (!there) throw Error("no memory for a picture");
        check(av_frame_copy_props(there.get(), f), "cannot encode " + path);
        there->opaque = nullptr;
        return there;
    }
    void hear(const audio::Block& b) {
        if (!resampler) return write(b);
        if (const audio::Block made = resampler->process(b); made.frames()) write(made);
    }

    ~State() {
        { std::lock_guard lock(mutex); stopped = true; }
        changed.notify_all();
        join();
        made.items.clear();
        copied.items.clear();
        uploaded.reset();
        if (file && file->pb) avio_closep(&file->pb);
        for (auto& f : frames) av_frame_free(&f);
        close();
        avcodec_free_context(&music.codec);
        avformat_free_context(file);
        av_packet_free(&packet);
    }
    void add(AVFrame* f, bool repeated) {
        f->pts = pictures.position++;
        auto mine = owned(av_frame_clone(f)); // free() leaves the picture alone until that is gone
        if (!mine) throw Error("no memory for a picture");
        mine->opaque = repeated ? this : nullptr; // then it is on the graphics card already
        put(made, std::move(mine));
    }
    void close() {
        avcodec_free_context(&pictures.codec);
        av_buffer_unref(&surfaces);
        av_buffer_unref(&device);
    }

    void open(const Kind& k) { // the encoder of pictures
        const AVCodec* codec = avcodec_find_encoder_by_name(k.name);
        if (!codec) throw Error("this FFmpeg does not have it");
        AVCodecContext& c = *(pictures.codec = avcodec_alloc_context3(codec));
        c.width = settings.width;
        c.height = settings.height;
        c.time_base = {1, settings.rate};
        c.framerate = {settings.rate, 1};
        c.gop_size = settings.rate * 2;
        c.bit_rate = k.bitrate * settings.width * settings.height / (1920 * 1080);
        c.pix_fmt = pixels = k.pixels;
        c.color_range = AVCOL_RANGE_MPEG;
        c.colorspace = AVCOL_SPC_BT709;
        c.color_primaries = AVCOL_PRI_BT709;
        c.color_trc = AVCOL_TRC_BT709;
        if (file->oformat->flags & AVFMT_GLOBALHEADER) c.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        if (k.device != AV_HWDEVICE_TYPE_NONE) {
            check(av_hwdevice_ctx_create(&device, k.device, nullptr, nullptr, 0), "no such device");
            surfaces = av_hwframe_ctx_alloc(device);
            auto* s = reinterpret_cast<AVHWFramesContext*>(surfaces->data);
            c.pix_fmt = s->format = AV_PIX_FMT_VAAPI;
            s->sw_format = k.pixels;
            s->width = c.width;
            s->height = c.height;
            s->initial_pool_size = 24;
            check(av_hwframe_ctx_init(surfaces), "no memory for pictures there");
            c.hw_frames_ctx = av_buffer_ref(surfaces);
        }
        AVDictionary* options = nullptr;
        for (auto& [key, value] : k.options) av_dict_set(&options, key, value, 0);
        const int code = avcodec_open2(&c, codec, &options);
        av_dict_free(&options);
        if (code < 0) throw Error(reason(code));
        encoder = k.name;
    }

    AVStream* add(const AVCodecContext* c) {
        AVStream* s = avformat_new_stream(file, nullptr);
        s->time_base = c->time_base;
        check(avcodec_parameters_from_context(s->codecpar, c), "cannot write " + path);
        return s;
    }

    void send(Part& to, const AVFrame* f) {
        check(avcodec_send_frame(to.codec, f), "cannot encode " + path);
        for (;;) {
            const int got = avcodec_receive_packet(to.codec, packet);
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return;
            check(got, "cannot encode " + path);
            if (&to == &pictures && !packet->duration) packet->duration = 1;
            av_packet_rescale_ts(packet, to.codec->time_base, to.stream->time_base);
            packet->stream_index = to.stream->index;
            check(av_interleaved_write_frame(file, packet), "cannot write " + path);
        }
    }

    AVFrame* free() { // a picture in the computer's memory
        for (auto* f : frames) if (av_frame_is_writable(f)) return f;
        AVFrame* f = frames.emplace_back(av_frame_alloc());
        f->format = pixels;
        f->width = settings.width;
        f->height = settings.height;
        f->color_range = AVCOL_RANGE_MPEG;
        f->colorspace = AVCOL_SPC_BT709;
        f->color_primaries = AVCOL_PRI_BT709;
        f->color_trc = AVCOL_TRC_BT709;
        check(av_frame_get_buffer(f, 0), "no memory for a picture");
        return f;
    }

    void write(const audio::Block& b) {
        waiting.insert(waiting.end(), b.samples.begin(), b.samples.end());
        encode(false);
    }
    void encode(bool all) { // of waiting
        const size_t channels = format.channels, size = size_t(music.codec->frame_size) * channels;
        size_t at = 0;
        for (; waiting.size() - at >= size || (all && at < waiting.size()); at += std::min(size, waiting.size() - at)) {
            const size_t count = std::min(size, waiting.size() - at);
            AVFrame* f = av_frame_alloc();
            const std::unique_ptr<AVFrame, void (*)(AVFrame*)> owner(f, [](AVFrame* x) { av_frame_free(&x); });
            f->nb_samples = int(count / channels);
            f->format = music.codec->sample_fmt;
            f->sample_rate = music.codec->sample_rate;
            check(av_channel_layout_copy(&f->ch_layout, &music.codec->ch_layout), "cannot encode " + path);
            check(av_frame_get_buffer(f, 0), "cannot encode " + path);
            if (f->format == AV_SAMPLE_FMT_FLTP) {
                for (size_t i = 0; i < count; ++i) reinterpret_cast<float*>(f->extended_data[i % channels])[i / channels] = float(waiting[at + i]);
            } else {
                audio::Block part{format, {waiting.begin() + long(at), waiting.begin() + long(at + count)}};
                quantiser.convert(part, uint32_t(music.codec->bits_per_raw_sample), integers);
                if (f->format == AV_SAMPLE_FMT_S16) std::transform(integers.begin(), integers.end(), reinterpret_cast<int16_t*>(f->data[0]), [](int32_t v) { return int16_t(v >> 16); });
                else std::copy(integers.begin(), integers.end(), reinterpret_cast<int32_t*>(f->data[0]));
            }
            f->pts = music.position;
            music.position += f->nb_samples;
            send(music, f);
        }
        waiting.erase(waiting.begin(), waiting.begin() + long(at));
    }
};

VideoFile::VideoFile(const std::string& path, const VideoSettings& settings, const audio::Format& sound) : s_(std::make_unique<State>()) {
    State& s = *s_;
    s.path = path;
    s.settings = settings;
    if (settings.width < 16 || settings.height < 16 || settings.width % 2 || settings.height % 2 || settings.rate < 1) throw Error("a video needs an even width and height, and a rate");
    if (sound.dop || !sound.channels || !sound.rate) throw Error("cannot encode this audio");
    const bool lossless = path.ends_with(".mkv");
    if (!lossless && !path.ends_with(".mp4")) throw Error("not .mp4 or .mkv: " + path);
    check(avformat_alloc_output_context2(&s.file, nullptr, lossless ? "matroska" : "mp4", path.c_str()), "cannot write " + path);

    bool known = false;
    for (auto& k : kinds()) {
        const bool any = settings.encoder.empty() || (settings.encoder == "software" && isSoftware(k));
        if (any ? codecOf(k) != settings.codec : settings.encoder != k.name) continue;
        known = true;
        try { s.open(k); break; }
        catch (const Error& e) { s.refused.push_back(std::string(k.name) + ": " + e.what()); s.close(); }
    }
    if (!known) throw Error(settings.encoder.empty() || settings.encoder == "software" ? "unknown codec: " + settings.codec : "unknown encoder: " + settings.encoder);
    if (!s.pictures.codec) {
        std::string all = "no encoder works";
        for (auto& r : s.refused) all += "\n  " + r;
        throw Error(all);
    }
    s.pictures.stream = s.add(s.pictures.codec);
    s.pictures.stream->avg_frame_rate = {settings.rate, 1};

    s.format = sound;
    if (sound.rate > (lossless ? 192000u : 96000u)) s.format.rate = sound.rate % 44100 ? 96000 : 88200;
    if (s.format.rate != sound.rate) { s.resampler = std::make_unique<audio::Resampler>(sound, s.format.rate); s.format.bits = 0; }
    const AVCodec* codec = avcodec_find_encoder_by_name(lossless ? "flac" : "aac");
    if (!codec) throw Error("this FFmpeg cannot encode the music");
    AVCodecContext& c = *(s.music.codec = avcodec_alloc_context3(codec));
    const bool low = sound.bits && sound.bits <= 16;
    c.sample_fmt = !lossless ? AV_SAMPLE_FMT_FLTP : low ? AV_SAMPLE_FMT_S16 : AV_SAMPLE_FMT_S32;
    if (lossless) c.bits_per_raw_sample = low ? 16 : 24;
    else c.bit_rate = 160'000LL * sound.channels;
    c.sample_rate = int(s.format.rate);
    c.time_base = {1, c.sample_rate};
    if (!sound.mask || av_channel_layout_from_mask(&c.ch_layout, sound.mask) < 0 || c.ch_layout.nb_channels != int(sound.channels)) {
        av_channel_layout_uninit(&c.ch_layout);
        av_channel_layout_default(&c.ch_layout, int(sound.channels));
    }
    if (s.file->oformat->flags & AVFMT_GLOBALHEADER) c.flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(&c, codec, nullptr), "cannot encode the music");
    s.music.stream = s.add(&c);

    check(avio_open(&s.file->pb, ("file:" + path).c_str(), AVIO_FLAG_WRITE), "cannot write " + path);
    check(avformat_write_header(s.file, nullptr), "cannot write " + path);
    s.start();
}
VideoFile::~VideoFile() = default;

const std::string& VideoFile::encoder() const { return s_->encoder; }
const std::vector<std::string>& VideoFile::refused() const { return s_->refused; }

void VideoFile::picture(const uint32_t* pixels, size_t across) {
    State& s = *s_;
    const auto began = std::chrono::steady_clock::now();
    AVFrame* f = s.last = s.free();
    const int width = s.settings.width, height = s.settings.height;
    if (s.pixels == AV_PIX_FMT_NV12) toVideo(pixels, across, width, height, f->data[0], size_t(f->linesize[0]), f->data[1], size_t(f->linesize[1]));
    else {
        s.mixed.resize(size_t(width) * size_t(height / 2));
        toVideo(pixels, across, width, height, f->data[0], size_t(f->linesize[0]), s.mixed.data(), size_t(width));
        for (int y = 0; y < height / 2; ++y)
            for (int x = 0; x < width; ++x) f->data[1 + x % 2][y * f->linesize[1 + x % 2] + x / 2] = s.mixed[size_t(y) * size_t(width) + size_t(x)];
    }
    s.spent.converting += std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    s.add(f, false);
}

void VideoFile::again() {
    State& s = *s_;
    if (s.last) return s.add(s.last, true);
    const std::vector<uint32_t> black(size_t(s.settings.width) * size_t(s.settings.height));
    picture(black.data(), size_t(s.settings.width));
}
VideoFile::Spent VideoFile::spent() const { return s_->spent; }

void VideoFile::sound(const audio::Block& b) {
    s_->put(s_->made, b);
}

void VideoFile::finish() {
    State& s = *s_;
    s.end(s.made);
    s.join();
    if (s.problem) std::rethrow_exception(s.problem);
    if (s.resampler) if (const audio::Block last = s.resampler->finish(); last.frames()) s.write(last);
    s.encode(true);
    s.send(s.music, nullptr);
    s.send(s.pictures, nullptr);
    check(av_write_trailer(s.file), "cannot write " + s.path);
    check(avio_closep(&s.file->pb), "cannot write " + s.path); // a full disk may show only here
}

} // namespace lv::convert
