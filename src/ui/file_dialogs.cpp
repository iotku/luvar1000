#include "file_dialogs.h"

#include "render.h"
#include "file_pictures.h"
#include "advanced.h"
#include "convert/batch.h"
#include "convert/program.h"
#include "convert/verify.h"
#include "steady.h"
#include "places.h"
#include "panels.h"

#include <QApplication>
#include <QThreadPool>
#include <QCheckBox>
#include <QTimer>
#include <QDir>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <chrono>
#include <map>
#include <set>

namespace lv::ui {

namespace {
constexpr char kPattern[] = "%album artist%/[%date% - ]%album%/[%discnumber%-]%tracknumber%. %title%",
    kJoinedPattern[] = "$if2(%album artist%,Various artists)/$if2(%album%,Joined tracks)", kName[] = "[%tracknumber%. ][%artist% - ]%title%",
    kAfar[] = "[%tracknumber%. ]%title%"; // of a track from a server, which has no name of its own

QString formatName(const std::string& f) {
    static const std::map<std::string, const char*> names{{"flac", "FLAC"}, {"alac", "Apple Lossless"}, {"wavpack", "WavPack"}, {"wav", "WAV"}, {"mp3", "MP3"}, {"opus", "Opus"}, {"vorbis", "Ogg Vorbis"}, {"aac", "AAC"}};
    const auto i = names.find(f);
    return i == names.end() ? qt(f) : i->second;
}
// MP3 has a list to choose from: LAME's levels of variable bitrate, with about what each gives, and the usual constant ones
constexpr int kMp3Levels[] = {245, 225, 190, 175, 165, 130, 115}, kMp3Bitrates[] = {320, 256, 224, 192, 160, 128, 96}, kOtherBitrate = -1;
constexpr int kMp3Bitrate(int kbits) { return 1000 + kbits; } // its number in the list, where a level is its own
QString mp3Name(const convert::Encoding& e) { return e.bitrate > 0 ? QString("MP3 %1 CBR").arg(e.bitrate) : QString("MP3 V%1").arg(int(std::max(0.0, e.quality))); }

convert::Encoding encodingOf(const QJsonObject& o) { // may throw
    convert::Encoding e;
    e.format = std8(o["format"].toString("flac"));
    if (e.format == convert::kCustom) { e.command = std8(o["command"].toString()); e.extension = std8(o["extension"].toString()); }
    if (e.format == convert::kCustom || convert::formatInfo(e.format).lossless) e.bits = uint32_t(std::max(0, o["bits"].toInt()));
    else e.bitrate = o["bitrate"].toInt();
    if (e.format == "mp3") e.quality = std::clamp(o["quality"].toInt(), 0, 9); // counts where there is no bitrate
    e.official = o["official"].toBool() && convert::officialProgram(e.format);
    if (e.format == "flac") e.quality = std::clamp(o["level"].toInt(convert::kFlacLevel), 0, convert::kMostFlacLevel);
    return e;
}
QString encodingName(const convert::Encoding& e) {
    if (e.format != convert::kCustom) return (e.format == "mp3" ? mp3Name(e) : formatName(e.format)) + (e.official ? QString(", ") + convert::officialProgram(e.format) : QString());
    try { if (const auto parts = convert::splitCommand(e.command); !parts.empty() && !parts[0].empty()) return QFileInfo(qt(parts[0])).fileName(); }
    catch (const std::exception&) {}
    return "Command line";
}
QString encodingName(const QJsonObject& o) { try { return encodingName(encodingOf(o)); } catch (const std::exception&) { return o["format"].toString(); } }

// With the settings that their authors call transparent, or the usual ones
constexpr struct { const char *name, *command, *extension; int bits; } kEncoders[] = {
    {"FLAC (flac)", "flac -s -8 -f -o %d -", "flac", 24},
    {"LAME MP3 (lame)", "lame --quiet -V 0 - %d", "mp3", 24},
    {"Musepack (mpcenc)", "mpcenc --silent --overwrite --standard - %d", "mpc", 16},
    {"Ogg Vorbis (oggenc)", "oggenc -Q -q 6 -o %d -", "ogg", 24},
    {"Opus (opusenc)", "opusenc --quiet --bitrate 160 - %d", "opus", 24},
    {"WavPack (wavpack)", "wavpack -q -y -h %s -o %d", "wv", 0},
};

QHBoxLayout* folderRow(QLineEdit* edit, QWidget* parent) {
    auto* row = new QHBoxLayout;
    auto* choose = new QPushButton("...");
    choose->setFixedWidth(32);
    row->addWidget(edit, 1);
    row->addWidget(choose);
    QObject::connect(choose, &QPushButton::clicked, parent, [edit, parent] {
        if (const QString f = lasting(QFileDialog::getExistingDirectory(parent, "Destination", edit->text())); !f.isEmpty()) edit->setText(f);
    });
    return row;
}
std::vector<core::Track> copies(const Tracks& tracks) {
    std::vector<core::Track> out;
    for (auto& t : tracks) out.push_back(*t);
    return out;
}
QJsonObject readObject(Controller* c, const QString& key) { return QJsonDocument::fromJson(c->settings().value(key).toByteArray()).object(); }
void writeObject(Controller* c, const QString& key, const QJsonObject& o) { c->settings().setValue(key, QJsonDocument(o).toJson(QJsonDocument::Compact)); }
} // namespace

// Progress

ProgressDialog::ProgressDialog(const QString& title, QWidget* parent)
    : QDialog(parent), bar_(new QProgressBar), now_(new QLabel), problems_(new QPlainTextEdit), button_(new QPushButton("Cancel")), open_(new QPushButton("Open folder")) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(560, 120);
    bar_->setRange(0, 0);
    now_->setTextFormat(Qt::PlainText);
    now_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // long names do not widen the window
    problems_->setReadOnly(true);
    problems_->hide();
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(now_);
    layout->addWidget(bar_);
    layout->addWidget(problems_, 1);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(open_);
    buttons->addWidget(button_);
    layout->addLayout(buttons);
    button_->setObjectName("cancel"); // and to close it
    open_->setObjectName("open_folder");
    open_->setAutoDefault(false);
    open_->hide();
    connect(open_, &QPushButton::clicked, this, [this] {
        showInFileManager(toShow());
        if (problems().isEmpty()) close(); // otherwise there is still something to read
    });
    connect(button_, &QPushButton::clicked, this, [this] {
        if (finished_) { close(); return; }
        cancel_ = true;
        button_->setEnabled(false);
        now_->setText("Stopping...");
    });
}
ProgressDialog::~ProgressDialog() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    if (!finished_ && after_) after_(); // what was done has been done
}
void ProgressDialog::run(std::function<void()> work, std::function<void()> finished) {
    after_ = std::move(finished);
    thread_ = std::thread([this, work = std::move(work)] {
        try { work(); }
        catch (const std::exception& e) { problem(qt(e.what())); }
        QMetaObject::invokeMethod(this, [this] {
            finished_ = true;
            thread_.join();
            if (after_) std::exchange(after_, {})();
            button_->setText("Close");
            button_->setEnabled(true);
            open_->setVisible(!first_.empty());
            QString text = cancel_ ? "Cancelled" : problems_->toPlainText().isEmpty() ? "Done" : "Done, with problems";
            if (activity_) {
                look();
                const auto all = activity_->now();
                if (const QString speed = qt(convert::speedText(all.speed())); !speed.isEmpty())
                    text += QString(": %1 of sound in %2, %3").arg(qt(core::formatTime(all.worked)), qt(core::formatTime(all.seconds)), speed);
            }
            if (!cancel_ && !sum_.isEmpty()) text += ": " + sum_;
            now_->setText(text);
            bar_->setRange(0, 1);
            bar_->setValue(1);
        });
    });
}
void ProgressDialog::step(size_t done, size_t total, const QString& text) {
    QMetaObject::invokeMethod(this, [this, done, total, text] {
        bar_->setRange(0, int(total));
        bar_->setValue(int(done));
        if (!cancel_) now_->setText(text);
    });
}
void ProgressDialog::problem(const QString& text) {
    QMetaObject::invokeMethod(this, [this, text] {
        if (problems_->isHidden()) { problems_->show(); resize(width(), std::max(height(), 280)); }
        problems_->appendPlainText(text);
    });
}
void ProgressDialog::wrote(const std::string& path) {
    QMetaObject::invokeMethod(this, [this, path] {
        if (first_.empty()) { first_ = path; folder_ = path.substr(0, path.rfind('/') + 1); }
        while (folder_.size() > 1 && path.compare(0, folder_.size(), folder_) != 0) folder_.resize(folder_.rfind('/', folder_.size() - 2) + 1);
    });
}
QString ProgressDialog::toShow() const { return qt(first_.substr(0, first_.find('/', folder_.size()))); }
void ProgressDialog::watch(std::shared_ptr<const convert::Activity> activity) {
    activity_ = std::move(activity);
    now_->setText("Starting...");
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this, timer] { if (finished_) timer->stop(); else look(); });
    timer->start(200);
}
void ProgressDialog::look() {
    const auto now = activity_->now();
    if (rows_.empty() && now.jobs > 1) { // a single file is what the bar below shows
        auto* all = new QWidget;
        auto* grid = new QGridLayout(all);
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setColumnStretch(0, 3);
        grid->setColumnStretch(1, 2);
        for (int i = 0; i < int(now.files.size()); ++i) {
            Row r{new QLabel, new QProgressBar, new QLabel};
            r.name->setTextFormat(Qt::PlainText);
            r.name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            r.speed->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            r.speed->setMinimumWidth(r.speed->fontMetrics().horizontalAdvance("0000x realtime"));
            r.bar->setObjectName("file");
            QSizePolicy keep = r.bar->sizePolicy(); // the lines stay where they are
            keep.setRetainSizeWhenHidden(true);
            r.bar->setSizePolicy(keep);
            grid->addWidget(r.name, i, 0);
            grid->addWidget(r.bar, i, 1);
            grid->addWidget(r.speed, i, 2);
            rows_.push_back(r);
        }
        grid->setRowStretch(int(rows_.size()), 1);
        auto* area = new QScrollArea;
        area->setObjectName("files");
        area->setFrameShape(QFrame::NoFrame);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidgetResizable(true);
        area->setWidget(all);
        static_cast<QVBoxLayout*>(layout())->insertWidget(0, area, 3);
        const int wanted = all->sizeHint().height(), most = 16 * wanted / std::max(1, int(rows_.size()));
        area->setMinimumHeight(std::min(wanted, most / 4));
        resize(std::max(width(), 720), height() + std::min(wanted, most) + layout()->spacing());
    }
    const auto show = [](QProgressBar* bar, double done, double length) {
        const int range = length > 0 ? 1000 : 0; // without a length it only moves
        if (bar->maximum() != range) bar->setRange(0, range);
        if (range) bar->setValue(int(std::clamp(done / length, 0.0, 1.0) * range));
    };
    for (size_t i = 0; i < rows_.size() && i < now.files.size(); ++i) {
        const auto& f = now.files[i];
        const Row& r = rows_[i];
        const QString path = qt(f.path);
        r.name->setText(QFileInfo(path).fileName());
        r.name->setToolTip(path);
        r.bar->setVisible(!path.isEmpty());
        if (!path.isEmpty()) show(r.bar, f.done, f.length);
        r.speed->setText(qt(convert::speedText(convert::Activity::speed(f))));
    }
    if (cancel_ || finished_) return;
    show(bar_, now.done, now.length);
    QStringList parts;
    if (now.allTracks > 1) parts += QString("%1 of %2 tracks").arg(now.tracks).arg(now.allTracks);
    else for (auto& f : now.files) if (!f.path.empty()) parts += QFileInfo(qt(f.path)).fileName();
    if (const QString speed = qt(convert::speedText(now.speed())); !speed.isEmpty()) parts += {speed, qt(core::formatTime(now.left())) + " left"};
    if (!parts.isEmpty()) now_->setText(parts.join(", "));
}
QString ProgressDialog::problems() const { return problems_->toPlainText(); }

