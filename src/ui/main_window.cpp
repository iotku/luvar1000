#include "main_window.h"
#include "component_menus.h"
#include "icons.h"
#include "tag_question.h"
#include "look.h"
#include "columns/import.h"
#include "fth_import.h"
#include "columns/interface.h"
#include "menus.h"
#include "album_list.h"
#include "component_visual.h"
#include "facets.h"
#include "dialogs.h"
#include "layout.h"
#include "panels.h"
#include "file_dialogs.h"
#include "foreign_drop.h"
#include "file_history.h"
#include "global_keys.h"
#include "playlist_view.h"
#include "shortcuts.h"
#include "equalizer_window.h"
#include "on_top.h"
#include "radio_window.h"
#include "spectrum.h"
#include "theme.h"
#include "toolbar_parts.h"
#include "tray.h"

#include <QClipboard>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonDocument>
#include <QFrame>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QPainter>
#include <QPainterPath>
#include <QSaveFile>
#include <QSlider>
#include <QStatusBar>
#include <QTimer>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWindow>

#include <cmath>
#include <set>

namespace lv::ui {

namespace {
const QStringList kFirstBars{"Menu", "Playback buttons", "Playback order", "Spectrum", "Volume", "Seekbar"};
constexpr char kTitle[] = "[%artist% - ]['['%album%" LV_DISC "[ #%tracknumber%]']' ]%title%[ // %track artist%]";
constexpr char kStatus[] = "$if(%ispaused%,Paused | ,)%codec% | %bitrate% kbps | %samplerate% Hz | %channels% | %playback_time%[ / %length%]";

// Never folds its buttons away; the others give way instead.
class FirmToolBar : public SizedBar {
public:
    using SizedBar::SizedBar;
    QSize minimumSizeHint() const override { return QToolBar::sizeHint(); }
};

struct Clicked : QObject { // passes on double-clicks
    std::function<void()> then;
    Clicked(QObject* on, std::function<void()> f) : QObject(on), then(std::move(f)) { on->installEventFilter(this); }
    bool eventFilter(QObject*, QEvent* e) override { if (e->type() != QEvent::MouseButtonDblClick) return false; then(); return true; }
};

// Loudness halves roughly every 10 dB, so the top of the range gets most of the slider.
} // namespace
double toDecibels(int v) { return v <= 0 ? -100 : std::round(std::max(-99.0, 50 * std::log10(v / 1000.0)) * 100) / 100; }
int fromDecibels(double db) { return db <= -100 ? 0 : int(std::lround(1000 * std::pow(10, db / 50))); }

// Work in progress reports to what is still whole here
MainWindow::~MainWindow() { qDeleteAll(findChildren<ProgressDialog*>()); }

MainWindow::MainWindow(Controller* controller)
    : c_(controller), layout_(new LayoutView(controller)),
      hidden_(new TrackView(controller, true, this, [this] { return layout_ && layout_->findChild<TrackView*>("playlist") != nullptr; })),
      menus_(new QMenuBar), status_(new QLabel), sums_(new QLabel), decoder_(new QToolButton), output_(new QToolButton) {
    setWindowTitle(APP_NAME " " APP_VERSION);
    setWindowIcon(QIcon(":/icon.png"));
    resize(1100, 680);
    makeMenus();
    makeToolbar();
    nameCommands(menus_);
    fillButtons();
    for (auto& i : commands(this)) addAction(i.action); // so that keys also work while the menus are hidden
    loadShortcuts(this, c_);
    connect(componentMenus_, &ComponentMenus::changed, this, [this] {
        for (auto& i : commands(this)) addAction(i.action);
        loadShortcuts(this, c_);
        drawIcons();
        fillButtons();
        if (globalKeys_) globalKeys_->update();
    });
    hidden_->setObjectName("hidden");
    hidden_->hide();
    auto* middle = new QWidget;
    auto* rows = new QVBoxLayout(middle);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    rows->addWidget(makeEditingBar());
    rows->addWidget(layout_, 1);
    connect(layout_, &LayoutView::toolbarLockWanted, this, &MainWindow::lockToolbar);
    setCentralWidget(middle);
    statusBar()->addWidget(status_, 1);
    statusBar()->addPermanentWidget(sums_);
    sums_->setObjectName("sums");
    sums_->hide();
    new Clicked(status_, [this] { showNowPlaying(); });
    status_->setToolTip("Double-click to show the playing track");
    statusBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(statusBar(), &QWidget::customContextMenuRequested, this, [this](const QPoint& at) { statusMenu(statusBar()->mapToGlobal(at)); });
    for (auto changed : {&Controller::selectionChanged, &Controller::listsChanged, &Controller::activeChanged, &Controller::optionsChanged}) connect(c_, changed, this, &MainWindow::showSums);
    for (auto* b : {decoder_, output_}) {
        b->setAutoRaise(true);
        b->hide();
        statusBar()->addPermanentWidget(b);
    }
    decoder_->setObjectName("decoder");
    output_->setObjectName("output");
    connect(output_, &QToolButton::clicked, this, [this] { showPreferences("Output"); });
    connect(decoder_, &QToolButton::clicked, this, [this] {
        if (const auto* o = c_->decoder(); o && !o->settings.empty()) c_->openComponentSettings(qt(o->component.name));
        else showPreferences("Decoding"); // which decoders there are
    });
    status_->setTextFormat(Qt::PlainText);
    status_->setObjectName("status");
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long text does not widen the window
    saying_.setSingleShot(true);
    connect(&saying_, &QTimer::timeout, this, &MainWindow::showPosition);
    layout_->toolbar = {[this] { return toolbarNow(); }, [this](const QJsonObject& t) { setToolbar(t); }};

    connect(c_, &Controller::trackChanged, this, &MainWindow::showTitle);
    connect(c_, &Controller::songChanged, this, &MainWindow::showTitle);
    connect(c_, &Controller::tagsChanged, this, &MainWindow::showTitle);
    connect(c_, &Controller::stateChanged, this, &MainWindow::showPosition);
    connect(c_, &Controller::positionChanged, this, &MainWindow::showPosition);
    connect(c_, &Controller::optionsChanged, this, &MainWindow::showOptions);
    connect(c_, &Controller::preferencesWanted, this, &MainWindow::showPreferences);
    connect(c_, &Controller::describedWanted, this, [this](const QString& component, const QString& id) {
        for (auto* v : findChildren<ComponentVisual*>()) if (v->component() == component && v->id() == id && v->isVisible()) { v->window()->raise(); v->window()->activateWindow(); v->setFocus(); return; }
        for (auto& o : c_->offers()) if (const auto* d = o.describedAs(std8(id)); d && qt(o.component.name) == component) return showVisual(component, id, qt(d->name));
    });
    connect(c_, &Controller::helpWanted, this, [this] { showFormatHelp(preferences_ ? static_cast<QWidget*>(preferences_) : this); });
    connect(c_, &Controller::tracksDropped, this, [this](const std::vector<core::TrackRef>& tracks, const std::function<void()>& taken) { new ForeignDrop(tracks, taken, this); });
    connect(c_, &Controller::outputFailed, this, &MainWindow::showOutputFailure);
    connect(c_, &Controller::tagsAsked, this, &MainWindow::askAboutTags);
    for (auto& name : c_->componentsAsking()) askAboutTags(name);
    connect(c_, &Controller::stateChanged, this, [this] { if (failure_ && c_->state() != Controller::State::Paused) failure_->close(); }); // tried again, or stopped
    connect(c_, &Controller::message, this, [this](const QString& text) { say(text); });
    connect(c_, &Controller::scanProgress, this, [this](qulonglong done, qulonglong total) {
        if (done && !total) say(QString("Media library: looking for files, %1 so far").arg(done));
        else if (total) say(QString("Media library: %1 of %2 files").arg(done).arg(total));
        else say({});
    });
    restoreGeometry(c_->settings().value("window/geometry").toByteArray());
    restoreState(c_->settings().value("window/toolbars").toByteArray(), 2);
    if (const QByteArray saved = c_->settings().value("layout").toByteArray(); !saved.isEmpty()) {
        try { layout_->setLayout(readLayout(saved)); }
        catch (const std::exception&) {} // the default
        layout_->forget();
    }
    drawIcons();
    loadFormats();
    showOptions();
    showSums();
    showTitle();
    showPosition();
    playlist()->setFocus();
    tray_ = new Tray(c_, this);
    globalKeys_ = new GlobalKeys(c_, this);
}

void MainWindow::save() {
    auto& s = c_->settings();
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/toolbars", saveState(2));
    s.setValue("layout", writeLayout(layout_->layout()));
}
void MainWindow::finish() {
    c_->leave();
    emit finished();
}
void MainWindow::closeEvent(QCloseEvent* e) {
    save();
    if (!quitting_ && !qApp->isSavingSession() && tray_->hidesOn("close")) {
        c_->save();
        e->ignore();
        hide();
        return;
    }
    quitting_ = true;
    finish();
    QMainWindow::closeEvent(e);
}
void MainWindow::quit() {
    quitting_ = true;
    if (isVisible()) close();
    else finish(); // was saved when it was hidden
}
void MainWindow::present() {
    if (isMinimized()) setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}
void MainWindow::showOrHide() {
    // Under Wayland a window does not know that it is minimized, only that nobody sees it
    const bool seen = isVisible() && !isMinimized() && windowHandle()->isExposed();
    putAway();
    if (!seen) present();
}
void MainWindow::putAway() { if (isVisible()) { save(); hide(); } }

void MainWindow::drawIcons() {
    const QColor colour = palette().color(QPalette::ButtonText);
    for (auto& i : commands(this)) {
        i.action->setIcon(commandIcon(i.name, colour));
        i.action->setIconVisibleInMenu(false);
    }
}
void MainWindow::changeEvent(QEvent* e) {
    if (e->type() == QEvent::PaletteChange) drawIcons();
    // Later, as the window is in the middle of it. Wayland never tells
    if (e->type() == QEvent::WindowStateChange && isMinimized() && tray_ && tray_->hidesOn("minimize"))
        QTimer::singleShot(0, this, [this] { if (isMinimized() && isVisible()) { save(); hide(); } });
    QMainWindow::changeEvent(e);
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
QWidget* MainWindow::makeEditingBar() { // on top of the layout while clicks change it
    auto* bar = new QFrame;
    bar->setObjectName("editing_bar");
    bar->setAutoFillBackground(true);
    bar->setBackgroundRole(QPalette::Highlight);
    auto* text = new QLabel("<b>Layout editing mode</b> &nbsp; Right-click anything to change it");
    text->setForegroundRole(QPalette::HighlightedText);
    text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // it does not widen the window
    auto* undo = new QPushButton("Undo");
    auto* done = new QPushButton("Done");
    undo->setObjectName("editing_undo");
    done->setObjectName("editing_done");
    done->setToolTip("Leaves layout editing mode (Esc)");
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(8, 4, 8, 4);
    row->addWidget(text, 1);
    row->addWidget(undo);
    row->addWidget(done);
    connect(undo, &QPushButton::clicked, this, [this] { layout_->undo(); });
    connect(done, &QPushButton::clicked, this, [this] { layout_->setEditing(false); });
    connect(layout_, &LayoutView::rebuilt, undo, [this, undo] { undo->setEnabled(layout_->canUndo()); });
    connect(layout_, &LayoutView::editingChanged, bar, [this, bar, undo](bool on) {
        undo->setEnabled(layout_->canUndo());
        bar->setVisible(on);
        editLayout_->setChecked(on);
    });
    bar->hide();
    return bar;
}

void MainWindow::makeMenus() {
    const auto add = [this](QMenu* menu, const QString& name, const char* key, auto action) {
        QAction* a = menu->addAction(name);
        if (*key) a->setShortcut(QKeySequence(key));
        connect(a, &QAction::triggered, this, action);
        return a;
    };
    const auto active = [this] { return c_->active(); };

    makeRoomForArrows();
    QMenu* file = menus_->addMenu("&File");
    add(file, "&Open...", "Ctrl+O", [this] { c_->openFiles(QFileDialog::getOpenFileNames(this, "Open", {}, Controller::fileTypes())); });
    file->addSeparator();
    add(file, "Add files...", "", [this] { c_->addFiles(QFileDialog::getOpenFileNames(this, "Add files", {}, Controller::fileTypes()), c_->active(), SIZE_MAX); });
    add(file, "Add folder...", "", [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, "Add folder");
        if (!folder.isEmpty()) c_->addFiles({folder}, c_->active(), SIZE_MAX);
    });
    add(file, "Add location...", "Ctrl+U", [this] {
        const QString address = QInputDialog::getText(this, "Add location", "Address of a radio station, a playlist or a file", QLineEdit::Normal, "http://").trimmed();
        if (address.isEmpty() || address.endsWith("://")) return;
        c_->addFiles({address.contains("://") ? address : "http://" + address}, c_->active(), SIZE_MAX);
    });
    file->addSeparator();
    add(file, "&New playlist", "Ctrl+N", [this] { const uint64_t list = c_->lists().create("New playlist"); c_->edited(); c_->setActive(list); });
    add(file, "&Load playlist...", "", [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, "Load playlist", {}, "Playlists (*.m3u *.m3u8 *.pls *.fpl)");
        for (auto& p : paths) {
            const uint64_t list = c_->lists().create(std8(QFileInfo(p).completeBaseName()));
            c_->edited();
            c_->setActive(list);
            c_->addFiles({p}, list, 0);
        }
    });
    add(file, "&Save playlist...", "Ctrl+S", [this] { savePlaylist(c_, c_->active(), this); });
    QAction* beforePreferences = file->addSeparator();
    add(file, "&Preferences", "Ctrl+P", [this] { showPreferences(); });
    file->addSeparator();
    add(file, "E&xit", "", &MainWindow::quit);

