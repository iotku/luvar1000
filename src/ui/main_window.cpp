#include "main_window.h"
#include "album_list.h"
#include "dialogs.h"
#include "playlist_view.h"

#include <QActionGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSlider>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

#include <cmath>
#include <set>

namespace lv::ui {

namespace {
constexpr const char* kOrders[] = {"Default", "Repeat (playlist)", "Repeat (track)", "Random", "Shuffle (tracks)", "Shuffle (albums)", "Shuffle (folders)"};
constexpr char kTitle[] = "[%artist% - ]['['%album%[ CD%discnumber%][ #%tracknumber%]']' ]%title%[ // %track artist%]";
constexpr char kStatus[] = "$if(%ispaused%,Paused | ,)%codec% | %bitrate% kbps | %samplerate% Hz | %channels% | %playback_time%[ / %length%]";

// Jumps to where it is clicked, instead of moving a page at a time.
class Slider : public QSlider {
public:
    using QSlider::QSlider;

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && isEnabled()) {
            QStyleOptionSlider o;
            initStyleOption(&o);
            const QRect groove = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderGroove, this);
            const QRect handle = style()->subControlRect(QStyle::CC_Slider, &o, QStyle::SC_SliderHandle, this);
            if (!handle.contains(e->pos()))
                setSliderPosition(QStyle::sliderValueFromPosition(minimum(), maximum(), int(e->position().x()) - groove.x() - handle.width() / 2, groove.width() - handle.width()));
        }
        QSlider::mousePressEvent(e); // on the handle now, so it can be dragged on
    }
};

// Loudness halves roughly every 10 dB, so the top of the range gets most of the slider.
double toDecibels(int v) { return v <= 0 ? -100 : std::round(std::max(-99.0, 50 * std::log10(v / 1000.0)) * 100) / 100; }
int fromDecibels(double db) { return db <= -100 ? 0 : int(std::lround(1000 * std::pow(10, db / 50))); }
} // namespace

MainWindow::MainWindow(Controller* controller)
    : c_(controller), albums_(new AlbumList(controller)), view_(new TrackView(controller, true)), tabs_(new QTabBar), splitter_(new QSplitter),
      seek_(new Slider(Qt::Horizontal)), volume_(new Slider(Qt::Horizontal)), order_(new QComboBox), status_(new QLabel), output_(new QLabel) {
    setWindowTitle(APP_NAME);
    resize(1100, 680);
    makeMenus();
    makeToolbar();
    tabs_->setObjectName("tabs");
    tabs_->setMovable(true);
    tabs_->setExpanding(false);
    tabs_->setDocumentMode(true);
    tabs_->setUsesScrollButtons(true);
    tabs_->setContextMenuPolicy(Qt::CustomContextMenu);
    auto* right = new QWidget;
    auto* column = new QVBoxLayout(right);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(tabs_);
    column->addWidget(view_, 1);
    splitter_->addWidget(albums_);
    splitter_->addWidget(right);
    splitter_->setStretchFactor(1, 1);
    splitter_->setSizes({280, 820});
    splitter_->setChildrenCollapsible(false);
    setCentralWidget(splitter_);
    statusBar()->addWidget(status_, 1);
    statusBar()->addPermanentWidget(output_);
    status_->setTextFormat(Qt::PlainText);
    output_->setTextFormat(Qt::PlainText);

    connect(tabs_, &QTabBar::currentChanged, this, [this](int i) { if (i >= 0) c_->setActive(tabList(i)); });
    connect(tabs_, &QTabBar::tabMoved, this, [this](int, int to) { c_->lists().move(tabList(to), size_t(to)); c_->edited(); });
    connect(tabs_, &QTabBar::tabBarDoubleClicked, this, [this](int i) { if (i >= 0) rename(tabList(i)); });
    connect(tabs_, &QWidget::customContextMenuRequested, this, &MainWindow::tabMenu);
    connect(c_, &Controller::listsChanged, this, &MainWindow::showLists);
    connect(c_, &Controller::activeChanged, this, &MainWindow::showLists);
    connect(c_, &Controller::trackChanged, this, &MainWindow::showTitle);
    connect(c_, &Controller::stateChanged, this, &MainWindow::showPosition);
    connect(c_, &Controller::positionChanged, this, &MainWindow::showPosition);
    connect(c_, &Controller::optionsChanged, this, &MainWindow::showOptions);
    connect(c_, &Controller::message, this, [this](const QString& text) { statusBar()->showMessage(text, 6000); });
    connect(c_, &Controller::scanProgress, this, [this](qulonglong done, qulonglong total) {
        if (total) statusBar()->showMessage(QString("Media library: %1 of %2 files").arg(done).arg(total), 5000);
        else statusBar()->clearMessage();
    });
    restoreGeometry(c_->settings().value("window/geometry").toByteArray());
    restoreState(c_->settings().value("window/toolbars").toByteArray());
    splitter_->restoreState(c_->settings().value("window/splitter").toByteArray());
    albums_->setVisible(c_->settings().value("window/album_list", true).toBool());
    loadFormats();
    showOptions();
    showLists();
    showTitle();
    showPosition();
    view_->setFocus();
}

