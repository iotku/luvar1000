#include "render.h"

#include "controller.h"
#include "file_dialogs.h"
#include "places.h"
#include "audio/cue.h"
#include "convert/batch.h"
#include "visualisation.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>

namespace lv::ui {

using Clock = std::chrono::steady_clock;
static double since(Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); }

class FileHearing : public Hearing { // the sound up to a moment of our choice
    static constexpr double kKept = 1; // seconds, more than any of them looks back
    audio::Format format_;
    std::vector<float> samples_; // interleaved
    size_t first_ = 0, end_ = 0; // frames of the file: the first one in samples_, and the one after the last heard
    const double apart_;

public:
    FileHearing(const audio::Format& format, double apart) : format_(format), apart_(apart) {}
    bool isPlaying() const override { return true; }
    double apart() const override { return apart_; }
    size_t have() const { return first_ + samples_.size() / format_.channels; }
    void add(const audio::Block& b) { samples_.insert(samples_.end(), b.samples.begin(), b.samples.end()); }
    void hear(size_t end) {
        end_ = end;
        const size_t kept = size_t(kKept * format_.rate);
        if (end_ < first_ + 4 * kept) return; // not each time
        const size_t gone = std::min(have(), end_ - kept) - first_;
        samples_.erase(samples_.begin(), samples_.begin() + long(gone * format_.channels));
        first_ += gone;
    }
    audio::Player::Sound sound(size_t frames) const override { // silence before the beginning and after the end
        audio::Player::Sound out{format_.rate, format_.channels, format_.mask, std::vector<float>(frames * format_.channels)};
        const size_t from = std::max(first_, end_ - std::min(end_, frames)), to = std::min(have(), end_);
        if (from < to) std::copy(samples_.begin() + long((from - first_) * format_.channels), samples_.begin() + long((to - first_) * format_.channels), out.samples.end() - long((end_ - from) * format_.channels));
        return out;
    }
};

// What the threads share
struct VideoRender::Work {
    using Item = std::variant<QImage, audio::Block>;
    static constexpr size_t kMostPictures = 12;
    static constexpr double kMostSound = 4; // seconds, that wait to be drawn
    const convert::Open open;
    audio::Track track;
    const std::string path, unfinished;
    const RenderSettings settings;

    std::mutex mutex; // for what follows
    std::condition_variable changed;
    std::optional<audio::Format> format; // once the file is open
    double length = 0;
    std::deque<audio::Block> sound; // to be drawn
    double ready = 0;               // seconds of it
    bool read = false;              // all of it is there
    std::deque<Item> waiting;       // to be encoded, in this order
    size_t pictures = 0;            // among them
    std::vector<QImage> spare;      // to be drawn on again, as fresh memory takes time
    bool drawn = false, encoded = false;
    std::atomic<bool> stopped{false};
    std::exception_ptr error;
    Rendered result;
    std::thread reader, encoder;

    static std::string temporary(const std::string& path) {
        const size_t dot = path.rfind('.');
        if (dot == path.npos) throw audio::Error("not .mp4 or .mkv: " + path);
        return path.substr(0, dot) + ".unfinished" + path.substr(dot);
    }
    Work(convert::Open o, audio::Track t, std::string p, RenderSettings s) : open(std::move(o)), track(std::move(t)), path(std::move(p)), unfinished(temporary(path)), settings(std::move(s)) {
        if (std::error_code none; std::filesystem::equivalent(path, track.path, none)) throw audio::Error("this would replace the original");
        track.cancelled = [this] { return stopped.load(); };
        reader = std::thread([this] { guarded([this] { readAll(); }); });
        encoder = std::thread([this] { guarded([this] { encodeAll(); }); });
    }
    ~Work() {
        { std::lock_guard lock(mutex); stopped = true; }
        changed.notify_all();
        reader.join();
        encoder.join();
    }
    template <class F> void guarded(F f) {
        try { f(); }
        catch (...) {
            std::lock_guard lock(mutex);
            if (!error) error = std::current_exception();
        }
        changed.notify_all();
    }
    bool over() const { return stopped || error; } // locked