// Presets

PresetList::PresetList(Controller* controller, const QString& key, Read read, Show show, std::function<QString()> suggest, QWidget* parent)
    : QWidget(parent), c_(controller), key_(key), read_(std::move(read)), show_(std::move(show)), suggest_(std::move(suggest)), list_(new QListWidget), load_(new QPushButton("Load")), remove_(new QPushButton("Delete")) {
    auto* save = new QPushButton("Save...");
    list_->setObjectName("presets");
    auto* row = new QHBoxLayout;
    for (auto* b : {load_, save, remove_}) { b->setAutoDefault(false); row->addWidget(b); } // Enter does what the dialog is for
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(new QLabel("Saved presets"));
    layout->addWidget(list_, 1);
    layout->addLayout(row);
    connect(load_, &QPushButton::clicked, this, &PresetList::load);
    connect(list_, &QListWidget::itemDoubleClicked, this, &PresetList::load);
    connect(save, &QPushButton::clicked, this, &PresetList::ask);
    connect(remove_, &QPushButton::clicked, this, &PresetList::remove);
    connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* now) { load_->setEnabled(now); remove_->setEnabled(now); });
    fill("");
}
void PresetList::fill(const QString& current) {
    list_->clear();
    list_->addItems(readObject(c_, key_).keys());
    const auto at = current.isEmpty() ? QList<QListWidgetItem*>{} : list_->findItems(current, Qt::MatchExactly | Qt::MatchCaseSensitive);
    list_->setCurrentItem(at.isEmpty() ? nullptr : at[0]);
    load_->setEnabled(!at.isEmpty());
    remove_->setEnabled(!at.isEmpty());
}
void PresetList::load() {
    if (auto* i = list_->currentItem()) show_(readObject(c_, key_)[i->text()].toObject());
}
void PresetList::save(const QString& name) {
    auto o = readObject(c_, key_);
    o[name] = read_();
    writeObject(c_, key_, o);
    fill(name);
}
void PresetList::ask() {
    const auto* i = list_->currentItem();
    const QString chosen = i ? i->text() : "";
    const QString name = QInputDialog::getText(this, "Save preset", "Name", QLineEdit::Normal, i ? chosen : suggest_()).trimmed();
    if (name.isEmpty()) return;
    if (name != chosen && readObject(c_, key_).contains(name)
        && QMessageBox::question(this, "Save preset", "There is a preset \"" + name + "\" already. Replace it?") != QMessageBox::Yes) return;
    save(name);
}
void PresetList::remove() {
    auto* i = list_->currentItem();
    if (!i) return;
    auto o = readObject(c_, key_);
    o.remove(i->text());
    writeObject(c_, key_, o);
    fill("");
}

// Converter

std::map<QString, size_t> lossySources(const Tracks& tracks) {
    std::map<QString, size_t> out;
    for (auto& t : tracks) {
        const char* name = audio::lossyName(std::string(t->information("codec").value_or("")));
        if (name && !(name == std::string_view("DTS") && t->information("encoding") == "lossless")) ++out[name]; // DTS has a lossless kind
    }
    return out;
}
static QString namesOf(const std::map<QString, size_t>& formats) {
    QStringList all;
    for (auto& [name, count] : formats) all += name;
    return all.join(", ");
}
static bool makesLossy(const QJsonObject& o) {
    const QString format = o["format"].toString("flac");
    if (format == convert::kCustom) return QStringList{"mp3", "mp2", "mpc", "ogg", "opus", "aac", "wma"}.contains(o["extension"].toString().remove('.').toLower()); // the others are lossless, or can be
    try { return !convert::formatInfo(std8(format)).lossless; } catch (const std::exception&) { return false; }
}
void confirmConversion(const Tracks& tracks, const QJsonObject& o, QWidget* parent, const std::function<void(const Tracks&)>& go) {
    const auto formats = makesLossy(o) ? lossySources(tracks) : std::map<QString, size_t>{};
    if (formats.empty()) return go(tracks);
    size_t count = 0;
    for (auto& f : formats) count += f.second;
    auto* ask = new QMessageBox(QMessageBox::Warning, "Converter", (tracks.size() == 1 ? QString("This track is lossy already (%1).") : count == tracks.size() ? QString("All %2 tracks are lossy already (%1).") : QString("%2 of %3 tracks are lossy already (%1)."))
        .arg(namesOf(formats)).replace("%2", QString::number(count)).replace("%3", QString::number(tracks.size())) + " Convert to " + encodingName(o) + " anyway?", QMessageBox::Cancel, parent);
    ask->setObjectName("lossy_again");
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setInformativeText("Lossy formats leave out part of the sound to save space. Doing that a second time leaves out more, so the new files sound worse than these, "
        "even at a higher bitrate, and nothing brings back what is lost.\n\nIt is better to keep the files as they are, or to convert from a lossless original such as a FLAC file. "
        "Converting makes sense if a device cannot play this format, or if smaller files matter more than the sound.");
    if (count < tracks.size() && !o["join"].toInt()) {
        Tracks rest;
        for (auto& t : tracks) if (lossySources({t}).empty()) rest.push_back(t);
        QObject::connect(ask->addButton("Only the lossless ones", QMessageBox::AcceptRole), &QPushButton::clicked, parent, [go, rest] { go(rest); });
    }
    QObject::connect(ask->addButton("Convert anyway", QMessageBox::DestructiveRole), &QPushButton::clicked, parent, [go, tracks] { go(tracks); });
    ask->setDefaultButton(QMessageBox::Cancel);
    ask->open();
}