    QMenu* edit = menus_->addMenu("&Edit");
    undo_ = add(edit, "&Undo", "Ctrl+Z", [this, active] { if (c_->lists().undo(active())) c_->edited(); });
    redo_ = add(edit, "&Redo", "Ctrl+Y", [this, active] { if (c_->lists().redo(active())) c_->edited(); });
    edit->addSeparator();
    add(edit, "&Clear", "", [this] { removeWhere([](auto&) { return true; }); });
    add(edit, "Select &all", "Ctrl+A", [this] { playlist()->selectAll(); });
    QMenu* selection = edit->addMenu("&Selection");
    connect(selection, &QMenu::aboutToShow, this, [this, selection] { selection->clear(); playlist()->addSelectionActions(selection); });
    QMenu* sort = edit->addMenu("S&ort");
    hidden_->addSortActions(sort, true); // all, whatever is selected: that has the same in its own menu
    add(edit, "S&earch", "Ctrl+F", [this] { (new SearchDialog(c_, true, this))->show(); });
    edit->addSeparator();
    add(edit, "Remove &duplicates", "", [this] {
        auto seen = std::make_shared<std::set<std::tuple<std::string, uint32_t, double>>>();
        removeWhere([seen](const core::Track& t) { return !seen->insert({t.path, t.subsong(), t.start()}).second; });
    });
    add(edit, "Remove dea&d items", "", [this] { removeWhere([](const core::Track& t) { return !audio::isAddress(t.path) && !QFileInfo::exists(qt(t.path)); }); });