    void readAll() {
        const auto source = audio::cutToTrack(open(track), track);
        const audio::Format f = source->info().format;
        if (!f.rate || !f.channels || f.dop) throw audio::Error("this sound cannot be drawn");
        { std::lock_guard lock(mutex); format = f; length = source->info().length; }
        changed.notify_all();
        for (audio::Block b; source->read(b);) {
            if (!b.format.sameStream(f)) throw audio::Error("the audio changes format midway");
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return over() || ready < kMostSound; });
            if (over()) return;
            ready += b.seconds();
            sound.push_back(std::move(b));
        }
        std::lock_guard lock(mutex);
        read = true;
    }

    void encodeAll() {
        std::unique_lock lock(mutex);
        changed.wait(lock, [this] { return over() || format; });
        if (over()) return;
        lock.unlock();
        struct Remover { const std::string& path; ~Remover() { std::remove(path.c_str()); } }; // does nothing once it has its name
        convert::VideoFile file(unfinished, settings.video, *format);
        const Remover remover{unfinished};
        double busy = 0;
        for (;;) {
            lock.lock();
            changed.wait(lock, [this] { return over() || drawn || !waiting.empty(); });
            if (over()) return;
            const bool last = waiting.empty();
            Item item;
            if (!last) {
                item = std::move(waiting.front());
                waiting.pop_front();
            }
            lock.unlock();
            const auto began = Clock::now();
            auto* picture = std::get_if<QImage>(&item);
            if (last) file.finish();
            else if (picture) file.picture(reinterpret_cast<const uint32_t*>(picture->constBits()), size_t(picture->bytesPerLine()) / 4);
            else file.sound(std::get<audio::Block>(item));
            busy += since(began);
            if (last) break;
            if (!picture) continue;
            { std::lock_guard again(mutex); --pictures; spare.push_back(std::move(*picture)); }
            changed.notify_all();
        }
        if (std::rename(unfinished.c_str(), path.c_str())) throw audio::Error("cannot write " + path);
        lock.lock();
        result.encoding = busy;
        result.encoder = file.encoder();
        result.refused = file.refused();
        encoded = true;
    }
};

VideoRender::VideoRender(convert::Open open, audio::Track track, std::string path, RenderSettings settings)
    : work_(std::make_shared<Work>(std::move(open), std::move(track), std::move(path), std::move(settings))), began_(Clock::now()) {}
VideoRender::~VideoRender() = default;
double VideoRender::at() const { return double(result_.pictures) / work_->settings.video.rate; }
double VideoRender::length() const { std::lock_guard lock(work_->mutex); return work_->length; }
const Rendered& VideoRender::result() const { return result_; }