ConverterDialog::ConverterDialog(Controller* controller, Tracks tracks, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), format_(new QComboBox), encoder_(new QComboBox), bits_(new QComboBox), profile_(new QComboBox), replayGain_(new QComboBox),
      bitrate_(new QSpinBox), level_(new QSpinBox), beside_(new QCheckBox("Same folder as the original files")), command_(new QLineEdit), extension_(new QLineEdit), folder_(new QLineEdit), pattern_(new QLineEdit), joinedPattern_(new QLineEdit), join_(new QComboBox), portable_(new QCheckBox("Only characters that Windows allows")),
      dsps_(new QCheckBox("Apply the active DSPs")), overwrite_(new QCheckBox("Replace existing files")), example_(new QLabel), bitsLabel_(new QLabel("Bits per sample")), bitrateLabel_(new QLabel("Bitrate")) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("converter");
    setWindowTitle("Converter setup");
    resize(720, 440);
    for (auto& f : convert::formats()) format_->addItem(formatName(f.name), f.name);
    format_->insertSeparator(format_->count());
    format_->addItem("Command line", convert::kCustom);
    format_->setObjectName("format");
    encoder_->setObjectName("encoder");
    encoder_->addItems({"FFmpeg (built in)", ""});
    encoder_->setToolTip("The program of the format's own authors makes the same sound data as it does anywhere else, with its own name in the file.\nIt has to be installed. The settings here are the same for both");
    command_->setObjectName("command");
    command_->setPlaceholderText("program and options, %d for the new file");
    command_->setToolTip("%d is the name of the new file, and %s that of a WAV file to read.\nWithout %s, the program gets the WAV file as its standard input.");
    extension_->setObjectName("extension");
    extension_->setPlaceholderText("such as mpc");
    auto* examples = new QPushButton("Examples");
    examples->setObjectName("examples");
    examples->setAutoDefault(false);
    auto* known = new QMenu(examples);
    for (auto& e : kEncoders) known->addAction(e.name, this, [this, &e] { command_->setText(e.command); extension_->setText(e.extension); bits_->setCurrentIndex(std::max(0, bits_->findData(e.bits))); });
    examples->setMenu(known);
    auto* commandRow = new QHBoxLayout;
    commandRow->addWidget(command_, 1);
    commandRow->addWidget(examples);
    bits_->addItem("As the source", 0);
    for (const int b : {16, 24, 32}) bits_->addItem(QString::number(b), b);
    bitrate_->setRange(0, 512);
    bitrate_->setSpecialValueText("Best choice of the format");
    bitrate_->setSuffix(" kbit/s");
    bitrate_->setObjectName("bitrate");
    profile_->setObjectName("profile");
    for (int i = 0; i < int(std::size(kMp3Levels)); ++i) profile_->addItem(QString("V%1 (VBR, about %2 kbit/s)").arg(i).arg(kMp3Levels[i]), i);
    profile_->insertSeparator(profile_->count());
    for (const int b : kMp3Bitrates) profile_->addItem(QString("%1 kbit/s CBR").arg(b), kMp3Bitrate(b));
    profile_->insertSeparator(profile_->count());
    profile_->addItem("Other bitrate", kOtherBitrate);
    profile_->setToolTip("VBR spends more on what is hard to encode, and gives the better sound for its size. V0 is the best.\nCBR is the same all the time");
    level_->setObjectName("level");
    level_->setRange(0, convert::kMostFlacLevel);
    level_->setToolTip("0 is the fastest, 8 gives the smallest files. The sound is the same with all");
    const auto address = [](auto& t) { return audio::isAddress(t->path); };
    const bool afar = std::any_of(tracks_.begin(), tracks_.end(), address), onlyAfar = std::all_of(tracks_.begin(), tracks_.end(), address) && afar;
    folder_->setPlaceholderText(afar ? "needed, as tracks come from a server" : "beside each file");
    folder_->setObjectName("folder");
    beside_->setObjectName("beside");
    beside_->setEnabled(!onlyAfar);
    beside_->setToolTip(onlyAfar ? "Tracks from a server have no folder here" : "Each new file goes right beside its original. Folders in the name pattern are left out.\nOriginals are never replaced" + QString(afar ? ".\nThose from a server go to the destination" : ""));
    pattern_->setObjectName("pattern");
    joinedPattern_->setObjectName("joined_pattern");
    for (auto* e : {pattern_, joinedPattern_}) e->setPlaceholderText("name of the source");
    join_->setObjectName("join");
    join_->addItems({"One for each track", "Join tracks that get the same name, such as albums", "Join all tracks into one"}); // as convert::Join
    join_->setToolTip("Joined files have a cue sheet in their tags, so that the tracks are still there");
    replayGain_->addItems({"None", "Track gain", "Album gain"});
    example_->setTextFormat(Qt::PlainText);
    example_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);

    auto* form = new QFormLayout;
    form->addRow("Output format", format_);
    auto* lossy = new QLabel;
    lossy->setObjectName("lossy_note");
    lossy->setWordWrap(true);
    if (const auto formats = lossySources(tracks_); !formats.empty())
        lossy->setText("\u26A0 " + namesOf(formats) + (tracks_.size() == 1 ? " is lossy already." : " files are lossy already.") + " Converting to a lossy format again makes it sound worse, whatever the bitrate.");
    form->addRow("", lossy);
    const auto showLossy = [this, form, lossy] { form->setRowVisible(lossy, !lossy->text().isEmpty() && makesLossy(current())); };
    connect(format_, &QComboBox::currentIndexChanged, this, showLossy);
    connect(extension_, &QLineEdit::textChanged, this, showLossy);
    form->addRow("Encoder", encoder_);
    form->addRow("Command", commandRow);
    form->addRow("File extension", extension_);
    form->addRow(bitsLabel_, bits_);
    form->addRow("Profile", profile_);
    form->addRow(bitrateLabel_, bitrate_);
    form->addRow("Compression level", level_);
    destination_ = folderRow(folder_, this);
    form->addRow("Destination", destination_);
    form->addRow("", beside_);
    form->addRow("Files", join_);
    form->addRow("Name pattern", pattern_);
    form->addRow("Name pattern", joinedPattern_);
    form->addRow("", example_);
    form->addRow("", portable_);
    form->addRow("", overwrite_);
    form->addRow("ReplayGain", replayGain_);
    form->addRow("", dsps_);

    auto* columns = new QHBoxLayout;
    columns->addWidget(new PresetList(c_, "converter/presets", [this] { return current(); }, [this](const QJsonObject& o) { show(o); }, [this] { return encodingName(current()); }), 1);
    columns->addLayout(form, 2);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* go = buttons->addButton("Convert", QDialogButtonBox::AcceptRole);
    go->setDefault(true);
    auto* all = new QVBoxLayout(this);
    all->addLayout(columns, 1);
    all->addWidget(buttons);

    const auto showBitrate = [this, form] {
        const bool mp3 = format_->currentData() == "mp3", other = profile_->currentData() == kOtherBitrate;
        if (mp3 && other && !bitrate_->value()) bitrate_->setValue(192);
        bitrate_->setRange(mp3 && other ? 8 : 0, mp3 ? 320 : 512);
        form->setRowVisible(profile_, mp3);
        const bool shown = mp3 ? other : format_->currentData() != convert::kCustom && !convert::formatInfo(std8(format_->currentData().toString())).lossless;
        for (auto* w : std::initializer_list<QWidget*>{bitrate_, bitrateLabel_}) w->setVisible(shown);
    };
    connect(profile_, &QComboBox::currentIndexChanged, this, showBitrate);
    connect(format_, &QComboBox::currentIndexChanged, this, [this, form, commandRow, showBitrate] {
        const std::string format = std8(format_->currentData().toString());
        const bool custom = format == convert::kCustom, lossless = custom || convert::formatInfo(format).lossless;
        form->setRowVisible(commandRow, custom);
        form->setRowVisible(extension_, custom);
        form->setRowVisible(level_, format == "flac");
        const char* program = convert::officialProgram(format);
        form->setRowVisible(encoder_, program);
        if (program) encoder_->setItemText(1, QString("%1 (%2)").arg(program, QStandardPaths::findExecutable(program).isEmpty() ? "official program, not installed" : "official program"));
        bitsLabel_->setText(custom ? "Most bits per sample" : "Bits per sample");
        for (auto* w : std::initializer_list<QWidget*>{bits_, bitsLabel_}) w->setVisible(lossless);
        showBitrate();
        showExample();
    });
    connect(portable_, &QCheckBox::toggled, this, &ConverterDialog::showExample);
    connect(beside_, &QCheckBox::toggled, this, [this] { showFolder(); showExample(); });
    showFolder();
    for (auto* e : {command_, extension_, folder_, pattern_, joinedPattern_}) connect(e, &QLineEdit::textChanged, this, &ConverterDialog::showExample);
    connect(join_, &QComboBox::currentIndexChanged, this, [this, form](int now) {
        form->setRowVisible(pattern_, now == 0);
        form->setRowVisible(joinedPattern_, now != 0);
        showExample();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        const QJsonObject o = current();
        confirmConversion(tracks_, o, this, [this, o](const Tracks& these) {
            writeObject(c_, "converter/last", o);
            if (convertTracks(c_, these, o, parentWidget())) accept();
        });
    });
    const QJsonObject last = readObject(c_, "converter/last");
    show(last.isEmpty() ? QJsonObject{{"format", "flac"}, {"pattern", kPattern}, {"folder", QDir::homePath() + "/Converted"}} : last);
    emit format_->currentIndexChanged(format_->currentIndex());
    emit join_->currentIndexChanged(join_->currentIndex());
}

