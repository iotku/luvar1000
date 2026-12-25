#include "radio_window.h"
#include "steady.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <algorithm>
#include <stdexcept>

namespace lv::ui {

namespace {
constexpr char kList[] = "Internet radio"; // the playlist for stations that are played from here

// The first is any of the others
QStringList servers(Controller* c) {
    if (const QString own = c->settings().value("radio/server").toString(); !own.isEmpty()) return {own};
    return {"https://all.api.radio-browser.info", "https://de1.api.radio-browser.info", "https://fi1.api.radio-browser.info"};
}
bool onWeb(const QString& address) { return address.startsWith("http://", Qt::CaseInsensitive) || address.startsWith("https://", Qt::CaseInsensitive); }

class Row : public QTreeWidgetItem {
public:
    explicit Row(const Station& s) : QTreeWidgetItem({s.name, s.tags, s.country, s.language, s.codec, s.bitrate ? QString("%1 kbps").arg(s.bitrate) : "", s.clicks ? QString::number(s.clicks) : ""}), station(s) {
        for (const int i : {5, 6}) setTextAlignment(i, Qt::AlignRight | Qt::AlignVCenter);
    }
    bool operator<(const QTreeWidgetItem& other) const override {
        const auto& o = static_cast<const Row&>(other).station;
        const int by = treeWidget()->sortColumn();
        if (by < 0) return false;
        if (by == 5) return station.bitrate < o.bitrate;
        if (by == 6) return station.clicks < o.clicks;
        return text(by).localeAwareCompare(other.text(by)) < 0;
    }
    const Station station;
};

core::TrackRef toTrack(const Station& s) {
    core::Track t;
    t.path = std8(s.address);
    core::Fields::List tags{{"title", std8(s.name)}};
    if (!s.tags.isEmpty()) tags.emplace_back("genre", std8(s.tags));
    t.tags = tags;
    return std::make_shared<const core::Track>(std::move(t));
}
} // namespace

std::vector<Station> readStations(const QByteArray& json) {
    QJsonParseError e;
    const auto document = QJsonDocument::fromJson(json, &e);
    if (!document.isArray()) throw std::runtime_error("the answer is not a list of stations");
    std::vector<Station> out;
    for (auto v : document.array()) {
        const QJsonObject o = v.toObject();
        const auto text = [&](const char* key) { return o[key].toString().simplified(); };
        Station s{text("stationuuid"), text("name"), text("url"), text("homepage"), text("tags").replace(",", ", "), text("country"), text("language").replace(",", ", "), text("codec"), std::max(0, o["bitrate"].toInt()), std::max(0, o["clickcount"].toInt())};
        // The address of a playlist would give several entries. Others are better as they are, as what they lead to may change
        const QString path = QUrl(s.address).path().toLower();
        for (auto* end : {".m3u", ".pls", ".asx", ".xspf"}) if (path.endsWith(end) && onWeb(text("url_resolved"))) s.address = text("url_resolved");
        if (!onWeb(s.address)) continue;
        if (s.name.isEmpty()) s.name = s.address;
        if (s.codec == "UNKNOWN") s.codec.clear();
        if (!onWeb(s.homepage)) s.homepage.clear();
        out.push_back(std::move(s));
    }
    return out;
}
QJsonObject toJson(const Station& s) {
    return {{"stationuuid", s.id}, {"name", s.name}, {"url", s.address}, {"homepage", s.homepage}, {"tags", s.tags}, {"country", s.country}, {"language", s.language}, {"codec", s.codec}, {"bitrate", s.bitrate}, {"clickcount", s.clicks}};
}
QString stationQuery(const QString& field, const QString& words) {
    QUrlQuery q{{"order", "clickcount"}, {"reverse", "true"}, {"hidebroken", "true"}, {"limit", QString::number(RadioWindow::kMost)}};
    if (!words.isEmpty()) q.addQueryItem(field, QString::fromLatin1(QUrl::toPercentEncoding(words)));
    return "/json/stations/search?" + q.toString(QUrl::FullyEncoded);
}

RadioWindow::RadioWindow(Controller* controller, QWidget* parent)
    : QDialog(parent), c_(controller), words_(new QLineEdit), field_(new QComboBox), tabs_(new QTabWidget), found_(new Steady<QTreeWidget>), known_(new Steady<QTreeWidget>), note_(new QLabel),
      play_(new QPushButton("Play")), add_(new QPushButton("Add to playlist")), remove_(new QPushButton("Remove")) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("internet_radio");
    setWindowTitle("Internet radio");
    resize(900, 520);
    words_->setObjectName("words");
    words_->setPlaceholderText("Search");
    words_->setClearButtonEnabled(true);
    for (auto [name, id] : {std::pair{"Name", "name"}, {"Genre", "tag"}, {"Country", "country"}, {"Language", "language"}}) field_->addItem(name, id);
    field_->setObjectName("field");
    note_->setObjectName("note");
    note_->setTextFormat(Qt::PlainText);
    note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // a long problem must not widen the window
    note_->setWordWrap(true);
    auto* top = new QHBoxLayout;
    top->addWidget(words_, 1);
    top->addWidget(field_);
    auto* first = new QWidget;
    auto* page = new QVBoxLayout(first);
    page->addLayout(top);
    page->addWidget(found_, 1);
    tabs_->addTab(first, "Search");
    tabs_->addTab(known_, "Known stations");
    found_->setObjectName("found");
    known_->setObjectName("known");
    for (auto* list : {found_, known_}) {
        list->setHeaderLabels({"Name", "Genre", "Country", "Language", "Codec", "Bitrate", "Listeners"});
        list->setRootIsDecorated(false);
        list->setUniformRowHeights(true);
        list->setAlternatingRowColors(true);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->setContextMenuPolicy(Qt::CustomContextMenu);
        list->setSortingEnabled(true);
        list->sortByColumn(-1, Qt::AscendingOrder); // as they came
        const int widths[] = {250, 180, 130, 90, 60, 70, 60};
        for (int i = 0; i < int(std::size(widths)); ++i) list->setColumnWidth(i, widths[i]);
        connect(list, &QTreeWidget::itemActivated, this, &RadioWindow::play);
        connect(list, &QWidget::customContextMenuRequested, this, [this, list](const QPoint& at) { menu(list, at); });
        connect(list, &QTreeWidget::itemSelectionChanged, this, [this] { ready(); });
    }
    auto* source = new QLabel("<a href=\"https://www.radio-browser.info\">Powered by radio-browser</a>");
    source->setOpenExternalLinks(true);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(note_, 1);
    bottom->addWidget(source);
    for (auto* b : {remove_, add_, play_}) { b->setAutoDefault(false); b->setEnabled(false); bottom->addWidget(b); }
    remove_->hide();
    auto* all = new QVBoxLayout(this);
    all->addWidget(tabs_, 1);
    all->addLayout(bottom);