void MainWindow::closeEvent(QCloseEvent* e) {
    auto& s = c_->settings();
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/toolbars", saveState());
    s.setValue("window/splitter", splitter_->saveState());
    s.setValue("window/album_list", !albums_->isHidden());
    c_->stop();
    c_->save();
    QMainWindow::closeEvent(e);
}

void MainWindow::loadFormats() {
    const auto format = [this](const char* key, const char* standard) {
        const QString s = c_->settings().value(key).toString();
        return core::TitleFormat(s.isEmpty() ? standard : std8(s));
    };
    titleFormat_ = format("window_title", kTitle);
    statusFormat_ = format("status_bar", kStatus);
}

// The names and places are listed in docs/parity/menus.yaml, and a test compares the two.
void MainWindow::makeMenus() {
    const auto add = [this](QMenu* menu, const QString& name, const char* key, auto action) {
        QAction* a = menu->addAction(name);
        if (*key) a->setShortcut(QKeySequence(key));
        connect(a, &QAction::triggered, this, action);
        return a;
    };
    const auto active = [this] { return c_->active(); };
    const QString audio = "Audio and playlists (*.flac *.mp3 *.ogg *.opus *.m4a *.mp4 *.wav *.wv *.ape *.tta *.mpc *.wma *.aif *.aiff *.dsf *.dff *.cue *.m3u *.m3u8 *.pls);;All files (*)";

    QMenu* file = menuBar()->addMenu("&File");
    add(file, "&Open...", "Ctrl+O", [this, audio] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, "Open", {}, audio);
        if (paths.isEmpty()) return;
        // Replaces the active playlist, as the playlist can be undone.
        const auto* p = c_->lists().find(c_->active());
        std::vector<size_t> all(p->items.size());
        for (size_t i = 0; i < all.size(); ++i) all[i] = i;
        if (!all.empty()) c_->lists().erase(p->id, all);
        c_->edited();
        c_->addFiles(paths, c_->active(), 0);
    });
    file->addSeparator();
    add(file, "Add files...", "", [this, audio] { c_->addFiles(QFileDialog::getOpenFileNames(this, "Add files", {}, audio), c_->active(), SIZE_MAX); });
    add(file, "Add folder...", "", [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, "Add folder");
        if (!folder.isEmpty()) c_->addFiles({folder}, c_->active(), SIZE_MAX);
    });
    file->addSeparator();
    add(file, "&New playlist", "Ctrl+N", [this] { const uint64_t list = c_->lists().create("New playlist"); c_->edited(); c_->setActive(list); });
    add(file, "&Load playlist...", "", [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, "Load playlist", {}, "Playlists (*.m3u *.m3u8 *.pls)");
        for (auto& p : paths) {
            const uint64_t list = c_->lists().create(std8(QFileInfo(p).completeBaseName()));
            c_->edited();
            c_->setActive(list);
            c_->addFiles({p}, list, 0);
        }
    });
    add(file, "&Save playlist...", "Ctrl+S", &MainWindow::savePlaylist);
    file->addSeparator();
    add(file, "&Preferences", "Ctrl+P", [this] { showPreferences(); });
    file->addSeparator();
    add(file, "E&xit", "", &QWidget::close);

    QMenu* edit = menuBar()->addMenu("&Edit");
    undo_ = add(edit, "&Undo", "Ctrl+Z", [this, active] { if (c_->lists().undo(active())) c_->edited(); });
    redo_ = add(edit, "&Redo", "Ctrl+Y", [this, active] { if (c_->lists().redo(active())) c_->edited(); });
    edit->addSeparator();
    add(edit, "&Clear", "", [this] { removeWhere([](auto&) { return true; }); });
    add(edit, "Select &all", "Ctrl+A", [this] { view_->selectAll(); });
    QMenu* selection = edit->addMenu("&Selection");
    connect(selection, &QMenu::aboutToShow, this, [this, selection] { selection->clear(); view_->addTrackActions(selection); });
    QMenu* sort = edit->addMenu("S&ort");
    add(sort, "Sort by...", "", [this] {
        const QString format = QInputDialog::getText(this, "Sort by", "Pattern", QLineEdit::Normal, "%album artist%|%date%|%album%|%discnumber%|%tracknumber%");
        if (!format.isEmpty()) sortBy(std8(format));
    });
    add(sort, "Randomize", "", [this, active] { if (c_->lists().shuffle(active())) c_->edited(); });
    add(sort, "Reverse", "", [this, active] { if (c_->lists().reverse(active())) c_->edited(); });
    add(sort, "Sort by album", "", [this] { sortBy("%album%|%discnumber%|%tracknumber%|%title%"); });
    add(sort, "Sort by artist", "", [this] { sortBy("%artist%|%album%|%discnumber%|%tracknumber%|%title%"); });
    add(sort, "Sort by file path", "", [this] { sortBy("%path%|%subsong%"); });
    add(sort, "Sort by title", "", [this] { sortBy("%title%"); });
    add(sort, "Sort by track number", "", [this] { sortBy("%discnumber%|%tracknumber%"); });
    add(edit, "S&earch", "Ctrl+F", [this] { (new SearchDialog(c_, true, this))->show(); });
    edit->addSeparator();
    add(edit, "Remove &duplicates", "", [this] {
        auto seen = std::make_shared<std::set<std::tuple<std::string, uint32_t, double>>>();
        removeWhere([seen](const core::Track& t) { return !seen->insert({t.path, t.subsong, t.start}).second; });
    });
    add(edit, "Remove dea&d items", "", [this] { removeWhere([](const core::Track& t) { return !QFileInfo::exists(qt(t.path)); }); });

    QMenu* view = menuBar()->addMenu("&View");
    add(view, "&Console", "", &MainWindow::showConsole);
    QAction* albums = add(view, "Show album list", "", [this] { albums_->setVisible(albums_->isHidden()); });
    albums->setCheckable(true);
    connect(view, &QMenu::aboutToShow, this, [this, albums] { albums->setChecked(!albums_->isHidden()); });

    QMenu* playback = menuBar()->addMenu("&Playback");
    add(playback, "&Stop", "", [this] { c_->stop(); });
    add(playback, "P&ause", "", [this] { if (c_->state() != Controller::State::Stopped) c_->playOrPause(); });
    add(playback, "&Play", "", [this] { c_->play(); });
    add(playback, "P&revious", "", [this] { c_->previous(); });
    add(playback, "&Next", "", [this] { c_->next(); });
    add(playback, "Ran&dom", "", [this] { c_->playRandom(); });
    playback->addSeparator();
    QMenu* order = playback->addMenu("&Order");
    auto* group = new QActionGroup(this);
    for (int i = 0; i < int(std::size(kOrders)); ++i) {
        QAction* a = add(order, kOrders[i], "", [this, i] { c_->setOrder(i); });
        a->setCheckable(true);
        group->addAction(a);
        orders_.push_back(a);
    }
    stopAfter_ = add(playback, "Stop after &current", "", [this] { c_->setStopAfter(!c_->stopAfter()); });
    stopAfter_->setCheckable(true);
    follow_ = add(playback, "Cursor &follows playback", "", [this] { c_->settings().setValue("cursor_follows_playback", follow_->isChecked()); });
    follow_->setCheckable(true);
    connect(playback, &QMenu::aboutToShow, this, &MainWindow::showOptions);

    QMenu* library = menuBar()->addMenu("&Library");
    add(library, "&Search", "", [this] { (new SearchDialog(c_, false, this))->show(); });
    add(library, "&Rescan folders", "", [this] { c_->rescan(); });
    add(library, "&Configure", "", [this] { showPreferences("Media Library"); });

    QMenu* help = menuBar()->addMenu("&Help");
    add(help, "&About", "", [this] {
        QMessageBox::about(this, "About " APP_NAME, "<b>" APP_NAME "</b> " APP_VERSION "<p>A music player for Linux. MIT license.<p>"
            "This is an independent project, not affiliated with or endorsed by the maker of any other player.");
    });

    // Without a menu entry
    const auto key = [this](const char* keys, auto action) { auto* a = new QAction(this); a->setShortcut(QKeySequence(keys)); connect(a, &QAction::triggered, this, action); addAction(a); };
    key("Media Play", [this] { c_->playOrPause(); });
    key("Media Stop", [this] { c_->stop(); });
    key("Media Next", [this] { c_->next(); });
    key("Media Previous", [this] { c_->previous(); });
}