VideoRender::State VideoRender::go(double seconds) {
    Work& w = *work_;
    const auto began = Clock::now();
    do {
        std::unique_lock lock(w.mutex);
        if (w.error) std::rethrow_exception(w.error);
        if (over_) {
            if (!w.encoded) return State::Waiting;
            result_.encoding = w.result.encoding;
            result_.encoder = w.result.encoder;
            result_.refused = w.result.refused;
            result_.took = since(began_);
            return State::Done;
        }
        if (!w.format) return State::Waiting;
        const audio::Format format = *w.format;
        const int rate = w.settings.video.rate;
        const size_t from = size_t(std::llround(double(result_.pictures) * format.rate / rate)), end = size_t(std::llround(double(result_.pictures + 1) * format.rate / rate));
        if (!hearing_) {
            hearing_ = std::make_unique<FileHearing>(format, 1.0 / rate);
            picture_.reset(Visualisation::make(w.settings.kind, hearing_.get()));
            if (!picture_) throw audio::Error("no such visualisation: " + w.settings.kind.toStdString());
            picture_->setOptions(w.settings.options);
        }
        while (hearing_->have() < end && !w.sound.empty()) {
            audio::Block b = std::move(w.sound.front());
            w.sound.pop_front();
            w.ready -= b.seconds();
            hearing_->add(b);
            w.waiting.push_back(std::move(b));
        }
        if (hearing_->have() < end && !w.read) { lock.unlock(); w.changed.notify_all(); return State::Waiting; }
        if (from >= hearing_->have()) {
            if (!result_.pictures) throw audio::Error("there is no sound in it");
            result_.music = double(hearing_->have()) / format.rate;
            w.drawn = over_ = true;
            lock.unlock();
            w.changed.notify_all();
            continue;
        }
        if (w.pictures >= Work::kMostPictures) return State::Waiting;
        QImage onto;
        if (!w.spare.empty()) { onto = std::move(w.spare.back()); w.spare.pop_back(); }
        lock.unlock();
        w.changed.notify_all();
        if (onto.isNull()) onto = QImage(w.settings.video.width, w.settings.video.height, QImage::Format_RGB32);
        hearing_->hear(end);
        const auto drawing = Clock::now();
        picture_->next(onto);
        result_.drawing += since(drawing);
        ++result_.pictures;
        lock.lock();
        ++w.pictures;
        w.waiting.push_back(std::move(onto));
        lock.unlock();
        w.changed.notify_all();
    } while (since(began) < seconds);
    return State::Busy;
}

// The window

static constexpr char kLast[] = "video/last";
static constexpr std::pair<const char*, QSize> kSizes[] = {{"1280 x 720", {1280, 720}}, {"1920 x 1080", {1920, 1080}}, {"2560 x 1440", {2560, 1440}}, {"3840 x 2160 (4K)", {3840, 2160}}, {"1080 x 1920 (upright)", {1080, 1920}}, {"1080 x 1080 (square)", {1080, 1080}}};