    connect(play_, &QPushButton::clicked, this, &RadioWindow::play);
    connect(add_, &QPushButton::clicked, this, &RadioWindow::addToPlaylist);
    connect(remove_, &QPushButton::clicked, this, &RadioWindow::forget);
    connect(new QShortcut(QKeySequence::Delete, known_, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this, &RadioWindow::forget);
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int i) { remove_->setVisible(i == 1); ready(); });
    typed_.setSingleShot(true);
    typed_.setInterval(600); // the server need not hear of every letter
    connect(&typed_, &QTimer::timeout, this, &RadioWindow::search);
    connect(words_, &QLineEdit::textEdited, &typed_, qOverload<>(&QTimer::start));
    connect(words_, &QLineEdit::textChanged, this, [this](const QString& t) { if (t.isEmpty()) typed_.start(); }); // by the button, too
    connect(words_, &QLineEdit::returnPressed, this, &RadioWindow::search);
    connect(field_, &QComboBox::activated, this, &RadioWindow::search);
    show(known_, known());
    words_->setFocus();
    search();
}
RadioWindow::~RadioWindow() { if (stop_) *stop_ = true; }

void RadioWindow::search() {
    typed_.stop();
    if (stop_) *stop_ = true;
    stop_ = std::make_shared<std::atomic<bool>>(false);
    const QString words = words_->text().simplified(), query = stationQuery(field_->currentData().toString(), words);
    note_->setText("Searching...");
    QElapsedTimer clock;
    clock.start();
    c_->fetch(servers(c_), query, stop_, [self = QPointer(this), c = c_, stop = stop_, words, clock](const QByteArray& text, const QString& problem) {
        if (*stop || !self) return;
        std::vector<Station> stations;
        QString why = problem;
        if (why.isEmpty()) try { stations = readStations(text); } catch (const std::exception& e) { why = qt(e.what()); }
        if (!why.isEmpty()) {
            c->log("Internet radio: " + why);
            self->note_->setText("The list of stations cannot be reached: " + withoutSecrets(why));
            self->note_->setToolTip(self->note_->text().toHtmlEscaped());
            return;
        }
        c->log(QString("Internet radio: %1 stations after %2 s").arg(stations.size()).arg(double(clock.elapsed()) / 1000, 0, 'f', 1));
        self->show(self->found_, stations);
        self->note_->setToolTip({});
        self->note_->setText(stations.empty() ? "Nothing found" : words.isEmpty() ? QString("The %1 most popular stations").arg(stations.size())
            : int(stations.size()) >= kMost ? QString("The first %1 stations").arg(stations.size()) : QString("%1 stations").arg(stations.size()));
    });
}