void MainWindow::makeToolbar() {
    auto* buttons = new QToolBar("Playback buttons"), *orders = new QToolBar("Playback order"), *seek = new QToolBar("Seekbar"), *volume = new QToolBar("Volume");
    const auto button = [&](const char* name, const char* theme, QStyle::StandardPixmap icon, auto action) {
        QAction* a = buttons->addAction(QIcon::fromTheme(theme, style()->standardIcon(icon)), name);
        a->setObjectName(QString("button_") + name);
        connect(a, &QAction::triggered, this, action);
    };
    button("Stop", "media-playback-stop", QStyle::SP_MediaStop, [this] { c_->stop(); });
    button("Play", "media-playback-start", QStyle::SP_MediaPlay, [this] { c_->play(); });
    button("Pause", "media-playback-pause", QStyle::SP_MediaPause, [this] { if (c_->state() != Controller::State::Stopped) c_->playOrPause(); });
    button("Previous", "media-skip-backward", QStyle::SP_MediaSkipBackward, [this] { c_->previous(); });
    button("Next", "media-skip-forward", QStyle::SP_MediaSkipForward, [this] { c_->next(); });
    button("Random", "media-playlist-shuffle", QStyle::SP_BrowserReload, [this] { c_->playRandom(); });

    for (auto* name : kOrders) order_->addItem(name);
    order_->setObjectName("order");
    order_->setFocusPolicy(Qt::ClickFocus);
    orders->addWidget(order_);
    connect(order_, &QComboBox::activated, this, [this](int i) { c_->setOrder(i); view_->setFocus(); });

    seek_->setObjectName("seek");
    seek_->setFocusPolicy(Qt::NoFocus);
    seek_->setMinimumWidth(200);
    seek->addWidget(seek_);
    connect(seek_, &QSlider::sliderMoved, this, [this](int v) { QToolTip::showText(QCursor::pos(), qt(core::formatTime(v / 1000.0)), seek_); });
    connect(seek_, &QSlider::sliderReleased, this, [this] { c_->seek(seek_->value() / 1000.0); });

    volume_->setObjectName("volume");
    volume_->setFocusPolicy(Qt::NoFocus);
    volume_->setRange(0, 1000);
    volume_->setFixedWidth(110);
    volume->addWidget(volume_);
    connect(volume_, &QSlider::valueChanged, this, [this](int v) {
        c_->setVolume(toDecibels(v));
        if (volume_->isSliderDown()) QToolTip::showText(QCursor::pos(), volume_->toolTip(), volume_);
    });
    for (auto* bar : {buttons, orders, seek, volume}) {
        bar->setObjectName(bar->windowTitle());
        bar->setIconSize({18, 18});
        addToolBar(bar);
    }
}

