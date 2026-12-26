#include "file_pictures.h"
#include "audio/source.h"

#include <QBuffer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImageReader>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace lv::ui {

QString pictureName(int type) {
    static const char* names[] = {"Other", "Icon", "Other icon", "Front cover", "Back cover", "Leaflet page", "Disc", "Lead artist", "Artist", "Conductor", "Band", "Composer", "Lyricist",
        "Recording location", "During recording", "During performance", "Screen capture", "A bright coloured fish", "Illustration", "Band logo", "Publisher logo"};
    return type >= 0 && type < int(std::size(names)) ? names[type] : names[0];
}

static QByteArray view(const std::string& s) { return QByteArray::fromRawData(s.data(), qsizetype(s.size())); }

PictureBytes loadPicture(const QString& file, QString& problem) {
    const QString name = QFileInfo(file).fileName();
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) { problem = name + ": " + f.errorString(); return nullptr; }
    if (f.size() > 16'000'000) { problem = name + " is larger than 16 MB, which does not fit into tags."; return nullptr; }
    QByteArray bytes = f.readAll();
    QBuffer b(&bytes);
    if (!QImageReader(&b).canRead()) { problem = name + " is not a picture that this program can show."; return nullptr; }
    return std::make_shared<const std::string>(bytes.toStdString());
}
PictureBytes askForPicture(const std::vector<core::TrackRef>& tracks, QWidget* parent) {
    const auto local = std::find_if(tracks.begin(), tracks.end(), [](auto& t) { return !audio::isAddress(t->path); });
    const QString file = QFileDialog::getOpenFileName(parent, "Choose a picture", local == tracks.end() ? QString() : QFileInfo(QFile::decodeName((*local)->path.str().c_str())).path(), "Pictures (*.jpg *.jpeg *.png *.gif *.bmp *.webp);;All files (*)");
    if (file.isEmpty()) return nullptr;
    QString problem;
    auto bytes = loadPicture(file, problem);
    if (!bytes) QMessageBox::warning(parent, "Choose a picture", problem);
    return bytes;
}

PicturesPage::PicturesPage(const std::vector<core::TrackRef>& tracks, QWidget* parent)
    : QWidget(parent), tracks_(tracks), list_(new QTreeWidget), add_(new QPushButton("Add")), replace_(new QPushButton("Replace...")), remove_(new QPushButton("Remove")), save_(new QPushButton("Save as...")) {
    setObjectName("pictures_page");
    std::set<std::string> known;
    for (auto& t : tracks_) if (!audio::isAddress(t->path) && known.insert(t->path).second) files_.push_back(t->path);
    list_->setObjectName("pictures");
    list_->setHeaderLabels({"Picture", "Details"});
    list_->setRootIsDecorated(false);
    list_->setIconSize({96, 96});
    list_->setColumnWidth(0, 230);
    list_->setWordWrap(true);
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        QMenu menu;
        fillMenu(&menu);
        menu.exec(list_->viewport()->mapToGlobal(at));
    });
    auto* kinds = new QMenu(add_);
    add_->setMenu(kinds);
    connect(kinds, &QMenu::aboutToShow, this, [this, kinds] {
        kinds->clear();
        for (const int type : kPictureTypes) kinds->addAction(pictureName(type) + "...", this, [this, type] { if (const auto b = askForPicture(tracks_, this)) set(type, b); });
    });
    const auto ask = [this] { if (const int type = chosen(); type >= 0) if (const auto b = askForPicture(tracks_, this)) set(type, b); };
    connect(replace_, &QPushButton::clicked, this, ask);
    connect(remove_, &QPushButton::clicked, this, [this] { if (const int type = chosen(); type >= 0) set(type, nullptr); });
    connect(save_, &QPushButton::clicked, this, &PicturesPage::save);
    connect(list_, &QTreeWidget::itemDoubleClicked, this, ask);
    connect(list_, &QTreeWidget::itemSelectionChanged, this, [this] { for (auto* b : {replace_, remove_, save_}) b->setEnabled(loaded_ && chosen() >= 0); });
    auto* row = new QHBoxLayout;
    for (auto* b : {add_, replace_, remove_, save_}) { b->setAutoDefault(false); b->setEnabled(false); row->addWidget(b); }
    row->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(list_);
    layout->addLayout(row);
}

PicturesPage::Look PicturesPage::lookAt(const std::string& bytes) {
    QByteArray data = view(bytes);
    QBuffer b(&data);
    QImageReader r(&b);
    const QString kind = QString::fromLatin1(r.format()).toUpper(), size = QLocale().formattedDataSize(qint64(bytes.size()));
    const QImage i = r.read();
    if (i.isNull()) return {{}, "Cannot be shown, " + size};
    return {i.scaled(192, 192, Qt::KeepAspectRatio, Qt::SmoothTransformation), QString("%1 × %2, %3, %4").arg(i.width()).arg(i.height()).arg(kind, size)};
}

