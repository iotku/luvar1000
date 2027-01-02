#include "render.h"
#include "spectrum.h"

#include "controller.h"
#include "file_dialogs.h"
#include "places.h"
#include "audio/cue.h"
#include "convert/batch.h"
#include "core/titleformat.h"
#include "component_visual.h"
#include "visualisation.h"

#include <QApplication>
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
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <variant>

namespace lv::ui {

using Clock = std::chrono::steady_clock;
static double since(Clock::time_point from) { return std::chrono::duration<double>(Clock::now() - from).count(); }

class FileHearing : public Hearing { // the sound up to a moment of our choice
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
        const size_t kept = std::max(size_t(format_.rate), kMostFrames); // more than any of them looks back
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
    using Item = std::variant<QImage, audio::Block, bridge::FilmPicture>; // the last: of a component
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
    // Of a component
    std::thread film;
    std::shared_ptr<components::Host> host; // once it is there
    std::deque<bridge::FilmPicture> drawings; // from it
    size_t made = 0;     // pictures
    size_t taken = 0;    // of those, as the worker may use the place of one again once it was taken
    double music = 0;    // seconds
    double drawing = 0;  // seconds that we waited for it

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
        if (!settings.component.id.empty()) film = std::thread([this] { guarded([this] { filmAll(); }); });
    }
    ~Work() {
        stop();
        if (film.joinable()) film.join();
        reader.join();
        encoder.join();
    }
    void stop() {
        std::shared_ptr<components::Host> h;
        { std::lock_guard lock(mutex); stopped = true; if (!drawn || !settings.component.stage) h = host; } // it may go on with the next video
        changed.notify_all();
        if (h) h->kill(); // it may be busy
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

    // In place of go(): asks the component for some pictures ahead, so that it need not wait for us
    void filmAll() {
        constexpr size_t kAhead = bridge::kFilmPlaces - 1; // as a picture may only come once the next one is drawn, and not each step has one
        constexpr double kSoundAhead = 0.5; // seconds, as some look at what is about to be heard
        const int rate = settings.video.rate;
        bridge::PageCallbacks calls;
        const auto stage = settings.component.stage;
        const bool live = stage && stage->host->alive();
        // The worker may still bring a picture after we are gone, so it only knows what passes them on until then
        const auto pass = live ? stage : std::make_shared<FilmStage>();
        pass->tell([this](bridge::FilmPicture p) { { std::lock_guard lock(mutex); drawings.push_back(std::move(p)); } changed.notify_all(); });
        struct Leave { FilmStage& from; ~Leave() { from.tell({}); } } const leave{*pass};
        if (!live) calls.film = [pass](bridge::FilmPicture p) { pass->drawn(std::move(p)); };
        auto opened = live ? stage->host : settings.component.open(std::move(calls));
        std::unique_lock lock(mutex);
        host = opened;
        changed.wait(lock, [this] { return over() || format; });
        if (over() || !opened) return;
        const audio::Format f = *format;
        lock.unlock();
        if (live && stage->work) stage->work->waitForDone();
        if (!live) opened->film();
        bridge::PlayerState state;
        state.active = state.playing = 1;
        state.number = state.started = live ? (1u << 30) + ++stage->films : 1; // after all that the player told it
        state.commands = bridge::kEnd;
        state.lists.resize(1);
        state.lists[0].key = state.lists[0].count = 1;
        state.lists[0].changed = true;
        state.index = 0;
        state.on = true;
        state.track = components::fromTrack(settings.track);
        opened->tell(state);
        if (!live) opened->showPanel(settings.component.id, settings.component.settings, uint32_t(settings.video.width), uint32_t(settings.video.height));
        if (!live || stage->films == 1) opened->filmFrom(uint32_t(rate), uint32_t(settings.video.width), uint32_t(settings.video.height));

        size_t have = 0, sent = 0; // frames that were taken from sound, and that it knows
        std::vector<bridge::Chunk> fresh;
        size_t asked = 0;
        for (;;) {
            lock.lock();
            const auto began = Clock::now();
            const size_t from = size_t(std::llround(double(asked) * f.rate / rate)), wanted = from + size_t((kSoundAhead + 1.0 / rate) * f.rate);
            bool all = false;
            const auto take = [&] {
                bool took = false;
                while (have < wanted && !sound.empty()) {
                    audio::Block b = std::move(sound.front());
                    sound.pop_front();
                    ready -= b.seconds();
                    have += b.frames();
                    fresh.push_back({f.rate, f.channels, f.mask, b.samples});
                    waiting.push_back(std::move(b));
                    took = true;
                }
                all = read && sound.empty();
                return took;
            };
            bool more = false, ask = false;
            const bool waits = drawings.empty() && asked > made;
            const auto next = [&] {
                if (take()) more = true;
                ask = (have >= wanted || (all && from < have)) && asked - taken < kAhead;
                return over() || more || ask || (pictures < kMostPictures && !drawings.empty()) || (all && from >= have && made == asked) || !host->alive();
            };
            while (!changed.wait_for(lock, std::chrono::milliseconds(100), next)) {} // nobody tells when its worker ends
            if (waits) drawing += since(began);
            if (over()) return;
            if (drawings.empty() && !opened->alive()) throw audio::Error("the visualization stopped working");
            if (all && from >= have && made == asked) {
                if (!made) throw audio::Error("there is no sound in it");
                music = double(have) / f.rate;
                drawn = true;
                return; // the others are told
            }
            std::optional<bridge::FilmPicture> p;
            if (pictures < kMostPictures && !drawings.empty()) {
                p = std::move(drawings.front());
                drawings.pop_front();
            }
            lock.unlock();
            if (more) changed.notify_all();
            if (ask) {
                opened->filmStep(uint32_t(asked + 1), {double(asked) / rate, true, double(sent) / f.rate, std::exchange(fresh, {})});
                sent = have;
                ++asked;
            }
            if (!p) continue;
            if (p->data() && (int(p->width) != settings.video.width || int(p->height) != settings.video.height)) throw audio::Error("the visualization cannot be that large");
            lock.lock();
            ++made;
            ++pictures;
            waiting.push_back(std::move(*p));
            lock.unlock();
            changed.notify_all();
        }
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
            auto* drawing = std::get_if<bridge::FilmPicture>(&item);
            if (last) file.finish();
            else if (drawing && drawing->data()) file.picture(reinterpret_cast<const uint32_t*>(drawing->data()), drawing->width);
            else if (drawing) file.again();
            else if (picture) file.picture(reinterpret_cast<const uint32_t*>(picture->constBits()), size_t(picture->bytesPerLine()) / 4);
            else file.sound(std::get<audio::Block>(item));
            busy += since(began);
            if (last) break;
            if (!picture && !drawing) continue;
            {
                std::lock_guard again(mutex);
                --pictures;
                if (picture) spare.push_back(std::move(*picture)); else ++taken;
            }
            changed.notify_all();
        }
        if (std::rename(unfinished.c_str(), path.c_str())) throw audio::Error("cannot write " + path);
        lock.lock();
        result.encoding = busy;
        result.spent = file.spent();
        result.encoder = file.encoder();
        result.refused = file.refused();
        encoded = true;
    }
};