QJsonObject ConverterDialog::current() const {
    QJsonObject o{{"format", format_->currentData().toString()}, {"bits", bits_->currentData().toInt()}, {"bitrate", bitrate_->value()}, {"level", level_->value()},
            {"folder", folder_->text().trimmed()}, {"beside", beside_->isChecked()}, {"pattern", pattern_->text().trimmed()}, {"join", join_->currentIndex()}, {"joined_pattern", joinedPattern_->text().trimmed()}, {"portable", portable_->isChecked()},
            {"replaygain", replayGain_->currentIndex()}, {"dsps", dsps_->isChecked()}, {"overwrite", overwrite_->isChecked()}};
    if (convert::officialProgram(std8(o["format"].toString()))) o["official"] = encoder_->currentIndex() == 1;
    if (o["format"] == "mp3") {
        const int chosen = profile_->currentData().toInt();
        if (chosen != kOtherBitrate) o["bitrate"] = std::max(0, chosen - kMp3Bitrate(0));
        o["quality"] = chosen >= 0 && chosen < kMp3Bitrate(0) ? chosen : 0;
    }
    if (o["format"] == convert::kCustom) { o["command"] = command_->text().trimmed(); o["extension"] = extension_->text().trimmed(); }
    return o;
}
void ConverterDialog::show(const QJsonObject& o) {
    format_->setCurrentIndex(std::max(0, format_->findData(o["format"].toString())));
    if (o.contains("command")) { command_->setText(o["command"].toString()); extension_->setText(o["extension"].toString()); } // others leave it for later
    encoder_->setCurrentIndex(o["official"].toBool());
    bits_->setCurrentIndex(std::max(0, bits_->findData(o["bits"].toInt())));
    const int bitrate = std::max(0, o["bitrate"].toInt());
    const bool mp3 = o["format"] == "mp3";
    const int entry = !mp3 ? 0 : profile_->findData(bitrate ? kMp3Bitrate(bitrate) : o["quality"].toInt());
    profile_->setCurrentIndex(entry >= 0 ? entry : bitrate ? profile_->findData(kOtherBitrate) : 0);
    bitrate_->setValue(mp3 && entry >= 0 ? 0 : bitrate);
    level_->setValue(o["level"].toInt(convert::kFlacLevel)); // older presets have none
    folder_->setText(o["folder"].toString());
    beside_->setChecked(o["beside"].toBool());
    pattern_->setText(o["pattern"].toString());
    join_->setCurrentIndex(std::clamp(o["join"].toInt(), 0, 2));
    joinedPattern_->setText(o["joined_pattern"].toString(kJoinedPattern));
    portable_->setChecked(o["portable"].toBool());
    replayGain_->setCurrentIndex(std::clamp(o["replaygain"].toInt(), 0, 2));
    dsps_->setChecked(o["dsps"].toBool());
    overwrite_->setChecked(o["overwrite"].toBool());
}
void ConverterDialog::showFolder() {
    const bool counts = !beside_->isChecked() || std::any_of(tracks_.begin(), tracks_.end(), [](auto& t) { return audio::isAddress(t->path); });
    for (int i = 0; i < destination_->count(); ++i) destination_->itemAt(i)->widget()->setEnabled(counts);
}
void ConverterDialog::showExample() {
    if (tracks_.empty()) return;
    try {
        const auto join = convert::Join(join_->currentIndex());
        const Tracks some(tracks_.begin(), tracks_.begin() + long(join == convert::Join::All ? std::min<size_t>(tracks_.size(), 1000) : 1)); // as this is done at each key
        example_->setText(qt(convert::plan(copies(some), std8(folder_->text().trimmed()), std8((join == convert::Join::None ? pattern_ : joinedPattern_)->text().trimmed()),
                                           encodingOf(current()), portable_->isChecked(), join, beside_->isChecked())[0].out));
    } catch (const std::exception& e) { example_->setText(qt(e.what())); }
    example_->setToolTip(example_->text());
}
ProgressDialog* convertTracks(Controller* c, const Tracks& tracks, const QJsonObject& o, QWidget* parent) {
    convert::Settings s;
    std::vector<convert::Job> jobs;
    try {
        s.encoding = encodingOf(o);
        const auto join = convert::Join(std::clamp(o["join"].toInt(), 0, 2));
        jobs = convert::plan(copies(tracks), std8(o["folder"].toString()), std8(join == convert::Join::None ? o["pattern"].toString() : o["joined_pattern"].toString(kJoinedPattern)),
                             s.encoding, o["portable"].toBool(), join, o["beside"].toBool());
    } catch (const std::exception& e) {
        QMessageBox::warning(parent, "Converter", qt(e.what()));
        return nullptr;
    }
    if (jobs.empty()) return nullptr;
    s.replace = o["overwrite"].toBool();
    s.replayGain.use = audio::ReplayGainMode::Use(std::clamp(o["replaygain"].toInt(), 0, 2));
    s.replayGain.preamp = c->settings().value("replaygain/preamp", 0).toDouble();
    s.replayGain.preampWithout = c->settings().value("replaygain/preamp_without", 0).toDouble();
    s.replayGain.preventClipping = c->settings().value("replaygain/prevent_clipping", true).toBool();
    s.pictures = [d = c->decoders()](const core::Track& t) {
        const auto bytes = d ? d->artwork(t.path) : bridge::Bytes{};
        std::vector<library::PictureData> out;
        if (!bytes.empty()) out.push_back({std::string(bytes.begin(), bytes.end()), library::kFront, "", ""});
        return out;
    };
    std::vector<components::Dsp> dsps;
    if (o["dsps"].toBool()) dsps = c->dsps();
    for (auto& d : dsps)
        if (d.component.path.empty()) { QMessageBox::warning(parent, "Converter", "The DSP " + qt(d.name) + " is not installed."); return nullptr; }

    auto* p = new ProgressDialog(QString("Converting %1 tracks to %2").arg(tracks.size()).arg(encodingName(s.encoding)), parent);
    const auto activity = std::make_shared<convert::Activity>();
    p->watch(activity);
    p->run([p, jobs, s, dsps, activity, open = c->opener()] {
        convert::Dsps chains;
        if (!dsps.empty()) chains.make = [&] { return std::make_unique<components::Chain>(dsps, true); }; // of their own, as playback goes on
        if (std::any_of(dsps.begin(), dsps.end(), [](auto& d) { return !components::isBuiltIn(d.component); })) chains.most = convert::kWorkers;
        convert::run(jobs, s, open, chains, 0, [p](const convert::Progress& now) {
            for (auto& w : now.warnings) p->problem(qt(now.file + ": " + w));
            if (!now.error.empty()) p->problem(qt(now.error));
            else if (now.written) p->wrote(now.file);
        }, p->cancelled(), activity.get());
    });
    p->show();
    return p;
}

void addConvertActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    if (const QJsonObject last = readObject(c, "converter/last"); !last.isEmpty())
        menu->addAction("Quick convert (" + encodingName(last).replace("&", "&&") + (last["join"].toInt() ? ", joined)" : ")"), c, [=] { confirmConversion(tracks, last, parent, [=](const Tracks& these) { convertTracks(c, these, last, parent); }); });
    const QJsonObject presets = readObject(c, "converter/presets");
    for (auto& name : presets.keys()) menu->addAction(QString(name).replace("&", "&&"), c, [=, o = presets[name].toObject()] { confirmConversion(tracks, o, parent, [=](const Tracks& these) { convertTracks(c, these, o, parent); }); });
    if (!menu->isEmpty()) menu->addSeparator();
    menu->addAction("Choose format and folder...", c, [=] { (new ConverterDialog(c, tracks, parent))->QDialog::show(); });
    menu->addAction("Video of a visualization...", c, [=] { (new RenderDialog(c, tracks, parent))->QDialog::show(); });
}