RenderDialog::RenderDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), kind_(new QComboBox), size_(new QComboBox), rate_(new QComboBox), codec_(new QComboBox), encoder_(new QComboBox), music_(new QComboBox),
      options_(new QWidget), folder_(new QLineEdit), beside_(new QCheckBox("Same folder as the original files")), overwrite_(new QCheckBox("Replace existing files")) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("render");
    setWindowTitle("Video of a visualisation");
    resize(480, 0);
    kind_->setObjectName("kind");
    for (auto& k : Visualisation::kinds()) kind_->addItem(k.name, k.id);
    optionRows_ = new QFormLayout(options_);
    optionRows_->setContentsMargins(0, 0, 0, 0);
    size_->setObjectName("size");
    for (auto& [name, size] : kSizes) size_->addItem(name, size);
    rate_->setObjectName("rate");
    for (const int r : {30, 60}) rate_->addItem(QString("%1 pictures a second").arg(r), r);
    codec_->setObjectName("codec");
    codec_->addItem("H.264 (plays everywhere)", "h264");
    codec_->addItem("AV1 (smaller)", "av1");
    encoder_->addItem("Graphics card, if it can", "");
    encoder_->addItem("Processor", "software");
    encoder_->setObjectName("encoder");
    music_->setObjectName("music");
    music_->addItem("AAC (.mp4)", "mp4");
    music_->addItem("FLAC, lossless (.mkv)", "mkv");
    folder_->setObjectName("folder");
    beside_->setObjectName("beside");
    auto* destination = new QWidget;
    auto* row = new QHBoxLayout(destination);
    row->setContentsMargins(0, 0, 0, 0);
    auto* choose = new QPushButton("...");
    choose->setFixedWidth(32);
    choose->setAutoDefault(false);
    row->addWidget(folder_, 1);
    row->addWidget(choose);
    auto* form = new QFormLayout;
    form->addRow("Visualisation", kind_);
    form->addRow(options_);
    form->addRow("Size", size_);
    form->addRow("Speed", rate_);
    form->addRow("Video", codec_);
    form->addRow("Encode with", encoder_);
    form->addRow("Music", music_);
    form->addRow("Destination", destination);
    form->addRow("", beside_);
    form->addRow("", overwrite_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* go = buttons->addButton("Make video", QDialogButtonBox::AcceptRole);
    go->setDefault(true);
    auto* all = new QVBoxLayout(this);
    all->addLayout(form);
    all->addStretch(1);
    all->addWidget(buttons);
    connect(kind_, &QComboBox::currentIndexChanged, this, [this] { fillOptions({}); });
    connect(beside_, &QCheckBox::toggled, destination, &QWidget::setDisabled);
    connect(choose, &QPushButton::clicked, this, [this] { if (const QString f = lasting(QFileDialog::getExistingDirectory(this, "Destination", folder_->text())); !f.isEmpty()) folder_->setText(f); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        const QJsonObject o = current();
        c_->settings().setValue(kLast, QJsonDocument(o).toJson(QJsonDocument::Compact));
        if (renderTracks(c_, tracks_, o, parentWidget())) accept();
    });
    show(QJsonDocument::fromJson(c_->settings().value(kLast).toByteArray()).object());
}
void RenderDialog::fillOptions(const QJsonObject& chosen) {
    while (optionRows_->rowCount()) optionRows_->removeRow(0);
    const std::unique_ptr<Visualisation> v(Visualisation::make(kind_->currentData().toString(), c_));
    if (v) for (auto& c : v->choices()) {
        auto* box = new QComboBox;
        box->setObjectName(c.key);
        for (auto& [name, value] : c.values) box->addItem(name, value);
        box->setCurrentIndex(std::max(0, box->findData(chosen[c.key].toInt(c.usual))));
        optionRows_->addRow(c.name, box);
    }
    options_->setVisible(optionRows_->rowCount());
}
QJsonObject RenderDialog::current() const {
    QJsonObject options;
    for (auto* b : options_->findChildren<QComboBox*>()) options[b->objectName()] = b->currentData().toInt();
    const QSize size = size_->currentData().toSize();
    return {{"kind", kind_->currentData().toString()}, {"options", options}, {"width", size.width()}, {"height", size.height()}, {"rate", rate_->currentData().toInt()}, {"codec", codec_->currentData().toString()},
            {"encoder", encoder_->currentData().toString()}, {"file", music_->currentData().toString()}, {"folder", folder_->text().trimmed()}, {"beside", beside_->isChecked()}, {"overwrite", overwrite_->isChecked()}};
}
void RenderDialog::show(const QJsonObject& o) {
    const auto choose = [](QComboBox* b, const QVariant& v, int otherwise) { const int i = b->findData(v); b->setCurrentIndex(i < 0 ? otherwise : i); };
    choose(kind_, o["kind"].toString(), 0);
    fillOptions(o["options"].toObject());
    choose(size_, QSize(o["width"].toInt(), o["height"].toInt()), 1);
    choose(rate_, o["rate"].toInt(), 1);
    choose(codec_, o["codec"].toString(), 0);
    choose(encoder_, o["encoder"].toString(), 0);
    choose(music_, o["file"].toString(), 0);
    folder_->setText(o["folder"].toString(QDir::homePath() + "/Videos"));
    beside_->setChecked(o["beside"].toBool());
    overwrite_->setChecked(o["overwrite"].toBool());
}

namespace {

struct Video { audio::Track track; std::string path; };

// One video after the other, drawn whenever the main thread has nothing else to do
class Queue : public QObject {
    static constexpr double kAtOnce = 0.008; // seconds, after which the windows have their turn
    const convert::Open open_;
    const std::vector<Video> videos_;
    const RenderSettings settings_;
    const bool replace_;
    ProgressDialog* const shown_;
    size_t next_ = 0, made_ = 0;
    std::unique_ptr<VideoRender> now_;
    QTimer timer_;
    double told_ = -1;

public:
    // For the dialog's thread, which only waits
    struct Over { std::mutex mutex; std::condition_variable changed; bool yes = false; };
    const std::shared_ptr<Over> over = std::make_shared<Over>();