VideoRender::VideoRender(convert::Open open, audio::Track track, std::string path, RenderSettings settings)
    : work_(std::make_shared<Work>(std::move(open), std::move(track), std::move(path), std::move(settings))), began_(Clock::now()) {}
VideoRender::~VideoRender() {
    if (work_->settings.component.id.empty() || !work_->settings.component.later) return;
    work_->stop();
    work_->settings.component.later([work = std::move(work_)] {}); // as Wine may be starting
}
void RenderPace::at(double music) {
    const auto now = Clock::now();
    if (last_.empty() && music <= 0) return; // it starts, which says nothing about how fast it will be
    if (!last_.empty() && music < last_.back().second) last_.clear(); // one failed, and does not count
    last_.emplace_back(now, music);
    while (now - last_[0].first > std::chrono::seconds(10)) last_.pop_front();
}
double RenderPace::speed() const {
    if (last_.empty()) return 0;
    const double seconds = std::chrono::duration<double>(last_.back().first - last_[0].first).count();
    return seconds >= 1 ? (last_.back().second - last_[0].second) / seconds : 0;
}
double RenderPace::took() const { return since(began_); }
QString RenderPace::text(double left) const {
    QString out = qt(core::formatTime(took())) + " elapsed";
    if (const double s = speed(); s > 0 && left >= 0) out += ", " + qt(core::formatTime(left / s)) + " left";
    return out;
}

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
            result_.spent = w.result.spent;
            result_.encoder = w.result.encoder;
            result_.refused = w.result.refused;
            result_.took = since(began_);
            if (w.film.joinable()) { result_.music = w.music; result_.drawing = w.drawing; }
            return State::Done;
        }
        if (w.film.joinable()) {
            result_.pictures = w.made;
            over_ = w.encoded;
            if (over_) continue;
            return State::Waiting;
        }
        if (!w.format) return State::Waiting;
        const audio::Format format = *w.format;
        const int rate = w.settings.video.rate;
        const size_t from = size_t(std::llround(double(result_.pictures) * format.rate / rate)), end = size_t(std::llround(double(result_.pictures + 1) * format.rate / rate));
        if (!hearing_) {
            hearing_ = std::make_unique<FileHearing>(format, 1.0 / rate);
            picture_.reset(Visualisation::make(w.settings.kind, hearing_.get()));
            if (!picture_) throw audio::Error("no such visualization: " + w.settings.kind.toStdString());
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
static const QString kOfComponent = "component/"; // followed by its name, "/" and the visualisation's id
// As it was set up for the last video, or where it was used last
static bridge::Bytes settingsOf(Controller* c, const QString& component, const QString& id) {
    if (const QByteArray own = c->settings().value("video/" + component + "/" + id).toByteArray(); !own.isEmpty()) return {own.begin(), own.end()};
    for (auto* w : QApplication::allWidgets()) if (const auto* v = qobject_cast<ComponentVisual*>(w); v && v->component() == component && v->id() == id && !v->settings().empty()) return v->settings();
    const QByteArray kept = c->settings().value("visualisations/" + component + "/" + id).toByteArray();
    return {kept.begin(), kept.end()};
}
static constexpr std::pair<const char*, QSize> kSizes[] = {{"1280 x 720", {1280, 720}}, {"1920 x 1080", {1920, 1080}}, {"2560 x 1440", {2560, 1440}}, {"3840 x 2160 (4K)", {3840, 2160}}, {"1080 x 1920 (upright)", {1080, 1920}}, {"1080 x 1080 (square)", {1080, 1080}}};

RenderDialog::RenderDialog(Controller* controller, std::vector<core::TrackRef> tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), kind_(new QComboBox), size_(new QComboBox), rate_(new QComboBox), codec_(new QComboBox), encoder_(new QComboBox), music_(new QComboBox),
      options_(new QWidget), folder_(new QLineEdit), beside_(new QCheckBox("Same folder as the original files")), overwrite_(new QCheckBox("Replace existing files")), place_(new QWidget), hint_(new QLabel("The video begins as this looks now. Right-click it for its settings; F11 shows it on the whole screen.")), play_(new QPushButton("Play")) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("render");
    setWindowTitle("Video of a visualization");
    resize(1000, 420);
    kind_->setObjectName("kind");
    for (auto& k : Visualisation::kinds()) kind_->addItem(k.name, k.id);
    for (auto& o : c_->offers()) for (auto& v : o.visuals) if (v.panel && v.visual && o.problem.empty()) kind_->addItem(qt(v.name), kOfComponent + qt(o.component.name) + "/" + qt(v.id));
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
    form->addRow("Visualization", kind_);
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
    // It hears what is played, as any other
    place_->setObjectName("preview");
    place_->setMinimumSize(320, 180);
    place_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    place_->installEventFilter(this);
    hint_->setWordWrap(true);
    play_->setObjectName("play");
    play_->setAutoDefault(false);
    play_->setToolTip("The preview moves with what is played");
    auto* below = new QHBoxLayout;
    below->addWidget(hint_, 1);
    below->addWidget(play_, 0, Qt::AlignTop);
    auto* left = new QVBoxLayout;
    left->addWidget(place_, 1);
    left->addLayout(below);
    auto* right = new QVBoxLayout;
    right->addLayout(form);
    right->addStretch(1);
    auto* both = new QHBoxLayout;
    both->addLayout(left, 1);
    both->addLayout(right);
    auto* all = new QVBoxLayout(this);
    all->addLayout(both, 1);
    all->addWidget(buttons);
    const auto playing = [this] { play_->setVisible(!c_->isPlaying()); };
    playing();
    connect(c_, &Controller::stateChanged, this, playing);
    connect(play_, &QPushButton::clicked, c_, &Controller::play);
    connect(kind_, &QComboBox::currentIndexChanged, this, [this] { fillOptions({}); preview(); });
    connect(size_, &QComboBox::currentIndexChanged, this, &RenderDialog::fitPreview);
    connect(beside_, &QCheckBox::toggled, destination, &QWidget::setDisabled);
    connect(choose, &QPushButton::clicked, this, [this] { if (const QString f = lasting(QFileDialog::getExistingDirectory(this, "Destination", folder_->text())); !f.isEmpty()) folder_->setText(f); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        const QJsonObject o = current();
        c_->settings().setValue(kLast, QJsonDocument(o).toJson(QJsonDocument::Compact));
        if (renderTracks(c_, tracks_, o, parentWidget(), qobject_cast<ComponentVisual*>(shown_))) accept();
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
        connect(box, &QComboBox::currentIndexChanged, this, [this] { if (auto* v = qobject_cast<Visualisation*>(shown_)) v->setOptions(current()["options"].toObject()); });
        optionRows_->addRow(c.name, box);
    }
    options_->setVisible(optionRows_->rowCount());
}
void RenderDialog::preview() {
    delete std::exchange(shown_, nullptr);
    const QString kind = kind_->currentData().toString();
    if (const QStringList parts = kind.split('/'); kind.startsWith(kOfComponent) && parts.size() == 3) {
        auto* v = new ComponentVisual(c_, parts[1], parts[2], kind_->currentText(), settingsOf(c_, parts[1], parts[2]), place_);
        v->beForVideo();
        connect(v, &ComponentVisual::settingsChanged, this, [this, v] { c_->settings().setValue("video/" + v->component() + "/" + v->id(), QByteArray(reinterpret_cast<const char*>(v->settings().data()), qsizetype(v->settings().size()))); });
        shown_ = v;
    } else if (auto* v = Visualisation::make(kind, c_, place_)) {
        v->setOptions(current()["options"].toObject());
        connect(v, &Visualisation::optionsChanged, this, [this, v] { // with its own menu
            const QJsonObject o = v->options();
            for (auto& c : v->choices()) if (auto* box = options_->findChild<QComboBox*>(c.key)) box->setCurrentIndex(std::max(0, box->findData(o[c.key].toInt(c.usual))));
        });
        shown_ = v;
    }
    hint_->setVisible(qobject_cast<ComponentVisual*>(shown_));
    fitPreview();
    if (shown_) shown_->show();
}
void RenderDialog::fitPreview() { // in the shape of the video
    if (!shown_) return;
    QRect r({}, size_->currentData().toSize().scaled(place_->size(), Qt::KeepAspectRatio));
    r.moveCenter(place_->rect().center());
    shown_->setGeometry(r);
}
bool RenderDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched == place_ && event->type() == QEvent::Resize) fitPreview();
    return QDialog::eventFilter(watched, event);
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
    choose(size_, QSize(o["width"].toInt(), o["height"].toInt()), 1);
    { const QSignalBlocker once(kind_); choose(kind_, o["kind"].toString(), 0); }
    fillOptions(o["options"].toObject());
    preview();
    choose(rate_, o["rate"].toInt(), 1);
    choose(codec_, o["codec"].toString(), 0);
    choose(encoder_, o["encoder"].toString(), 0);
    choose(music_, o["file"].toString(), 0);
    folder_->setText(o["folder"].toString(QDir::homePath() + "/Videos"));
    beside_->setChecked(o["beside"].toBool());
    overwrite_->setChecked(o["overwrite"].toBool());
}