// ReplayGain

ProgressDialog* scanReplayGain(Controller* c, const Tracks& tracks, convert::Albums albums, QWidget* parent) {
    const auto work = std::make_shared<std::vector<convert::ScannedTrack>>(convert::planScan(copies(tracks), albums));
    const auto complete = std::make_shared<bool>(false);
    auto* p = new ProgressDialog("ReplayGain scan", parent);
    p->run([p, work, complete, open = c->opener(), truePeak = advanced(c->settings(), "true_peak").toBool()] {
        *complete = convert::scanGain(*work, open, 0, truePeak, [p, total = work->size()](size_t done, const convert::ScannedTrack& last) {
            if (!last.error.empty()) p->problem(qt(last.track.path + ": " + last.error));
            p->step(done, total, qt(last.track.path));
        }, p->cancelled());
    }, [p, c, parent = QPointer(parent), work, complete] {
        if (!parent || !*complete || std::none_of(work->begin(), work->end(), [](auto& t) { return t.error.empty(); })) return;
        (new GainDialog(c, std::move(*work), parent))->show();
        if (p->problems().isEmpty()) p->close();
    });
    p->show();
    return p;
}

GainDialog::GainDialog(Controller* controller, std::vector<convert::ScannedTrack> tracks, QWidget* parent) : QDialog(parent), c_(controller), tracks_(std::move(tracks)) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("replaygain");
    setWindowTitle("ReplayGain scan results");
    resize(820, 420);
    std::erase_if(tracks_, [](auto& t) { return !t.error.empty(); });
    auto* list = new Steady<QTreeWidget>;
    list->setObjectName("results");
    list->setRootIsDecorated(false);
    list->setAlternatingRowColors(true);
    list->setUniformRowHeights(true);
    list->setHeaderLabels({"Name", "Track gain", "Album gain", "Track peak", "Album peak"});
    static const core::TitleFormat name("[%artist% - ]%title%");
    QList<QTreeWidgetItem*> rows;
    for (auto& t : tracks_) {
        auto* i = new QTreeWidgetItem({qt(name(t.track)), qt(convert::gainText(t.gain.trackGain)), qt(convert::gainText(t.gain.albumGain)), qt(convert::peakText(t.gain.trackPeak)), qt(convert::peakText(t.gain.albumPeak))});
        i->setToolTip(0, qt(t.track.path));
        for (int column = 1; column < 5; ++column) i->setTextAlignment(column, Qt::AlignRight | Qt::AlignVCenter);
        rows.append(i);
    }
    list->addTopLevelItems(rows);
    list->setColumnWidth(0, 370);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto* update = buttons->addButton("Update file tags", QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { save(); accept(); });
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(list, 1);
    layout->addWidget(buttons);
    update->setDefault(true);
    update->setFocus();
}

using Work = std::vector<std::pair<core::Track, std::function<void(const std::string& path)>>>;
static ProgressDialog* changeFiles(Controller* c, Work work, const QString& title, const QString& step, QWidget* parent, bool pictures = false) { // step: its name in the history, or empty
    const auto fresh = std::make_shared<std::vector<core::Track>>();
    auto* p = new ProgressDialog(title, parent);
    p->run([p, c, fresh, pictures, work = std::move(work), record = step.isEmpty() ? nullptr : c->fileHistory().begin(step)]() mutable {
        const auto recorded = std::move(record); // until this is done
        size_t done = 0;
        for (auto& [track, change] : work) {
            if (*p->cancelled()) return;
            const auto now = [&] { for (auto& t : c->changeNow(track, change)) fresh->push_back(std::move(t)); };
            try { if (recorded) recorded->change(track, now, pictures); else now(); }
            catch (const std::exception& e) { p->problem(qt(e.what())); }
            p->step(++done, work.size(), qt(track.path));
        }
        if (recorded && !recorded->problem().empty()) p->problem(qt(recorded->problem()));
    }, [p, c, fresh, pictures] {
        c->tagsWritten(*fresh);
        if (pictures) emit c->artworkChanged();
        if (p->problems().isEmpty()) p->close();
    });
    p->show();
    return p;
}

static auto writing(library::TagChanges changes) { return [changes = std::move(changes)](const std::string& path) { library::writeTags(path, changes); }; }

ProgressDialog* GainDialog::save() {
    Work work;
    for (auto& t : tracks_) work.emplace_back(t.track, writing(convert::gainTags(t)));
    return changeFiles(c_, std::move(work), "Saving ReplayGain", "Save ReplayGain", parentWidget());
}

ProgressDialog* removeReplayGain(Controller* c, const Tracks& tracks, QWidget* parent) {
    Work work;
    std::set<std::string> files;
    for (auto& t : tracks) if (convert::hasGain(*t) && files.insert(t->path).second) work.emplace_back(*t, writing(convert::noGainTags()));
    return work.empty() ? nullptr : changeFiles(c, std::move(work), "Removing ReplayGain", "Remove ReplayGain", parent);
}

void addGainActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    using convert::Albums;
    for (auto [name, albums] : {std::pair{"Scan per-file track gain", Albums::None}, {"Scan as a single album", Albums::One}, {"Scan as albums (by tags)", Albums::ByTags}})
        menu->addAction(name, c, [=] { scanReplayGain(c, tracks, albums, parent); });
    menu->addSeparator();
    menu->addAction("Remove ReplayGain information from files", c, [=] { removeReplayGain(c, tracks, parent); })
        ->setEnabled(std::any_of(tracks.begin(), tracks.end(), [](auto& t) { return convert::hasGain(*t); }));
}

// Playback statistics

ProgressDialog* writeStatistics(Controller* c, const Tracks& tracks, QWidget* parent) {
    Work work;
    std::set<std::string> files;
    for (auto& t : tracks) {
        const auto s = core::statistics().get(*t);
        if (s.empty() || audio::isAddress(t->path) || !t->sheet().empty() || t->start() > 0 || t->end() > 0 || !files.insert(t->path).second) continue;
        library::TagChanges tags;
        if (s.plays) tags = {{"play_count", {std::to_string(s.plays)}}, {"first_played", {core::formatDate(s.first)}}, {"last_played", {core::formatDate(s.last)}}};
        if (s.rating) tags["rating"] = {std::to_string(s.rating)};
        work.emplace_back(*t, writing(std::move(tags)));
    }
    return work.empty() ? nullptr : changeFiles(c, std::move(work), "Writing playback statistics", "Write playback statistics", parent);
}

void readStatistics(Controller* c, const Tracks& tracks) {
    c->changeStatistics(tracks, [](core::Statistic& s, const core::Track& t) {
        const auto tag = [&](const char* name) { const auto v = t.values(name); return v.empty() ? QString() : qt(v[0]); };
        const auto when = [&](const std::string& name) {
            if (const auto d = QDateTime::fromString(tag(name.c_str()), "yyyy-MM-dd HH:mm:ss"); d.isValid()) return int64_t(d.toSecsSinceEpoch());
            // As foobar2000 writes it: tenths of microseconds since 1601. Some components write seconds since 1970
            int64_t n = tag((name + "_timestamp").c_str()).toLongLong();
            if (n > 10'000'000'000'000'000) n = n / 10'000'000 - 11'644'473'600;
            return n > 0 && n <= QDateTime::currentSecsSinceEpoch() ? n : 0;
        };
        s.plays = std::max<int64_t>(s.plays, tag("play_count").toInt());
        if (const auto first = when("first_played"); first > 0 && (!s.first || first < s.first)) s.first = first;
        s.last = std::max(s.last, when("last_played"));
        if (const int rating = tag("rating").toInt(); !s.rating && rating >= 1 && rating <= 5) s.rating = rating;
    });
}

void addStatisticsActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    auto* rating = menu->addMenu("Rating");
    std::set<int> now;
    for (auto& t : tracks) now.insert(core::statistics().get(*t).rating);
    for (int n = 0; n <= 5; ++n) {
        auto* a = rating->addAction(n ? QString(n, QChar(0x2605)) : "None", c, [=] { c->rate(tracks, n); });
        a->setCheckable(true);
        a->setChecked(now.size() == 1 && now.count(n));
        if (!n) rating->addSeparator();
    }
    menu->addSeparator();
    const bool any = std::any_of(tracks.begin(), tracks.end(), [](auto& t) { return !core::statistics().get(*t).empty(); });
    const auto file = [](auto& t) { return !audio::isAddress(t->path) && t->sheet().empty() && t->start() <= 0 && t->end() <= 0; };
    menu->addAction("Write to file tags", c, [=] { writeStatistics(c, tracks, parent); })->setEnabled(any && std::any_of(tracks.begin(), tracks.end(), file));
    menu->addAction("Read from file tags", c, [=] { readStatistics(c, tracks); })
        ->setEnabled(std::any_of(tracks.begin(), tracks.end(), [](auto& t) { for (auto* name : {"play_count", "rating", "first_played", "last_played", "first_played_timestamp", "last_played_timestamp"}) if (t->has(name)) return true; return false; }));
    menu->addSeparator();
    menu->addAction("Reset...", c, [=] {
        auto* ask = new QMessageBox(QMessageBox::Question, "Playback statistics", tracks.size() == 1 ? QString("Forget how often this track was played, and its rating?")
                                    : QString("Forget how often these %1 tracks were played, and their ratings?").arg(tracks.size()), QMessageBox::Cancel, parent);
        ask->setObjectName("forget_statistics");
        ask->setAttribute(Qt::WA_DeleteOnClose);
        ask->setInformativeText("This cannot be undone. Tags of files stay.");
        QObject::connect(ask->addButton("Forget", QMessageBox::DestructiveRole), &QPushButton::clicked, c, [=] { c->changeStatistics(tracks, [](core::Statistic& s, auto&) { s = {}; }); });
        ask->open();
    })->setEnabled(any);
}