    QMenu* view = menus_->addMenu("&View");
    alwaysOnTop_ = add(view, "Always on &Top", "Alt+A", [this] { keepOnTop(alwaysOnTop_->isChecked(), true); });
    alwaysOnTop_->setCheckable(true);
    alwaysOnTop_->setChecked(c_->settings().value("always_on_top", false).toBool());
    view->addSeparator();
    QMenu* visualisations = view->addMenu("&Visualizations");
    for (auto& kind : Visualisation::kinds())
        add(visualisations, kind.name, "", [this, kind] {
            auto* d = new QDialog(this);
            d->setAttribute(Qt::WA_DeleteOnClose);
            d->setWindowTitle(kind.name);
            d->resize(560, 320);
            auto* l = new QVBoxLayout(d);
            l->setContentsMargins(0, 0, 0, 0);
            auto* v = Visualisation::make(kind.id, c_);
            const QString key = QString("visual_options/") + kind.id; // of windows; panels have theirs in the layout
            v->setOptions(QJsonDocument::fromJson(c_->settings().value(key).toByteArray()).object());
            connect(v, &Visualisation::optionsChanged, this, [this, v, key] { c_->settings().setValue(key, QJsonDocument(v->options()).toJson(QJsonDocument::Compact)); });
            l->addWidget(v);
            d->show();
        });
    QMenu* dsp = view->addMenu("&DSP");
    add(dsp, "&Equalizer", "", [this] { EqualizerWindow::open(c_, this); });
    add(view, "&Console", "", &MainWindow::showConsole);
    add(view, "&Internet Radio", "", [this] {
        if (auto* open = findChild<RadioWindow*>()) { open->raise(); open->activateWindow(); }
        else (new RadioWindow(c_, this))->QDialog::show();
    });
    add(view, "&Playlist Manager", "", [this] {
        for (auto* m : findChildren<PlaylistManager*>()) if (m->window() != this) { m->window()->raise(); m->window()->activateWindow(); return; }
        showView(new PlaylistManager(c_), "Playlist Manager", {300, 400});
    });
    QAction* afterPanels = view->addSeparator();
    const auto showVisuals = [this, view, visualisations, afterPanels] { // those of components
        qDeleteAll(visuals_);
        visuals_.clear();
        bool separated = false;
        for (auto& o : c_->offers())
            for (auto& v : o.visuals) {
                if (const auto* d = o.describedAs(v.id); !o.lists(v) || (d && d->kind == bridge::Described::Tree)) continue; // which is in the menu of the library
                if (v.visual && !separated) visuals_.append(visualisations->addSeparator());
                separated = separated || v.visual;
                visuals_.append(new QAction(qt(v.name).replace("&", "&&"), this));
                if (v.visual) visualisations->addAction(visuals_.back());
                else view->insertAction(afterPanels, visuals_.back()); // below the windows of ours
                connect(visuals_.back(), &QAction::triggered, this, [this, component = qt(o.component.name), id = qt(v.id), name = qt(v.name), panel = v.panel] {
                    if (panel) showVisual(component, id, name);
                    else c_->openVisual(component, id);
                });
            }
    };
    connect(c_, &Controller::componentsChanged, visualisations, showVisuals);
    showVisuals();
    QMenu* layout = view->addMenu("&Layout");
    editLayout_ = add(layout, "Enable layout editing mode", "", [this] {
        layout_->setEditing(editLayout_->isChecked());
    });
    editLayout_->setCheckable(true);
    QAction* undoLayout = add(layout, "Undo layout change", "", [this] { layout_->undo(); });
    connect(layout, &QMenu::aboutToShow, this, [this, undoLayout] { undoLayout->setEnabled(layout_->canUndo()); });
    layout->addSeparator();
    add(layout, "Quick setup...", "", &MainWindow::showQuickSetup);
    add(layout, "Import layout...", "", &MainWindow::importLayout);
    add(layout, "Export layout...", "", &MainWindow::exportLayout);