void RadioWindow::show(QTreeWidget* list, const std::vector<Station>& stations) {
    list->clear();
    QList<QTreeWidgetItem*> rows;
    for (auto& s : stations) rows.append(new Row(s));
    list->setSortingEnabled(false); // Qt turns equal ones round otherwise
    list->addTopLevelItems(rows);
    list->setSortingEnabled(true);
    list->scrollToTop();
}

void RadioWindow::ready() { // not chosen(), as this is also called while rows are going away
    const bool any = !(tabs_->currentIndex() ? known_ : found_)->selectedItems().isEmpty();
    for (auto* b : {play_, add_, remove_}) b->setEnabled(any);
}
std::vector<Station> RadioWindow::chosen() const {
    std::vector<Station> out;
    const auto* list = tabs_->currentIndex() ? known_ : found_;
    for (int i = 0; i < list->topLevelItemCount(); ++i) if (auto* r = static_cast<Row*>(list->topLevelItem(i)); r->isSelected()) out.push_back(r->station);
    return out;
}

void RadioWindow::play() {
    const auto stations = chosen();
    if (stations.empty()) return;
    // In a playlist of their own, so that what is being put together elsewhere stays as it is
    auto& lists = c_->lists();
    uint64_t list = 0;
    for (auto& p : lists.all()) if (p.name == kList && p.query.empty()) list = p.id;
    if (!list) list = lists.create(kList);
    const auto at = [&] { const auto& items = lists.find(list)->items; return size_t(std::find_if(items.begin(), items.end(), [&](auto& i) { return i.track->path == std8(stations[0].address); }) - items.begin()); };
    for (auto& s : stations) {
        const auto& items = lists.find(list)->items;
        if (std::none_of(items.begin(), items.end(), [&](auto& i) { return i.track->path == std8(s.address); })) lists.insert(list, SIZE_MAX, {toTrack(s)});
    }
    c_->edited();
    c_->setActive(list);
    c_->playItem(list, at());
    remember(stations);
    // The list asks to be told which stations are played, as it sorts them by that
    if (!stations[0].id.isEmpty()) c_->fetch(servers(c_), "/json/url/" + QString::fromLatin1(QUrl::toPercentEncoding(stations[0].id)), std::make_shared<std::atomic<bool>>(false), [](auto&, auto&) {});
}
void RadioWindow::addToPlaylist() {
    const auto stations = chosen();
    std::vector<core::TrackRef> tracks;
    for (auto& s : stations) tracks.push_back(toTrack(s));
    if (tracks.empty()) return;
    if (!c_->lists().insert(c_->active(), SIZE_MAX, tracks)) { note_->setText("This playlist fills itself and cannot be changed"); return; }
    c_->edited();
    remember(stations);
    note_->setText(QString("Added to \"%1\"").arg(qt(c_->lists().find(c_->active())->name)));
}

std::vector<Station> RadioWindow::known() const {
    try { return readStations(c_->settings().value("radio/known", QByteArray("[]")).toByteArray()); } catch (const std::exception&) { return {}; }
}
void RadioWindow::setKnown(const std::vector<Station>& stations) {
    QJsonArray all;
    for (auto& s : stations) if (all.size() < kMost) all.append(toJson(s));
    c_->settings().setValue("radio/known", QJsonDocument(all).toJson(QJsonDocument::Compact));
}
void RadioWindow::remember(const std::vector<Station>& stations) { // the newest first
    auto now = stations;
    for (auto& k : known()) if (std::none_of(stations.begin(), stations.end(), [&](auto& s) { return s.address == k.address; })) now.push_back(k);
    setKnown(now);
    if (tabs_->currentIndex() == 0) show(known_, now); // not under the mouse
}
void RadioWindow::forget() {
    if (tabs_->currentIndex() != 1) return;
    const auto gone = chosen();
    auto left = known();
    std::erase_if(left, [&](auto& k) { return std::any_of(gone.begin(), gone.end(), [&](auto& s) { return s.address == k.address; }); });
    setKnown(left);
    const auto rows = known_->selectedItems();
    known_->clearSelection();
    qDeleteAll(rows);
}

void RadioWindow::menu(QTreeWidget* list, const QPoint& at) {
    const auto stations = chosen();
    if (stations.empty()) return;
    QMenu m;
    m.addAction("Play", this, &RadioWindow::play);
    m.addAction("Add to playlist", this, &RadioWindow::addToPlaylist);
    m.addSeparator();
    m.addAction("Copy address", this, [stations] {
        QStringList l;
        for (auto& s : stations) l.append(s.address);
        QApplication::clipboard()->setText(l.join('\n'));
    });
    m.addAction("Open website", this, [&] { QDesktopServices::openUrl(QUrl(stations[0].homepage)); })->setEnabled(stations.size() == 1 && !stations[0].homepage.isEmpty());
    if (list == known_) { m.addSeparator(); m.addAction("Remove", this, &RadioWindow::forget); }
    m.exec(list->viewport()->mapToGlobal(at));
}

} // namespace lv::ui