// MP3 tag types

bool TagTypesDialog::suits(const core::Track& t) {
    return !audio::isAddress(t.path) && t.sheet().empty() && qt(t.path).endsWith(".mp3", Qt::CaseInsensitive);
}

TagTypesDialog::TagTypesDialog(Controller* controller, const Tracks& tracks, QWidget* parent)
    : QDialog(parent), c_(controller), id3v1_(new QCheckBox("ID3v1")), id3v2_(new QCheckBox("ID3v2")), ape_(new QCheckBox("APEv2")), version_(new QComboBox), note_(new QLabel) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("tag_types");
    std::set<std::string> files;
    for (auto& t : tracks) if (suits(*t) && files.insert(t->path).second) tracks_.push_back(t);
    setWindowTitle(tracks_.size() == 1 ? "MP3 tag types" : QString("MP3 tag types of %1 files").arg(tracks_.size()));
    version_->addItem("ID3v2.4", 4);
    version_->addItem("ID3v2.3, for older programs and devices", 3);
    const int usual = advanced(c_->settings(), "mp3_tags").toInt();
    id3v1_->setChecked(usual == 0 || usual == 3);
    id3v2_->setChecked(usual < 2);
    ape_->setChecked(usual >= 2);
    version_->setCurrentIndex(advanced(c_->settings(), "mp3_old_id3v2").toBool());
    id3v1_->setObjectName("id3v1");
    id3v2_->setObjectName("id3v2");
    ape_->setObjectName("ape");
    version_->setObjectName("version");
    note_->setWordWrap(true);
    note_->setTextFormat(Qt::PlainText);
    auto* about = new QLabel("All tags are put into the chosen kinds. Others are removed.");
    about->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    run_ = buttons->addButton("Update files", QDialogButtonBox::AcceptRole);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] { start(); accept(); });
    auto* newer = new QHBoxLayout;
    newer->addWidget(id3v2_);
    newer->addWidget(version_, 1);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(about);
    layout->addLayout(newer);
    layout->addWidget(id3v1_);
    layout->addWidget(ape_);
    layout->addWidget(note_);
    layout->addStretch(1);
    layout->addWidget(buttons);
    for (auto* box : {id3v1_, id3v2_, ape_}) {
        connect(box, &QCheckBox::clicked, this, [this] { touched_ = true; });
        connect(box, &QCheckBox::toggled, this, &TagTypesDialog::check);
    }
    connect(version_, &QComboBox::activated, this, [this] { touched_ = true; });
    check();
    if (tracks_.size() != 1) return;
    QThreadPool::globalInstance()->start([path = tracks_[0]->path.str(), self = QPointer(this)] { // what it has now
        library::Mp3Tags has;
        try { has = library::mp3Tags(path); } catch (const std::exception&) { return; } // said when it is changed
        QMetaObject::invokeMethod(qApp, [has, self] {
            if (!self || self->touched_ || !has.kinds) return;
            self->id3v1_->setChecked(has.kinds & library::kId3v1);
            self->id3v2_->setChecked(has.kinds & library::kId3v2);
            self->ape_->setChecked(has.kinds & library::kApe);
            if (has.kinds & library::kId3v2) self->version_->setCurrentIndex(has.version == 3);
        });
    });
}

void TagTypesDialog::check() {
    const bool two = id3v2_->isChecked(), ape = ape_->isChecked(), one = id3v1_->isChecked();
    version_->setEnabled(two);
    run_->setEnabled((one || two || ape) && !tracks_.empty());
    note_->setText(one && !two && !ape ? "ID3v1 holds only title, artist, album, year, comment, track and genre, and cuts long ones. The rest is lost, pictures too." : "");
}

ProgressDialog* TagTypesDialog::start() {
    const library::Mp3Tags want{(id3v1_->isChecked() ? library::kId3v1 : 0u) | (id3v2_->isChecked() ? library::kId3v2 : 0u) | (ape_->isChecked() ? library::kApe : 0u), version_->currentData().toInt()};
    Work work;
    for (auto& t : tracks_) work.emplace_back(*t, [want](const std::string& path) { library::setMp3Tags(path, want); });
    return changeFiles(c_, std::move(work), "MP3 tag types", "", parentWidget());
}

ProgressDialog* changePictures(Controller* c, const Tracks& tracks, const library::PictureChange& change, QWidget* parent) {
    Work work;
    std::set<std::string> files;
    for (auto& t : tracks)
        if (!audio::isAddress(t->path) && files.insert(t->path).second)
            work.emplace_back(*t, [change](const std::string& path) {
                const auto now = library::readPictures(path);
                if (const auto then = library::changed(now, {change}); then != now) library::writePictures(path, then);
            });
    const QString what = change.bytes ? "Attach picture" : "Remove pictures";
    return changeFiles(c, std::move(work), what, what, parent, true);
}

static void askToRemovePictures(Controller* c, const Tracks& tracks, int type, QWidget* parent) { // type: -1 for all
    std::set<std::string> files;
    for (auto& t : tracks) if (!audio::isAddress(t->path)) files.insert(t->path);
    const QString what = type < 0 ? "all pictures" : "the picture \"" + pictureName(type) + "\"";
    auto* ask = new QMessageBox(QMessageBox::Question, "Remove pictures", "Remove " + what + (files.size() == 1 ? QString(" from this file?") : QString(" from %1 files?").arg(files.size())), QMessageBox::Cancel, parent);
    ask->setObjectName("remove_pictures");
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setInformativeText("Library > Undo file changes puts them back. Pictures beside the files stay.");
    QObject::connect(ask->addButton("Remove", QMessageBox::AcceptRole), &QPushButton::clicked, c, [=] { changePictures(c, tracks, {type, nullptr}, parent); });
    ask->open();
}
void addTaggingActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    const bool local = std::any_of(tracks.begin(), tracks.end(), [](auto& t) { return !audio::isAddress(t->path); });
    menu->addAction("MP3 tag types...", c, [=] { (new TagTypesDialog(c, tracks, parent))->show(); })
        ->setEnabled(std::any_of(tracks.begin(), tracks.end(), [](auto& t) { return TagTypesDialog::suits(*t); }));
    menu->addSeparator();
    auto *attach = menu->addMenu("Attach pictures"), *remove = menu->addMenu("Remove pictures");
    for (const int type : kPictureTypes) {
        attach->addAction(pictureName(type) + "...", c, [=] { if (const auto bytes = askForPicture(tracks, parent)) changePictures(c, tracks, {type, bytes}, parent); });
        remove->addAction(pictureName(type) + "...", c, [=] { askToRemovePictures(c, tracks, type, parent); });
    }
    for (auto* m : {attach, remove}) m->setEnabled(local);
    menu->addAction("Remove all pictures...", c, [=] { askToRemovePictures(c, tracks, -1, parent); })->setEnabled(local);
}

// Utilities