    QMenu* playback = menus_->addMenu("&Playback");
    add(playback, "&Stop", "", [this] { c_->stop(); });
    pause_ = add(playback, "P&ause", "", [this] { if (c_->state() != Controller::State::Stopped) c_->playOrPause(); showPlaying(); });
    play_ = add(playback, "&Play", "", [this] { c_->play(); showPlaying(); });
    for (auto* a : {pause_, play_}) a->setCheckable(true);
    connect(c_, &Controller::stateChanged, this, &MainWindow::showPlaying);
    showPlaying();
    add(playback, "P&revious", "", [this] { c_->previous(); });
    add(playback, "&Next", "", [this] { c_->next(); });
    add(playback, "Ran&dom", "", [this] { c_->playRandom(); });
    playback->addSeparator();
    QMenu* order = playback->addMenu("&Order");
    auto* group = new QActionGroup(this);
    for (int i = 0; i < int(orderNames().size()); ++i) {
        QAction* a = add(order, qPrintable(orderNames()[i]), "", [this, i] { c_->setOrder(i); });
        a->setCheckable(true);
        group->addAction(a);
        orders_.push_back(a);
    }
    stopAfter_ = add(playback, "Stop after &current", "", [this] { c_->setStopAfter(!c_->stopAfter()); });
    stopAfter_->setCheckable(true);
    followCursor_ = add(playback, "Playback follows c&ursor", "", [this] { c_->setPlaybackFollowsCursor(followCursor_->isChecked()); });
    followCursor_->setCheckable(true);
    follow_ = add(playback, "Cursor &follows playback", "", [this] { c_->settings().setValue("cursor_follows_playback", follow_->isChecked()); });
    follow_->setCheckable(true);
    connect(playback, &QMenu::aboutToShow, this, &MainWindow::showOptions);

    QMenu* library = menus_->addMenu("&Library");
    add(library, "&Album List", "", &MainWindow::showAlbumList);
    add(library, "&Facets", "", &MainWindow::showFacets);
    add(library, "&Search", "", [this] { (new SearchDialog(c_, false, this))->show(); });
    QAction* after = add(library, "&Rescan folders", "", [this] { c_->rescan(); });
    QAction* undoFiles = add(library, "&Undo file changes...", "", [this] { askUndoFiles(c_, true, this); });
    QAction* redoFiles = add(library, "R&edo file changes...", "", [this] { askUndoFiles(c_, false, this); });
    const auto showHistory = [this, undoFiles, redoFiles] {
        for (auto [a, undo] : {std::pair{undoFiles, true}, {redoFiles, false}}) {
            const auto e = c_->fileHistory().next(undo);
            a->setEnabled(e.has_value());
            a->setStatusTip(e ? e->what : "");
        }
    };
    connect(&c_->fileHistory(), &FileHistory::changed, library, showHistory);
    showHistory();
    library->addSeparator();
    add(library, "&Configure", "", [this] { showPreferences("Media Library"); });
    const auto showViewers = [this, library, after] { // those of components
        qDeleteAll(viewers_);
        viewers_.clear();
        for (auto& o : c_->offers())
            for (auto& v : o.viewers) {
                auto* a = new QAction(qt(v).replace("&", "&&"), this);
                connect(a, &QAction::triggered, c_, [c = c_, component = qt(o.component.name), viewer = qt(v)] { c->openViewer(component, viewer); });
                library->insertAction(after, a);
                viewers_.append(a);
            }
    };
    connect(c_, &Controller::componentsChanged, library, showViewers);
    showViewers();

    QMenu* help = menus_->addMenu("&Help");
    add(help, "&Title formatting help", "", [this] { showFormatHelp(this); });
    add(help, "&Search query syntax", "", [this] { showQueryHelp(this); });
    QAction* beforeAbout = help->addSeparator();
    add(help, "&About", "", [this] {
        QMessageBox::about(this, "About " APP_NAME, "<b>" APP_NAME "</b> " APP_VERSION "<p>A music player for Linux. MIT license.<p>"
            "This is an independent project, not affiliated with or endorsed by the maker of any other player.");
    });