namespace {

struct Video { core::Track track; std::string path; };

// One video after the other, drawn whenever the main thread has nothing else to do
class Queue : public QObject {
    static constexpr double kAtOnce = 0.008; // seconds, after which the windows have their turn
    const convert::Open open_;
    const std::vector<Video> videos_;
    RenderSettings settings_;
    const bool replace_;
    ProgressDialog* const shown_;
    size_t next_ = 0;
    double made_ = 0; // seconds of video, before this one
    RenderPace pace_;
    std::set<QString> encoders_;
    std::unique_ptr<VideoRender> now_;
    QTimer timer_;
    std::optional<Clock::time_point> told_;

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
    void tell(const Video& v, const QString& name) {
        if (told_ && since(*told_) < 0.25) return;
        told_ = Clock::now();
        const double at = now_->at(), length = now_->length() > 0 ? now_->length() : v.track.length;
        pace_.at(made_ + at);
        bool known = length > 0;
        double left = std::max(0.0, length - at);
        for (size_t i = next_; i < videos_.size(); ++i) { left += videos_[i].track.length; known &= videos_[i].track.length > 0; }
        QStringList now;
        if (at <= 0) now += "Starting...";
        else {
            now += qt(core::formatTime(at)) + (length > 0 ? " of " + qt(core::formatTime(length)) : QString());
            now += QString("%1 pictures").arg(now_->pictures());
            if (const double s = pace_.speed(); s > 0) now += QString("%1 a second (%2)").arg(s * settings_.video.rate, 0, 'f', 0).arg(qt(convert::speedText(s)));
        }
        const QString which = videos_.size() > 1 ? QString("%1 of %2: ").arg(next_).arg(videos_.size()) : QString();
        shown_->step(size_t((double(next_ - 1) + (length > 0 ? std::min(1.0, at / length) : 0)) * 1000), videos_.size() * 1000,
                     which + name + "\n" + now.join(", ") + "\n" + pace_.text(known ? left : -1));
    }
    void finish() {
        now_.reset();
        timer_.stop();
        if (settings_.component.stage) settings_.component.later([stage = std::move(settings_.component.stage)] {}); // its worker may take a moment to end
        { std::lock_guard lock(over->mutex); over->yes = true; }
        over->changed.notify_all();
    }
    void go() {
        if (*shown_->cancelled() || (!now_ && next_ == videos_.size())) {
            if (made_ > 0) shown_->sum(QString("%1 of video in %2, %3, with %4").arg(qt(core::formatTime(made_)), qt(core::formatTime(pace_.took())), qt(convert::speedText(made_ / pace_.took())), QStringList(encoders_.begin(), encoders_.end()).join(" and ")));
            return finish();
        }
        const Video& v = videos_[now_ ? next_ - 1 : next_];
        const QString name = QFileInfo(qt(v.path)).fileName();
        try {
            if (!now_) {
                ++next_;
                if (!replace_ && QFileInfo::exists(qt(v.path))) throw audio::Error("it exists");
                if (!QDir().mkpath(QFileInfo(qt(v.path)).path())) throw audio::Error("cannot make its folder");
                RenderSettings s = settings_;
                s.track = v.track;
                now_ = std::make_unique<VideoRender>(open_, audio::Track{v.track.path, v.track.subsong(), v.track.start(), v.track.end(), v.track.tags}, v.path, std::move(s));
            }
            const auto state = now_->go(kAtOnce);
            timer_.setInterval(state == VideoRender::State::Waiting ? 2 : 0);
            if (state == VideoRender::State::Done) {
                const Rendered& r = now_->result();
                const auto each = [&](double seconds) { return QString::number(seconds * 1000 / double(r.pictures), 'f', 2); };
                qInfo("%s", qPrintable(QString("%1: %2 pictures with %3 in %4 s. For each, %5 ms went into drawing, %6 into converting, %7 into copying to the graphics card and %8 into encoding, all at the same time").arg(name).arg(r.pictures).arg(qt(r.encoder)).arg(r.took, 0, 'f', 1).arg(each(r.drawing), each(r.spent.converting), each(r.spent.copying), each(r.spent.encoding))));
                made_ += r.music;
                encoders_.insert(qt(r.encoder));
                shown_->wrote(v.path);
                now_.reset();
            } else tell(v, name);
        } catch (const std::exception& e) {
            now_.reset();
            shown_->problem(name + ": " + qt(e.what()));
        }
    }
};

} // namespace