ProgressDialog* verifyFiles(Controller* c, const Tracks& tracks, QWidget* parent) {
    auto* p = new ProgressDialog("Verify integrity", parent);
    const auto all = std::make_shared<std::vector<convert::Decoded>>();
    p->run([p, all, tracks = copies(tracks), open = c->opener()] {
        *all = convert::decodeAll(tracks, open, true, 0, [p](size_t done, size_t of, const convert::Decoded& last) {
            if (!last.error.empty()) p->problem(qt(last.track.path + ": " + last.error));
            p->step(done, of, qt(last.track.path));
        }, p->cancelled());
    }, [p, all] {
        const auto bad = std::count_if(all->begin(), all->end(), [](auto& d) { return !d.error.empty(); });
        p->sum(bad ? QString("%1 of %2 cannot be read without errors").arg(bad).arg(all->size()) : all->size() == 1 ? QString("no errors found") : QString("no errors found in %1 files").arg(all->size()));
    });
    p->show();
    return p;
}
ProgressDialog* measureDecoding(Controller* c, const Tracks& tracks, QWidget* parent) {
    auto* p = new ProgressDialog("Decoding speed test", parent);
    const auto all = std::make_shared<std::vector<convert::Decoded>>();
    p->run([p, all, tracks = copies(tracks), open = c->opener()] {
        *all = convert::decodeAll(tracks, open, false, 1, [p](size_t done, size_t of, const convert::Decoded& last) { // one by one, as when playing
            if (!last.error.empty()) p->problem(qt(last.track.path + ": " + last.error));
            p->step(done, of, qt(last.track.path));
        }, p->cancelled());
    }, [p, all] {
        double length = 0, worked = 0;
        for (auto& d : *all) { length += d.length; worked += d.worked; }
        if (length > 0 && worked > 0) p->sum(QString("%1 of sound in %2 s, %3").arg(qt(core::formatTime(length))).arg(worked, 0, 'f', worked < 10 ? 2 : 0).arg(qt(convert::speedText(length / worked))));
    });
    p->show();
    return p;
}
void addUtilityActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    const bool local = std::none_of(tracks.begin(), tracks.end(), [](auto& t) { return audio::isAddress(t->path); });
    menu->addAction("Verify integrity", c, [=] { verifyFiles(c, tracks, parent); })->setEnabled(local);
    menu->addAction("Save as playlist...", c, [=] { saveTracks(tracks, parent); });
    menu->addAction("Decoding speed test", c, [=] { measureDecoding(c, tracks, parent); })->setEnabled(local);
}

// File operations

static constexpr const char* kKinds[] = {"Copy", "Move", "Rename"};
static QString presetsOf(FileOperationsDialog::Kind kind) { return QString("file_operations/%1_presets").arg(QString(kKinds[int(kind)]).toLower()); }

FileOperationsDialog::FileOperationsDialog(Controller* controller, Tracks tracks, Kind kind, QWidget* parent)
    : QDialog(parent), c_(controller), tracks_(std::move(tracks)), kind_(kind), folder_(new QLineEdit), pattern_(new QLineEdit), flat_(new QCheckBox("Only the files, without making folders or changing names")), others_(new QCheckBox("Also take the other files of each folder, such as covers")),
      portable_(new QCheckBox("Only characters that Windows allows")), list_(new Steady<QTreeWidget>), note_(new QLabel), wait_(new QTimer(this)) {
    const QString name = kKinds[int(kind)], key = "file_operations/" + name.toLower();
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("file_operations");
    setWindowTitle(name + " files");
    resize(860, 480);
    folder_->setObjectName("folder");
    pattern_->setObjectName("pattern");
    flat_->setObjectName("flat");
    list_->setObjectName("preview");
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setUniformRowHeights(true);
    list_->setHeaderLabels({"Operation", "Source", "Destination"});
    auto* form = new QFormLayout;
    if (kind == Kind::Rename) {
        form->addRow("File name pattern", pattern_);
        for (QWidget* w : std::initializer_list<QWidget*>{folder_, flat_, others_}) { w->setParent(this); w->hide(); }
    } else {
        form->addRow("Destination folder", folderRow(folder_, this));
        form->addRow("", flat_);
        form->addRow("File name pattern", pattern_);
        form->addRow("", others_);
        connect(flat_, &QCheckBox::toggled, pattern_, &QWidget::setDisabled);
    }
    form->addRow("", portable_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    run_ = buttons->addButton("Run", QDialogButtonBox::AcceptRole);
    auto* layout = new QVBoxLayout(this);
    auto* columns = new QHBoxLayout;
    auto* presets = new PresetList(c_, presetsOf(kind), [this] { return current(); }, [this](const QJsonObject& o) { show(o); }, [this] {
        const QString last = QDir(folder_->text().trimmed()).dirName();
        return kind_ == Kind::Rename || last.isEmpty() ? QString(kKinds[int(kind_)]) : last;
    });
    presets->setFixedHeight(fontMetrics().height() * 10); // the preview has the rest
    columns->addWidget(presets, 1);
    columns->addLayout(form, 2);
    layout->addLayout(columns);
    layout->addWidget(new QLabel("Preview"));
    layout->addWidget(list_, 1);
    layout->addWidget(note_);
    layout->addWidget(buttons);
    wait_->setSingleShot(true);
    wait_->setInterval(250);
    connect(wait_, &QTimer::timeout, this, &FileOperationsDialog::preview);
    for (auto* e : {folder_, pattern_}) connect(e, &QLineEdit::textChanged, this, [this] { run_->setEnabled(false); wait_->start(); }); // what runs is what was shown
    for (auto* b : {flat_, others_, portable_}) connect(b, &QCheckBox::toggled, this, &FileOperationsDialog::preview);
    if (std::all_of(tracks_.begin(), tracks_.end(), [](auto& t) { return audio::isAddress(t->path); })) others_->setEnabled(false); // there is no folder
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, key] {
        const QJsonObject o = current();
        for (auto i = o.begin(); i != o.end(); ++i) c_->settings().setValue(key + "/" + i.key(), i.value().toVariant());
        if (start()) accept();
    });
    QJsonObject last{{"pattern", kind == Kind::Rename ? kName : kPattern}, {"others", kind == Kind::Move}};
    for (auto& f : c_->library().folders()) if (!library::isAddress(f)) { last["folder"] = qt(f); break; }
    for (auto* option : {"folder", "pattern", "flat", "others", "portable"})
        if (const QVariant v = c_->settings().value(key + "/" + option); v.isValid() && (option != std::string_view("folder") || !v.toString().isEmpty()))
            last[option] = last[option].isString() || option == std::string_view("folder") ? QJsonValue(v.toString()) : QJsonValue(v.toBool());
    show(last);
    for (int i = 0; i < 3; ++i) list_->setColumnWidth(i, i ? 370 : 90);
}

QJsonObject FileOperationsDialog::current() const {
    QJsonObject o{{"pattern", pattern_->text()}, {"portable", portable_->isChecked()}};
    if (kind_ != Kind::Rename) { o["folder"] = folder_->text().trimmed(); o["flat"] = flat_->isChecked(); o["others"] = others_->isChecked(); }
    return o;
}
void FileOperationsDialog::show(const QJsonObject& o) {
    {
        const QSignalBlocker a(folder_), b(pattern_), c(flat_), d(others_), e(portable_); // one preview is enough
        folder_->setText(o["folder"].toString());
        pattern_->setText(o["pattern"].toString());
        flat_->setChecked(o["flat"].toBool());
        others_->setChecked(o["others"].toBool());
        portable_->setChecked(o["portable"].toBool());
    }
    pattern_->setDisabled(kind_ != Kind::Rename && flat_->isChecked());
    preview();
}