void PicturesPage::showEvent(QShowEvent*) { // only now, as it reads the files
    if (std::exchange(begun_, true)) return;
    show();
    pool_.start([this] {
        std::vector<Entry> found;
        for (auto& f : files_) {
            if (gone_) return;
            std::vector<library::PictureData> all;
            try { all = library::readPictures(f); } catch (const std::exception&) {} // said when it is changed
            std::set<int> here;
            for (auto& p : all) {
                auto e = std::find_if(found.begin(), found.end(), [&](auto& x) { return x.type == p.type; });
                if (e == found.end()) e = found.insert(e, {p.type, std::make_shared<const std::string>(std::move(p.bytes)), {}, 0, false, false});
                else if (here.count(p.type)) { e->more = true; continue; }
                else e->differs |= *e->bytes != p.bytes;
                here.insert(p.type);
                ++e->files;
            }
        }
        for (auto& e : found) e.look = lookAt(*e.bytes);
        QMetaObject::invokeMethod(this, [this, found = std::move(found)] { found_ = found; loaded_ = true; show(); });
    });
}

void PicturesPage::show() {
    const int before = chosen();
    list_->clear();
    std::vector<std::pair<const Entry*, const Entry*>> rows; // what is there, and what becomes of it
    for (auto& e : found_) {
        const auto c = std::find_if(changes_.begin(), changes_.end(), [&](auto& x) { return library::sameType(x.first, e.type); });
        rows.push_back({&e, c == changes_.end() ? nullptr : &c->second});
    }
    for (auto& [type, e] : changes_) if (std::none_of(found_.begin(), found_.end(), [&, t = type](auto& f) { return library::sameType(t, f.type); })) rows.push_back({nullptr, &e});
    for (auto& [old, change] : rows) {
        const Entry& e = change && change->bytes ? *change : *old;
        QStringList about{e.look.about};
        if (change) about.append(!change->bytes ? "Will be removed" : old ? "Will replace the one there" : "Will be added");
        else {
            if (e.differs) about.append("Differs between the files; this is the first");
            if (e.files < files_.size()) about.append(QString("In %1 of %2 files").arg(e.files).arg(files_.size()));
            if (e.more) about.append("There are more of this kind");
        }
        auto* i = new QTreeWidgetItem(list_, {pictureName(e.type), about.join('\n')});
        i->setData(0, Qt::UserRole, e.type);
        QPixmap p = QPixmap::fromImage(e.look.small);
        p.setDevicePixelRatio(2);
        i->setIcon(0, p);
        QFont font = list_->font();
        font.setBold(change); // not written yet
        font.setStrikeOut(change && !change->bytes);
        i->setFont(0, font);
        i->setTextAlignment(1, Qt::AlignVCenter);
        if (e.type == before) list_->setCurrentItem(i);
    }
    if (rows.empty()) {
        auto* i = new QTreeWidgetItem(list_, {files_.empty() ? "These are not files" : loaded_ ? "No pictures" : "Reading..."});
        i->setFlags(Qt::NoItemFlags);
    }
    add_->setEnabled(loaded_ && !files_.empty());
    for (auto* b : {replace_, remove_, save_}) b->setEnabled(loaded_ && chosen() >= 0);
}
int PicturesPage::chosen() const {
    const auto items = list_->selectedItems();
    return items.isEmpty() || !items[0]->data(0, Qt::UserRole).isValid() ? -1 : items[0]->data(0, Qt::UserRole).toInt();
}

void PicturesPage::set(int type, PictureBytes bytes) {
    std::erase_if(changes_, [&](auto& c) { return library::sameType(c.first, type); });
    if (bytes || std::any_of(found_.begin(), found_.end(), [&](auto& e) { return library::sameType(e.type, type); }))
        changes_[type] = {type, bytes, bytes ? lookAt(*bytes) : Look{}, files_.size(), false, false};
    show();
}
std::vector<library::PictureChange> PicturesPage::take() {
    std::vector<library::PictureChange> out;
    for (auto& [type, e] : changes_) {
        out.push_back({type, e.bytes});
        std::erase_if(found_, [&, t = type](auto& f) { return library::sameType(f.type, t); });
        if (e.bytes) found_.push_back(e);
    }
    changes_.clear();
    if (!out.empty()) show();
    return out;
}

void PicturesPage::fillMenu(QMenu* menu) {
    for (auto* b : {replace_, remove_, save_}) menu->addAction(b->text(), b, &QPushButton::click)->setEnabled(b->isEnabled());
    menu->addSeparator();
    auto* add = menu->addMenu("Add");
    for (const int type : kPictureTypes) add->addAction(pictureName(type) + "...", this, [this, type] { if (const auto b = askForPicture(tracks_, this)) set(type, b); });
    add->setEnabled(add_->isEnabled());
    auto* discard = menu->addAction("Discard changes", this, [this] { changes_.clear(); show(); });
    discard->setEnabled(!changes_.empty());
}

void PicturesPage::save() {
    const int type = chosen();
    PictureBytes bytes;
    for (auto& e : found_) if (e.type == type) bytes = e.bytes;
    for (auto& [t, e] : changes_) if (t == type && e.bytes) bytes = e.bytes;
    if (!bytes) return;
    QByteArray data = view(*bytes);
    QBuffer b(&data);
    QString kind = QString::fromLatin1(QImageReader(&b).format());
    if (kind == "jpeg" || kind.isEmpty()) kind = "jpg";
    const QString folder = QFileInfo(QFile::decodeName(files_[0].c_str())).path(), name = QFileDialog::getSaveFileName(this, "Save picture", folder + "/" + (type == library::kFront ? QString("cover") : pictureName(type).toLower()) + "." + kind);
    if (name.isEmpty()) return;
    QSaveFile f(name);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) QMessageBox::warning(this, "Save picture", f.errorString());
}

} // namespace lv::ui