ProgressDialog* renderTracks(Controller* c, const std::vector<core::TrackRef>& tracks, const QJsonObject& o, QWidget* parent, ComponentVisual* preview) {
    RenderSettings s;
    s.kind = o["kind"].toString();
    s.options = o["options"].toObject();
    if (s.kind.startsWith(kOfComponent)) {
        const QStringList parts = s.kind.split('/');
        const auto offer = std::find_if(c->offers().begin(), c->offers().end(), [&](auto& o) { return parts.size() == 3 && qt(o.component.name) == parts[1]; });
        if (offer == c->offers().end()) { QMessageBox::warning(parent, "Video", "That component is not installed any more."); return nullptr; }
        s.component = {std8(parts[2]), settingsOf(c, parts[1], parts[2]), [c, component = offer->component](bridge::PageCallbacks calls) { return c->makeHost(component, std::move(calls)); },
                       [c](std::function<void()> f) { c->waitElsewhere(std::move(f)); }, nullptr};
    }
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
            videos.push_back({j.tracks[0], j.out.substr(0, j.out.rfind('.')) + "." + std8(o["file"].toString())});
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, "Video", qt(e.what()));
        return nullptr;
    }
    if (videos.empty()) return nullptr;
    if (preview && !s.component.id.empty()) s.component.stage = preview->take();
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