    componentMenus_ = new ComponentMenus(c_, {{"File", {file, beforePreferences, true}}, {"Edit", {edit, nullptr, true}}, {"View", {view, afterPanels}},
                                              {"Playback", {playback, nullptr, true}}, {"Library", {library, after}}, {"Help", {help, beforeAbout, true}}}, this);

    // Without a menu entry
    const auto key = [this](const char* keys, auto action) { auto* a = new QAction(this); a->setShortcut(QKeySequence(keys)); connect(a, &QAction::triggered, this, action); addAction(a); };
    key("Media Play", [this] { c_->playOrPause(); });
    key("Media Stop", [this] { c_->stop(); });
    key("Media Next", [this] { c_->next(); });
    key("Media Previous", [this] { c_->previous(); });
    // Only in the list of keyboard shortcuts
    const auto command = [this](const char* name, auto action, const char* key = "") {
        auto* a = new QAction(name, this);
        a->setProperty("command", name);
        a->setProperty("standard_key", key);
        connect(a, &QAction::triggered, this, action);
    };
    command("File / Remove playlist", [this] { removePlaylist(c_, c_->active()); }, "Ctrl+W");
    command("File / Restore removed playlist", [this] { restorePlaylist(c_); });
    command("File / Rename playlist", [this] { renamePlaylist(c_, c_->active(), this); });
    command("Selection / Remove", [this] { playlist()->removeSelected(); });
    command("Selection / Crop", [this] { playlist()->cropToSelected(); });
    command("Selection / Send to new playlist", [this] { playlist()->copyToNewPlaylist(); });
    command("Selection / Add to playback queue", [this] { playlist()->enqueueSelected(); });
    command("Selection / Open containing folder", [this] { playlist()->openFolder(); });
    command("Selection / Properties", [this] { playlist()->showProperties(); });
    command("Playback / Clear playback queue", [this] { c_->lists().clearQueue(); c_->edited(); });
    command("Playback / Play or pause", [this] { c_->playOrPause(); });
    command("Playback / Volume up", [this] { c_->setVolume(toDecibels(std::min(fromDecibels(c_->volume()) + 50, 1000))); });
    command("Playback / Volume down", [this] { c_->setVolume(toDecibels(std::max(fromDecibels(c_->volume()) - 50, 0))); });
    command("Playback / Mute", [this] {
        if (c_->bitPerfect()) return c_->setVolume(-100); // which tells why not
        const bool silent = c_->volume() <= -100;
        if (!silent) loud_ = c_->volume();
        c_->setVolume(silent ? loud_ : -100);
    });
    command("View / Show or hide the window", [this] { showOrHide(); });
}

void MainWindow::makeToolbar() {
    // Menus and buttons share a row. When it gets narrow the last ones shrink first, then the menus; the buttons never do
    QToolBar *menus = new SizedBar("Menu"), *editing = new QToolBar("Layout editing mode");
    menus_->setNativeMenuBar(false);
    menus_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    menus->addWidget(menus_);
    editing->addAction(editLayout_);
    buttonBar_ = new FirmToolBar("Buttons");
    buttonBar_->setObjectName("Playback buttons"); // as it is saved, from when it had no others
    bars_ = {menus, buttonBar_, editing};
    for (auto& kind : barKinds()) {
        auto* bar = new SizedBar(kind.title);
        bar->setObjectName(kind.name); // as it is saved
        bar->addWidget(kind.make(c_));
        bars_.push_back(bar);
        for (auto* s : bar->findChildren<QComboBox*>()) connect(s, &QComboBox::activated, this, [this] { playlist()->setFocus(); });
    }
    for (auto* bar : bars_) {
        if (bar->objectName().isEmpty()) bar->setObjectName(bar->windowTitle());
        bar->setIconSize({18, 18});
    }
    arrangeToolbar(kFirstBars);
    loadBarWidths();
    lockToolbar(c_->settings().value("window/toolbar_locked", false).toBool());
    menus_->setContextMenuPolicy(Qt::CustomContextMenu); // Qt has none for a menu bar inside a toolbar
    connect(menus_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        const std::unique_ptr<QMenu> m(createPopupMenu());
        m->exec(menus_->mapToGlobal(at));
    });
}