void FileOperationsDialog::preview() {
    wait_->stop();
    plan_.clear();
    list_->clear();
    const auto sheets = c_->library().sheets();
    const core::TitleFormat pattern(kind_ != Kind::Rename && flat_->isChecked() ? "%filename%" : std8(pattern_->text()));
    const core::TitleFormat afar(flat_->isChecked() ? kAfar : std8(pattern_->text()));
    const std::string folder = std8(folder_->text().trimmed());
    QString missing; // what has to be set first. The files are listed all the same
    try {
        if (kind_ == Kind::Rename) { // each stays in its folder
            std::map<std::string, std::vector<core::Track>> by;
            for (auto& t : tracks_) by[t->path.substr(0, t->path.rfind('/'))].push_back(*t);
            for (auto& [where, tracks] : by) {
                auto part = library::planMoves(tracks, *sheets, where, pattern, false, portable_->isChecked());
                for (auto& m : part) if (m.problem.empty() && m.to.substr(0, m.to.rfind('/')) != where) m.problem = "a new name cannot contain folders";
                plan_.insert(plan_.end(), part.begin(), part.end());
            }
        } else if (folder.empty() || folder[0] != '/') throw std::runtime_error("Choose a destination folder.");
        else plan_ = library::planMoves(copies(tracks_), *sheets, folder, pattern, others_->isChecked(), portable_->isChecked(), &afar);
    } catch (const std::exception& e) {
        plan_.clear();
        missing = qt(e.what());
    }
    size_t good = 0, conflicts = 0;
    QTreeWidgetItem* conflict = nullptr; // the first
    QList<QTreeWidgetItem*> rows;
    std::map<std::string, QString> titles, covers; // instead of addresses, which say nothing
    const core::TitleFormat title(kName), album("cover[ of %album%]");
    for (auto& t : tracks_) if (audio::isAddress(t->path)) {
        titles.emplace(t->path, "From the server: " + qt(title(*t)));
        covers.emplace(t->path, "From the server: " + qt(album(*t)));
    }
    const auto add = [&](const QString& what, const std::string& from, const QString& to, bool cover = false) {
        const auto& names = cover ? covers : titles;
        const auto named = names.find(from);
        auto* i = new QTreeWidgetItem({what, named == names.end() ? qt(from) : named->second, to});
        for (int column : {1, 2}) i->setToolTip(column, i->text(column));
        rows.append(i);
    };
    std::set<std::string> listed;
    for (auto& m : plan_) {
        good += m.problem.empty();
        conflicts += m.conflict;
        listed.insert(m.from);
        add(m.conflict ? "Conflict" : m.problem.empty() ? kKinds[int(kind_)] : "Skip", m.from, qt(m.problem.empty() ? m.to : m.problem), m.cover);
        if (m.conflict && !conflict) conflict = rows.back();
    }
    const size_t skipped = plan_.size() - good, before = listed.size();
    for (auto& t : tracks_) // those that the plan leaves out. They are shown, as they would seem to be forgotten
        if (listed.insert(t->path).second) missing.isEmpty() ? add("Unchanged", t->path, "Already matches, not moving or overwriting this file") : add("Not yet", t->path, missing);
    const size_t same = listed.size() - before;
    list_->addTopLevelItems(rows);
    if (conflict) list_->scrollToItem(conflict);
    note_->setText(!missing.isEmpty() ? missing : conflicts ? QString(conflicts == 1 ? "There is a file conflict: %1 file has a name that is taken. " : "There are file conflicts: %1 files have a name that is taken. ").arg(conflicts) + "Nothing can run until each has a name of its own." : !good && !skipped ? QString("All files already match. Nothing is moved or overwritten.") : QString("%1 files, %2 unchanged, %3 skipped").arg(good).arg(same).arg(skipped));
    run_->setEnabled(good > 0 && !conflicts);
}

ProgressDialog* FileOperationsDialog::start() {
    if (!run_->isEnabled()) return nullptr;
    auto* p = new ProgressDialog(windowTitle(), parentWidget());
    const bool copy = kind_ == Kind::Copy;
    const auto done = std::make_shared<std::map<std::string, std::string>>();
    p->run([p, c = c_, copy, done, plan = plan_, keep = c_->library().folders(), record = copy ? nullptr : c_->fileHistory().begin(windowTitle())]() mutable {
        const auto recorded = std::move(record);
        if (recorded) { // first all of it, in case the player is stopped meanwhile
            std::map<std::string, std::string> all;
            for (auto& m : plan) if (m.problem.empty()) all[m.from] = m.to;
            recorded->moved(all);
        }
        size_t finished = 0;
        const size_t total = plan.size();
        const auto files = [&] { return QString("%1 of %2 files").arg(finished).arg(total); };
        const auto fetch = [&](const library::FileMove& m, const std::string& to) {
            const std::function<bool()> stop = [p] { return bool(*p->cancelled()); };
            if (m.cover) { c->fetchCover(m.from, to, stop); return std::string(); }
            std::chrono::steady_clock::time_point told{};
            return c->fetch(m.from, to, stop, [&](int64_t now, int64_t size) {
                if (const auto time = std::chrono::steady_clock::now(); time - told < std::chrono::milliseconds(100)) return;
                else told = time;
                const auto mb = [](int64_t bytes) { return QString::number(double(bytes) / 1e6, 'f', 1); };
                p->step(finished * 1000 + (size > 0 ? size_t(double(now) / double(size) * 1000) : 0), total * 1000, files() + ", " + (size > 0 ? QString("%1 of %2 MB").arg(mb(now), mb(size)) : mb(now) + " MB"));
            });
        };
        auto r = library::runMoves(plan, copy, keep, [&](size_t n, size_t) { finished = n; p->step(n * 1000, total * 1000, files()); }, p->cancelled(), fetch);
        if (recorded) {
            recorded->moved(r.done);
            if (!recorded->problem().empty()) p->problem(qt(recorded->problem()));
        }
        for (auto& e : r.errors) p->problem(qt(e));
        for (auto& [from, to] : r.done) p->wrote(to);
        *done = std::move(r.done);
    }, [c = c_, copy, done] { c->filesMoved(copy ? std::map<std::string, std::string>{} : *done); });
    p->show();
    return p;
}

ProgressDialog* deleteFiles(Controller* c, const std::set<std::string>& files, QWidget* parent) {
    auto* p = new ProgressDialog("Deleting files", parent);
    const auto gone = std::make_shared<std::set<std::string>>();
    p->run([p, files, gone] {
        size_t done = 0;
        for (auto& f : files) {
            if (*p->cancelled()) return;
            if (const QString problem = moveToTrash(QFile::decodeName(f.c_str())); !problem.isEmpty()) p->problem("Not deleted: " + problem);
            else gone->insert(f);
            p->step(++done, files.size(), qt(f));
        }
    }, [p, c, gone] {
        if (gone->empty()) return;
        std::map<uint64_t, std::vector<size_t>> which;
        for (auto& list : c->lists().all())
            if (!list.automatic()) for (size_t i = 0; i < list.items.size(); ++i) if (gone->count(list.items[i].track->path)) which[list.id].push_back(i);
        for (auto& [list, rows] : which) c->lists().erase(list, rows);
        c->filesMoved({}); // the library looks
        if (p->problems().isEmpty()) p->close();
    });
    p->show();
    return p;
}
static void askToDelete(Controller* c, const Tracks& tracks, QWidget* parent) {
    std::set<std::string> files;
    bool parts = false;
    for (auto& t : tracks) {
        if (audio::isAddress(t->path)) return;
        files.insert(t->path);
        parts = parts || t->start() > 0 || t->end() > 0 || t->subsong() || !t->sheet().empty();
    }
    if (files.empty()) return;
    auto* ask = new QMessageBox(QMessageBox::Question, "Delete files", files.size() == 1 ? "Move this file to the trash?\n" + qt(*files.begin()) : QString("Move %1 files to the trash?").arg(files.size()), QMessageBox::Cancel, parent);
    ask->setObjectName("delete_files");
    ask->setAttribute(Qt::WA_DeleteOnClose);
    ask->setInformativeText(QString("They leave all playlists, too.") + (parts ? " A file that holds several tracks goes with all of them." : ""));
    ask->setDefaultButton(QMessageBox::Cancel);
    QObject::connect(ask->addButton("Move to trash", QMessageBox::AcceptRole), &QPushButton::clicked, c, [=] { deleteFiles(c, files, parent); });
    ask->open();
}

void addFileActions(QMenu* menu, Controller* c, const Tracks& tracks, QWidget* parent) {
    using Kind = FileOperationsDialog::Kind;
    const auto kinds = {Kind::Copy, Kind::Move, Kind::Rename};
    const bool afar = std::any_of(tracks.begin(), tracks.end(), [](auto& t) { return audio::isAddress(t->path); }); // what is on a server stays there
    for (const Kind kind : kinds) menu->addAction(QString(kKinds[int(kind)]) + " to...", c, [=] { (new FileOperationsDialog(c, tracks, kind, parent))->QDialog::show(); })->setEnabled(kind == Kind::Copy || !afar);
    menu->addAction(std::any_of(tracks.begin(), tracks.end(), [&](auto& t) { return t->path != tracks[0]->path; }) ? "Delete files..." : "Delete file...", c, [=] { askToDelete(c, tracks, parent); })->setEnabled(!afar);
    menu->addSeparator();
    for (const Kind kind : kinds) { // these show what they would do first, too
        const QJsonObject presets = readObject(c, presetsOf(kind));
        for (auto& name : presets.keys())
            menu->addAction(QString("%1: %2...").arg(kKinds[int(kind)], QString(name).replace("&", "&&")), c, [=, o = presets[name].toObject()] {
                auto* d = new FileOperationsDialog(c, tracks, kind, parent);
                d->show(o);
                d->QDialog::show();
            })->setEnabled(kind == Kind::Copy || !afar);
    }
}

} // namespace lv::ui