void MainWindow::showOptions() {
    const int order = int(c_->lists().order);
    order_->setCurrentIndex(order);
    orders_[size_t(order)]->setChecked(true);
    stopAfter_->setChecked(c_->stopAfter());
    follow_->setChecked(c_->settings().value("cursor_follows_playback", true).toBool());
    const QSignalBlocker quiet(volume_);
    if (!volume_->isSliderDown()) volume_->setValue(fromDecibels(c_->volume()));
    volume_->setToolTip(c_->volume() <= -100 ? "Volume: mute" : QString("Volume: %1 dB").arg(c_->volume(), 0, 'f', 2));
}

uint64_t MainWindow::tabList(int tab) const { return tabs_->tabData(tab).toULongLong(); }

void MainWindow::showLists() {
    const QSignalBlocker quiet(tabs_);
    const auto& lists = c_->lists().all();
    bool same = tabs_->count() == int(lists.size());
    for (int i = 0; same && i < tabs_->count(); ++i) same = tabList(i) == lists[size_t(i)].id;
    if (!same) { // while one is being dragged they stay the same
        while (tabs_->count()) tabs_->removeTab(0);
        for (auto& p : lists) tabs_->setTabData(tabs_->addTab(""), qulonglong(p.id));
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        const QString name = qt(lists[size_t(i)].name).replace('&', "&&");
        if (tabs_->tabText(i) != name) tabs_->setTabText(i, name);
        if (lists[size_t(i)].id == c_->active()) tabs_->setCurrentIndex(i);
    }
}

void MainWindow::showTitle() {
    setWindowTitle(c_->track() ? qt(titleFormat_(*c_->track(), c_->extra())) + "  [" APP_NAME "]" : QString(APP_NAME));
    showPosition();
}