QMenu* MainWindow::createPopupMenu() {
    auto* m = new QMenu(this);
    auto* lock = m->addAction("Lock the toolbar");
    lock->setCheckable(true);
    lock->setChecked(c_->settings().value("window/toolbar_locked", false).toBool());
    connect(lock, &QAction::toggled, this, &MainWindow::lockToolbar);
    m->addSeparator();
    auto parts = bars_;
    std::sort(parts.begin() + 1, parts.end(), [](auto* a, auto* b) { return a->windowTitle() < b->windowTitle(); }); // after the menus
    for (auto* bar : parts) m->addAction(bar->toggleViewAction());
    m->addSeparator();
    m->addAction("Reset toolbar", this, [this] {
        arrangeToolbar(kFirstBars);
        c_->settings().remove("window/bar_widths");
        loadBarWidths();
        buttons::store(c_->settings(), {});
        fillButtons();
    });
    m->addSeparator();
    m->addAction("Customize buttons...", this, &MainWindow::customizeButtons);
    return m;
}
void MainWindow::arrangeToolbar(const QStringList& shown) {
    for (auto* bar : bars_) { removeToolBarBreak(bar); removeToolBar(bar); }
    std::set<QToolBar*> there;
    for (QString name : shown) {
        const bool row = name.startsWith('|');
        if (row) name.remove(0, 1);
        const auto bar = std::find_if(bars_.begin(), bars_.end(), [&](auto* b) { return b->objectName() == name; });
        if (bar == bars_.end() || !there.insert(*bar).second) continue;
        if (row) addToolBarBreak(Qt::TopToolBarArea);
        addToolBar(Qt::TopToolBarArea, *bar);
        (*bar)->show();
    }
    for (auto* bar : bars_) if (!there.count(bar)) { addToolBar(Qt::TopToolBarArea, bar); bar->hide(); } // where the menu shows them
}
void MainWindow::loadBarWidths() {
    setWidths(bars_, QJsonDocument::fromJson(c_->settings().value("window/bar_widths").toByteArray()).object(), [](const QToolBar* b) { return b->objectName(); });
}
QJsonObject MainWindow::toolbarNow() const {
    std::vector<QToolBar*> all;
    for (auto* b : bars_) if (!b->isHidden() && !b->isFloating()) all.push_back(b);
    std::stable_sort(all.begin(), all.end(), [](auto* a, auto* b) { return std::pair(a->y(), a->x()) < std::pair(b->y(), b->x()); });
    QStringList names;
    for (size_t i = 0; i < all.size(); ++i) names << (i && all[i]->y() > all[i - 1]->y() ? "|" : "") + all[i]->objectName();
    QJsonObject out{{"bars", QJsonArray::fromStringList(names)}, {"buttons", QJsonArray::fromStringList(buttons::load(c_->settings()))}, {"state", QString(saveState(2).toBase64())}};
    if (const QByteArray widths = c_->settings().value("window/bar_widths").toByteArray(); !widths.isEmpty()) out["widths"] = QJsonDocument::fromJson(widths).object();
    return out;
}
void MainWindow::setToolbar(const QJsonObject& toolbar) {
    const auto list = [&](const char* key) { QStringList out; for (const QJsonValue v : toolbar[key].toArray()) out << v.toString(); return out; };
    QToolBar* const menus = bars_[0];
    const bool menu = !menus->isHidden();
    buttons::store(c_->settings(), list("buttons"));
    fillButtons();
    if (const QJsonObject widths = toolbar["widths"].toObject(); widths.isEmpty()) c_->settings().remove("window/bar_widths");
    else c_->settings().setValue("window/bar_widths", QJsonDocument(widths).toJson(QJsonDocument::Compact));
    loadBarWidths();
    if (toolbar["bars"].isArray()) arrangeToolbar(list("bars")); // also for parts that the state does not know
    if (const QString state = toolbar["state"].toString(); !state.isEmpty()) restoreState(QByteArray::fromBase64(state.toLatin1()), 2);
    if (menu) menus->show(); // whoever uses a file of somebody else is not to lose it
}
void MainWindow::fillButtons() { buttons::fill(buttonBar_, this, buttons::load(c_->settings())); }
void MainWindow::customizeButtons() {
    QStringList names;
    for (auto& i : commands(this)) names << i.name;
    names.removeDuplicates();
    auto* d = new ButtonsDialog(names, buttons::load(c_->settings()), this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    connect(d, &QDialog::accepted, this, [this, d] { buttons::store(c_->settings(), d->names()); fillButtons(); buttonBar_->show(); });
    d->open();
}
void MainWindow::lockToolbar(bool on) {
    c_->settings().setValue("window/toolbar_locked", on);
    for (auto* bar : bars_) bar->setMovable(!on);
    layout_->lockToolbars(on);
}

void MainWindow::showPlaying() { // both while paused. A click has changed the mark of what was clicked, which this puts right
    pause_->setChecked(c_->state() == Controller::State::Paused);
    play_->setChecked(c_->state() != Controller::State::Stopped);
}
void MainWindow::showOptions() {
    const int order = int(c_->lists().order);
    orders_[size_t(order)]->setChecked(true);
    stopAfter_->setChecked(c_->stopAfter());
    followCursor_->setChecked(c_->settings().value("playback_follows_cursor", false).toBool());
    follow_->setChecked(c_->settings().value("cursor_follows_playback", true).toBool());
}

void MainWindow::showTitle() {
    setWindowTitle(c_->track() ? qt(titleFormat_(*c_->track(), c_->extra())) + "  [" APP_NAME " " APP_VERSION "]" : QString(APP_NAME " " APP_VERSION));
    showPosition();
}

// Not by QStatusBar, which can draw its messages over what else is there
void MainWindow::say(const QString& text) {
    if (text.isEmpty()) saying_.stop();
    else saying_.start(6000);
    status_->setText(text.simplified()); // in one line
    if (text.isEmpty()) showPosition();
}

void MainWindow::showPosition() {
    const auto& s = c_->status();
    const bool playing = c_->state() != Controller::State::Stopped && c_->track();
    if (!saying_.isActive()) status_->setText(playing ? (!s.buffering ? "" : s.lost.empty() ? "Buffering | " : "Connection lost, trying again | ") + qt(statusFormat_(*c_->track(), c_->extra())) : "Playback stopped.");
    const auto show = [](QToolButton* b, const QString& text, const QString& tip) {
        b->setText(QString(text).replace('&', "&&"));
        b->setToolTip(tip);
        b->setVisible(!text.isEmpty());
    };
    const bool open = playing && !s.output.empty();
    const auto* component = c_->decoder();
    show(decoder_, !open ? "" : component ? qt(component->decoders.empty() ? component->component.name : component->decoders[0]) : "FFmpeg",
         !component ? "Built-in decoder. Click for all decoders" : "Decoded by " + qt(component->component.name) + (component->settings.empty() ? ", which has no settings" : ". Click for its settings"));
    show(output_, open ? output_->fontMetrics().elidedText(qt(s.device), Qt::ElideMiddle, 340) + (s.rate ? " | " + qt(audio::rateName(s.rate)) : "") + (s.bitPerfect ? " | bit-perfect" : "") : "",
         qt(s.output) + (s.bitPerfect ? "\nBit-perfect" : "\nNot bit-perfect: " + qt(s.why)) + "\nClick for the output settings");
}

void MainWindow::showOutputFailure(const QString& why) {
    if (failure_) failure_->deleteLater();
    failure_ = new QMessageBox(QMessageBox::Warning, "Output", "The audio output does not work, so playback is paused.", QMessageBox::Close, this);
    failure_->setObjectName("output_failed");
    failure_->setAttribute(Qt::WA_DeleteOnClose);
    failure_->setWindowModality(Qt::NonModal);
    failure_->setTextFormat(Qt::PlainText);
    failure_->setInformativeText(why);
    connect(failure_->addButton("Try again", QMessageBox::AcceptRole), &QPushButton::clicked, c_, [this] { if (c_->state() == Controller::State::Paused) c_->playOrPause(); });
    connect(failure_->addButton("Output settings...", QMessageBox::ActionRole), &QPushButton::clicked, this, [this] { showPreferences("Output"); });
    failure_->show();
}

void MainWindow::askAboutTags(const QString& component) {
    if (c_->tagRequests(component).empty()) return;
    for (auto* d : findChildren<TagQuestion*>()) if (d->component() == component && d->isVisible()) return; // it has this, too
    (new TagQuestion(c_, component, this))->show();
}

void MainWindow::showPreferences(const QString& page) {
    if (preferences_) { // one is enough: two could undo each other's changes
        if (!page.isEmpty()) preferences_->showPage(page);
        preferences_->setWindowState(preferences_->windowState() & ~Qt::WindowMinimized);
        preferences_->show();
        preferences_->raise();
        preferences_->activateWindow();
        return;
    }
    auto* d = new PreferencesDialog(c_, this);
    preferences_ = d;
    if (!page.isEmpty()) d->showPage(page);
    connect(d, &PreferencesDialog::albumListWanted, this, &MainWindow::showAlbumList);
    connect(d, &PreferencesDialog::quickSetupWanted, this, &MainWindow::showQuickSetup);
    connect(d, &PreferencesDialog::themeWanted, this, [this, d](bool import) { if (import) importTheme(c_, layout_, d); else exportTheme(c_, layout_, d); });
    connect(d, &PreferencesDialog::editingWanted, this, [this] { layout_->setEditing(true); });
    connect(d, &PreferencesDialog::displayChanged, this, [this] {
        emit c_->styleChanged();
        loadFormats();
        showOptions();
        showTitle();
    });
    connect(d, &PreferencesDialog::interfaceWanted, this, [this](bool wanted) {
        if (wanted != columns::active(c_->settings())) leavePreferences([&] { columns::switchTo(c_->settings(), wanted); });
    }, Qt::QueuedConnection);
    connect(d, &PreferencesDialog::importWanted, this, &MainWindow::importLayout);
    connect(d, &PreferencesDialog::undoImportWanted, this, [this] { leavePreferences([&] { columns::undoImport(c_->settings()); }); }, Qt::QueuedConnection);
    d->show();
}
void MainWindow::leavePreferences(const std::function<void()>& change) {
    const QPointer<PreferencesDialog> d = preferences_;
    const bool open = d && d->isVisible();
    if (d) {
        preferences_ = nullptr;
        if (open) d->reject();
    }
    save();
    change();
    adoptInterface();
    if (open) showPreferences("Display");
}
void MainWindow::adoptInterface() {
    QSettings& s = c_->settings();
    applyLook(loadLook(s));
    for (auto* list : layout_->findChildren<AlbumList*>()) list->loadView();
    try { layout_->setLayout(readLayout(s.value("layout").toByteArray())); }
    catch (const std::exception&) { layout_->setLayout(presets()[0].layout); }
    layout_->forget();
    fillButtons();
    loadBarWidths();
    arrangeToolbar(kFirstBars); // also for parts that what was saved does not know
    restoreState(s.value("window/toolbars").toByteArray(), 2);
    if (const QStringList wanted = s.value("window/bars").toStringList(); !wanted.isEmpty()) { // from an import
        s.remove("window/bars");
        arrangeToolbar(wanted);
    }
    loadFormats();
    emit c_->styleChanged();
    showOptions();
    showTitle();
    playlist()->setFocus();
    save();
}

void MainWindow::showEvent(QShowEvent* e) {
    QMainWindow::showEvent(e);
    if (!std::exchange(wasShown_, true) && alwaysOnTop_->isChecked()) keepOnTop(true, false);
}

void MainWindow::keepOnTop(bool on, bool asked) {
    if (!onTop_) onTop_ = new OnTop(this);
    onTop_->set(on, [this, on, asked](bool worked) {
        if (worked) return c_->settings().setValue("always_on_top", on);
        c_->log("The desktop does not keep the window on top for the player");
        alwaysOnTop_->setChecked(false);
        if (!asked) return;
        const QString menu = "Its own menu for windows may have it: right-click the title bar, or press Alt+F3 in KDE Plasma or Alt+Space in GNOME.";
        const QString command = OnTop::permission();
        if (command.isEmpty()) return void(QMessageBox::information(this, "Always on Top", "Under Wayland, only the desktop can keep a window on top, and this one does not do it for programs.\n\n" + menu));
        QMessageBox box(QMessageBox::Information, "Always on Top", "KDE Plasma can keep the window on top for the player, but a Flatpak may not ask it to.\n\n"
            "To allow it, run this command in a terminal, then restart the player:\n\n" + command + "\n\n"
            "It lets the player control the window manager, which weakens the sandbox. Without it, press Alt+F3 and choose More Actions > Keep Above Others.", QMessageBox::Close, this);
        box.setTextFormat(Qt::PlainText);
        box.setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        auto* copy = box.addButton("Copy command", QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == copy) QGuiApplication::clipboard()->setText(command);
    });
}

void MainWindow::showNowPlaying() {
    const auto p = c_->lists().playing();
    if (c_->state() == Controller::State::Stopped || !c_->lists().find(p.list)) return;
    c_->setActive(p.list);
    for (auto* v : layout_->findChildren<TrackView*>("playlist")) { v->clearSelection(); v->showPlaying(); }
}
void MainWindow::statusMenu(const QPoint& at) {
    QMenu menu;
    menu.addAction("Show the playing track", this, &MainWindow::showNowPlaying)->setEnabled(c_->state() != Controller::State::Stopped);
    menu.addSeparator();
    for (auto& [name, key] : {std::pair{"Length of what is selected", "status_selection"}, {"Volume", "status_volume"}}) {
        auto* a = menu.addAction(name, this, [this, key](bool on) { c_->setOption(key, on); });
        a->setCheckable(true);
        a->setChecked(c_->settings().value(key, false).toBool());
    }
    menu.exec(at);
}
void MainWindow::showSums() {
    QStringList parts;
    if (c_->settings().value("status_selection", false).toBool()) {
        double length = 0;
        size_t count = 0;
        const auto add = [&](const core::Track& t) { length += t.length; ++count; };
        for (auto& t : c_->selection()) add(*t);
        if (const auto* p = c_->lists().find(c_->active()); !count && p) for (auto& i : p->items) add(*i.track); // all, if nothing is
        parts.append(QString("%1 %2, %3").arg(count).arg(count == 1 ? "track" : "tracks", qt(core::formatTime(length))));
    }
    if (c_->settings().value("status_volume", false).toBool()) parts.append(c_->volume() <= -100 ? "mute" : QString("%1 dB").arg(c_->volume(), 0, 'f', 1));
    sums_->setText(parts.join(" | "));
    sums_->setVisible(!parts.isEmpty());
}

void MainWindow::showConsole() { showView(new ConsoleView(c_), "Console", {700, 360}); }

TrackView* MainWindow::playlist() const {
    TrackView* first = nullptr;
    for (auto* v : layout_->findChildren<TrackView*>("playlist")) {
        if (v->hasFocus()) return v;
        if (!first) first = v;
    }
    if (!first) hidden_->wake();
    return first ? first : hidden_;
}

void MainWindow::showVisual(const QString& component, const QString& id, const QString& name) {
    const QString key = "visualisations/" + component + "/" + id;
    const QByteArray kept = c_->settings().value(key).toByteArray();
    auto* v = new ComponentVisual(c_, component, id, name, {kept.begin(), kept.end()});
    auto* d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(name);
    d->resize(560, 320);
    auto* l = new QVBoxLayout(d);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(v);
    connect(v, &ComponentVisual::settingsChanged, d, [this, key, v] { c_->settings().setValue(key, QByteArray(reinterpret_cast<const char*>(v->settings().data()), qsizetype(v->settings().size()))); });
    connect(c_, &Controller::componentsChanged, d, [this, component, d] {
        if (std::none_of(c_->offers().begin(), c_->offers().end(), [&](auto& o) { return qt(o.component.name) == component && !c_->turnedOff(o.component); })) d->close(); // it was removed
    });
    d->show();
}
void MainWindow::showView(QWidget* view, const QString& title, QSize size) {
    auto* d = new QDialog(this);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(title);
    d->resize(size);
    (new QVBoxLayout(d))->addWidget(view);
    d->show();
}
void MainWindow::showAlbumList() { showView(new AlbumList(c_), "Album List", {380, 560}); }
void MainWindow::showFacets() { showView(new Facets(c_), "Facets", {720, 420}); }

void MainWindow::showQuickSetup() { (new QuickSetup(c_, layout_, this))->show(); }

void MainWindow::importLayout() {
    const QString path = QFileDialog::getOpenFileName(this, "Import layout", {}, "Layouts (*.json *.fth *.fcl)");
    if (path.isEmpty()) return;
    if (path.endsWith(".fcl", Qt::CaseInsensitive) || path.endsWith(".fth", Qt::CaseInsensitive)) return importForeign(path);
    QFile f(path);
    try {
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std8(f.errorString()));
        const QByteArray text = f.readAll();
        const QJsonDocument file = QJsonDocument::fromJson(text);
        layout_->setLayout(readLayout(text), file["toolbar"].toObject(), file["playlist"].toObject());
    } catch (const std::exception& e) { QMessageBox::warning(this, "Import layout", qt(e.what())); }
}
void MainWindow::importForeign(const QString& path) {
    const bool forColumns = path.endsWith(".fcl", Qt::CaseInsensitive);
    std::optional<columns::ImportDialog> d;
    try {
        const auto bytes = columns::bytesOf(path);
        const QString name = QFileInfo(path).fileName();
        const Look now = loadLook(c_->settings());
        d.emplace(forColumns ? columns::sourceOf(name, fcl::read(bytes), now, here(*c_, layout_->size()).panels) : sourceOf(name, fth::read(bytes), here(*c_, layout_->size())), preferences_ && preferences_->isVisible() ? static_cast<QWidget*>(preferences_) : this);
    } catch (const std::exception& e) { QMessageBox::warning(this, "Import layout", qt(e.what())); return; }
    if (d->exec() != QDialog::Accepted) return;
    const columns::Plan plan = d->chosen();
    d.reset(); // before Preferences, which it may belong to
    leavePreferences([&] {
        columns::switchTo(c_->settings(), forColumns);
        columns::keepForUndo(c_->settings());
        columns::take(c_->settings(), plan);
    });
}
void MainWindow::exportLayout() {
    const QString path = QFileDialog::getSaveFileName(this, "Export layout", "layout.json", "Layouts (*.json)");
    if (path.isEmpty()) return;
    QSaveFile f(path); // replaces an old one only when complete
    if (!f.open(QIODevice::WriteOnly) || f.write(writeLayout(layout_->layout(), toolbarNow(), playlistPart(c_))) < 0 || !f.commit()) QMessageBox::warning(this, "Export layout", f.errorString());
}

void MainWindow::removeWhere(const std::function<bool(const core::Track&)>& test) {
    const auto* p = c_->lists().find(c_->active());
    std::vector<size_t> which;
    for (size_t i = 0; i < p->items.size(); ++i) if (test(*p->items[i].track)) which.push_back(i);
    if (!which.empty() && c_->lists().erase(p->id, which)) c_->edited();
}

} // namespace lv::ui
