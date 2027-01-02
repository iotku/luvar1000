#include "theme.h"
#include "layout.h"
#include "look.h"
#include "playlist_view.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <stdexcept>

namespace lv::ui {

namespace {
QJsonObject object(const QMap<QString, QString>& texts) {
    QJsonObject o;
    for (auto i = texts.begin(); i != texts.end(); ++i) o[i.key()] = i.value();
    return o;
}
template <size_t N> QMap<QString, QString> texts(const QJsonValue& v, const LookPart (&known)[N], const QString& start = "") {
    QMap<QString, QString> out;
    for (auto& part : known) if (const QString s = v[start + part.name].toString(); !s.isEmpty()) out[start + part.name] = s;
    return out;
}
} // namespace

QJsonObject playlistPart(Controller* c) {
    QJsonArray columns;
    for (auto& x : loadColumns(c->settings())) {
        QJsonObject o{{"title", x.title}, {"pattern", x.format}, {"width", x.width}};
        if (x.right || x.centre) o["align"] = x.right ? "right" : "centre";
        if (!x.sort.isEmpty()) o["sort"] = x.sort;
        if (!x.style.isEmpty()) o["style"] = x.style;
        if (!x.lists.isEmpty()) o["playlists"] = x.lists;
        if (x.except) o["except"] = true;
        if (x.pinned) o["pinned"] = true;
        columns.append(o);
    }
    return {{"columns", columns}, {"grouping", c->settings().value("playlist_group").toString()}, {"style", c->settings().value("playlist_style").toString()}, {"fit", c->settings().value("playlist_fit", false).toBool()}};
}
void applyPlaylistPart(Controller* c, const QJsonObject& part) {
    std::vector<Column> columns;
    for (const QJsonValue v : part["columns"].toArray())
        columns.push_back({v["title"].toString(), v["pattern"].toString(), std::clamp(v["width"].toInt(100), 20, 5000), v["align"] == "right", v["align"] == "centre", v["sort"].toString(), v["style"].toString(), v["playlists"].toString(), v["except"].toBool(), v["pinned"].toBool()});
    if (columns.empty()) columns = defaultColumns();
    const QString style = part["style"].toString();
    if (style.isEmpty()) c->settings().remove("playlist_style"); else c->settings().setValue("playlist_style", style);
    if (part["fit"].isBool()) c->settings().setValue("playlist_fit", part["fit"].toBool()); // files of older versions do not say
    setPlaylistStyle(c, columns, part["grouping"].toString());
}

QByteArray writeTheme(Controller* c, const LayoutView* layout) {
    const Look look = loadLook(c->settings());
    return QJsonDocument(QJsonObject{{"version", 1}, {"layout", layout->layout()}, {"toolbar", layout->toolbar.now ? layout->toolbar.now() : QJsonObject{}},
                                     {"look", QJsonObject{{"theme", look.theme}, {"colours", object(look.colours)}, {"fonts", object(look.fonts)}}},
                                     {"playlist", playlistPart(c)}}).toJson();
}
QJsonObject readTheme(const QByteArray& text) {
    const QJsonObject o = QJsonDocument::fromJson(text).object();
    QJsonObject out;
    for (auto& part : kThemeParts) if (!o[part.key].toObject().isEmpty()) out[part.key] = o[part.key];
    if (out.isEmpty()) throw std::runtime_error("this is not a theme or layout file");
    if (o["version"].toInt() != 1) throw std::runtime_error("this theme is from a newer version of the program");
    if (out.contains("layout")) out["layout"] = readLayout(text); // checked
    return out;
}
void applyTheme(Controller* c, LayoutView* layout, const QJsonObject& parts) {
    if (parts.contains("layout") || parts.contains("toolbar") || parts.contains("playlist"))
        layout->setLayout(parts.contains("layout") ? parts["layout"].toObject() : layout->layout(), parts["toolbar"].toObject(), parts["playlist"].toObject());
    if (parts.contains("look")) {
        const auto o = parts["look"];
        const QString theme = o["theme"].toString();
        QMap<QString, QString> colours = texts(o["colours"], kColours), fonts = texts(o["fonts"], kFonts);
        fonts.insert(texts(o["fonts"], kPanelFonts));
        for (auto& panel : kLookPanels) colours.insert(texts(o["colours"], kColours, QString(panel.name) + '/'));
        const Look look{theme == "dark" || theme == "light" ? theme : "", colours, fonts};
        saveLook(c->settings(), look);
        applyLook(look);
    }
}

ThemeDialog::ThemeDialog(Controller* c, LayoutView* layout, const QJsonObject& theme, QWidget* parent) : QDialog(parent) {
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName("theme_parts");
    setWindowTitle("Import theme");
    auto* in = new QVBoxLayout(this);
    in->addWidget(new QLabel("What to use of it, in place of what there is now:"));
    std::vector<QCheckBox*> boxes;
    for (auto& part : kThemeParts) {
        auto* b = new QCheckBox(part.title);
        b->setObjectName(part.key);
        b->setEnabled(theme.contains(part.key));
        b->setChecked(theme.contains(part.key));
        in->addWidget(b);
        boxes.push_back(b);
    }
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    const auto usable = [=] { buttons->button(QDialogButtonBox::Ok)->setEnabled(std::any_of(boxes.begin(), boxes.end(), [](auto* b) { return b->isChecked(); })); };
    for (auto* b : boxes) connect(b, &QCheckBox::toggled, buttons, usable);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [=, this] {
        QJsonObject chosen;
        for (auto* b : boxes) if (b->isChecked()) chosen[b->objectName()] = theme[b->objectName()];
        applyTheme(c, layout, chosen);
        accept();
    });
    in->addStretch();
    in->addWidget(buttons);
}

void importTheme(Controller* c, LayoutView* layout, QWidget* parent) {
    const QString path = QFileDialog::getOpenFileName(parent, "Import theme", {}, "Themes and layouts (*.json)");
    if (path.isEmpty()) return;
    QFile f(path);
    try {
        if (!f.open(QIODevice::ReadOnly)) throw std::runtime_error(std8(f.errorString()));
        (new ThemeDialog(c, layout, readTheme(f.readAll()), parent))->open();
    } catch (const std::exception& e) { QMessageBox::warning(parent, "Import theme", qt(e.what())); }
}
void exportTheme(Controller* c, const LayoutView* layout, QWidget* parent) {
    const QString path = QFileDialog::getSaveFileName(parent, "Export theme", "theme.json", "Themes (*.json)");
    if (path.isEmpty()) return;
    QSaveFile f(path); // replaces an old one only when complete
    if (!f.open(QIODevice::WriteOnly) || f.write(writeTheme(c, layout)) < 0 || !f.commit()) QMessageBox::warning(parent, "Export theme", f.errorString());
}

} // namespace lv::ui