void MainWindow::showPosition() {
    const auto& s = c_->status();
    const bool playing = c_->state() != Controller::State::Stopped && c_->track();
    const double length = playing ? c_->track()->length : 0;
    seek_->setEnabled(playing && length > 0);
    seek_->setMaximum(std::max(1, int(length * 1000)));
    if (!seek_->isSliderDown()) seek_->setValue(int(s.position * 1000));
    status_->setText(playing ? qt(statusFormat_(*c_->track(), c_->extra())) : "Playback stopped.");
    output_->setText(playing && !s.output.empty() ? qt(s.output + (s.bitPerfect ? " | bit-perfect" : "")) : "");
    output_->setToolTip(playing && !s.bitPerfect ? "Not bit-perfect: " + qt(s.why) : QString());
}

void MainWindow::showPreferences(const QString& page) {
    auto* d = new PreferencesDialog(c_, this);
    if (!page.isEmpty()) d->showPage(page);
    connect(d, &PreferencesDialog::displayChanged, this, [this] {
        view_->model()->setColumns(loadColumns(c_->settings()));
        loadFormats();
        showOptions();
        showTitle();
    });
    d->show();
}

void MainWindow::showConsole() {
    auto* d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle("Console");
    d->resize(700, 360);
    auto* text = new QPlainTextEdit(c_->messages().join('\n'));
    text->setReadOnly(true);
    (new QVBoxLayout(d))->addWidget(text);
    connect(c_, &Controller::message, text, [this, text] { text->appendPlainText(c_->messages().back()); });
    d->show();
}

void MainWindow::tabMenu(const QPoint& at) {
    const int tab = tabs_->tabAt(at);
    const uint64_t list = tab < 0 ? 0 : tabList(tab);
    QMenu menu(this);
    if (list) {
        menu.addAction("Rename playlist", this, [this, list] { rename(list); });
        menu.addAction("Remove playlist", this, [this, list] { removeList(list); });
    }
    menu.addAction("Add new playlist", this, [this] { const uint64_t n = c_->lists().create("New playlist"); c_->edited(); c_->setActive(n); });
    menu.addAction("Restore removed playlist", this, [this] { if (const uint64_t n = c_->lists().restore()) { c_->edited(); c_->setActive(n); } });
    if (list) menu.addAction("Save playlist...", this, [this, list] { c_->setActive(list); savePlaylist(); });
    menu.exec(tabs_->mapToGlobal(at));
}

void MainWindow::rename(uint64_t list) {
    const auto* p = c_->lists().find(list);
    if (!p) return;
    const QString name = QInputDialog::getText(this, "Rename playlist", "Name", QLineEdit::Normal, qt(p->name));
    if (name.isEmpty() || !c_->lists().find(list)) return;
    c_->lists().rename(list, std8(name));
    c_->edited();
}

void MainWindow::removeList(uint64_t list) {
    // The neighbour becomes active rather than the first.
    const auto& all = c_->lists().all();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == list && list == c_->active() && all.size() > 1) { c_->setActive(all[i + 1 < all.size() ? i + 1 : i - 1].id); break; }
    c_->lists().remove(list);
    c_->edited();
}

void MainWindow::savePlaylist() {
    const auto* p = c_->lists().find(c_->active());
    QString path = QFileDialog::getSaveFileName(this, "Save playlist", qt(p->name) + ".m3u8", "Playlist (*.m3u8)");
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        path += ".m3u8";
        if (QFileInfo::exists(path) && QMessageBox::question(this, "Save playlist", path + " exists. Replace it?") != QMessageBox::Yes) return;
    }
    try { core::writePlaylistFile(std8(path), p->items); }
    catch (const std::exception& e) { QMessageBox::warning(this, "Save playlist", qt(e.what())); }
}

void MainWindow::sortBy(const std::string& format) {
    auto which = view_->selection(); // two or more: only these
    if (which.size() < 2) which.clear();
    if (c_->lists().sort(c_->active(), core::TitleFormat(format), false, which)) c_->edited();
}

void MainWindow::removeWhere(const std::function<bool(const core::Track&)>& test) {
    const auto* p = c_->lists().find(c_->active());
    std::vector<size_t> which;
    for (size_t i = 0; i < p->items.size(); ++i) if (test(*p->items[i].track)) which.push_back(i);
    if (!which.empty() && c_->lists().erase(p->id, which)) c_->edited();
}

} // namespace lv::ui