    Queue(convert::Open open, std::vector<Video> videos, RenderSettings settings, bool replace, ProgressDialog* shown)
        : QObject(shown), open_(std::move(open)), videos_(std::move(videos)), settings_(std::move(settings)), replace_(replace), shown_(shown) {
        connect(&timer_, &QTimer::timeout, this, &Queue::go);
        timer_.start(0);
    }
    ~Queue() override { finish(); }

private:
    void finish() {
        now_.reset();
        timer_.stop();
        { std::lock_guard lock(over->mutex); over->yes = true; }
        over->changed.notify_all();
    }
    void go() {
        if (*shown_->cancelled() || (!now_ && next_ == videos_.size())) return finish();
        const Video& v = videos_[now_ ? next_ - 1 : next_];
        const QString name = QFileInfo(qt(v.path)).fileName();
        try {
            if (!now_) {
                ++next_;
                told_ = -1;
                if (!replace_ && QFileInfo::exists(qt(v.path))) throw audio::Error("it exists");
                if (!QDir().mkpath(QFileInfo(qt(v.path)).path())) throw audio::Error("cannot make its folder");
                now_ = std::make_unique<VideoRender>(open_, v.track, v.path, settings_);
            }
            const auto state = now_->go(kAtOnce);
            timer_.setInterval(state == VideoRender::State::Waiting ? 2 : 0);
            if (state == VideoRender::State::Done) {
                const Rendered& r = now_->result();
                qInfo("%s", qPrintable(QString("%1: %2 pictures with %3 in %4 s").arg(name).arg(r.pictures).arg(qt(r.encoder)).arg(r.took, 0, 'f', 1)));
                now_.reset();
            } else if (now_->at() >= told_ + 0.5) {
                told_ = now_->at();
                const double length = now_->length();
                const QString which = videos_.size() > 1 ? QString("%1 of %2: ").arg(next_).arg(videos_.size()) : QString();
                shown_->step(size_t((double(next_ - 1) + (length > 0 ? std::min(1.0, told_ / length) : 0)) * 1000), videos_.size() * 1000, which + name);
            }
        } catch (const std::exception& e) {
            now_.reset();
            shown_->problem(name + ": " + qt(e.what()));
        }
    }
};

} // namespace

ProgressDialog* renderTracks(Controller* c, const std::vector<core::TrackRef>& tracks, const QJsonObject& o, QWidget* parent) {
    RenderSettings s;
    s.kind = o["kind"].toString();
    s.options = o["options"].toObject();
    s.video.width = o["width"].toInt();
    s.video.height = o["height"].toInt();
    s.video.rate = o["rate"].toInt();
    s.video.codec = std8(o["codec"].toString());
    s.video.encoder = std8(o["encoder"].toString());
    std::vector<core::Track> all;
    for (auto& t : tracks) all.push_back(*t);
    std::vector<Video> videos;
    try {
        // Named as the converter names files, with another ending
        for (auto& j : convert::plan(all, std8(o["folder"].toString()), "", {}, false, convert::Join::None, o["beside"].toBool()))
            videos.push_back({audio::Track{j.tracks[0].path, j.tracks[0].subsong, j.tracks[0].start, j.tracks[0].end, j.tracks[0].tags}, j.out.substr(0, j.out.rfind('.')) + "." + std8(o["file"].toString())});
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, "Video", qt(e.what()));
        return nullptr;
    }
    if (videos.empty()) return nullptr;
    auto* p = new ProgressDialog(videos.size() == 1 ? QString("Making a video") : QString("Making %1 videos").arg(videos.size()), parent);
    auto* queue = new Queue(c->opener(), std::move(videos), std::move(s), o["overwrite"].toBool(), p);
    p->run([over = queue->over, stop = p->cancelled()] {
        std::unique_lock lock(over->mutex);
        while (!over->yes && !*stop) over->changed.wait_for(lock, std::chrono::milliseconds(100));
    });
    p->show();
    return p;
}

} // namespace lv::ui
