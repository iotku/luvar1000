#include "interface.h"
#include "../layout.h"
#include "../playlist_view.h"

#include <QJsonArray>

namespace lv::ui::columns {

namespace {
constexpr const char* kKeys[] = {"layout", "columns", "playlist_group", "playlist_style", "playlist_cover", "playlist_cover_width", "playlist_cover_grows", "playlist_fit", "colours", "own_colours", "fonts", "window_title", "status_bar", "window/toolbars", "window/bar_widths", "window/buttons", "facets/columns", "album_list/view"};
constexpr char kStandard[] = "interfaces/default", kColumns[] = "interfaces/columns";
QString before(const QSettings& s) { return active(s) ? "interfaces/before_import" : "interfaces/default_before_import"; }

bool ours(const QString& key) { return std::any_of(std::begin(kKeys), std::end(kKeys), [&](const char* k) { return key == k || key.startsWith(QString(k) + '/'); }); }
void clear(QSettings& s) { for (auto& k : s.allKeys()) if (ours(k)) s.remove(k); }
void keep(QSettings& s, const QString& as) {
    s.remove(as);
    s.setValue(as + "/kept", true);
    for (auto& k : s.allKeys()) if (ours(k)) s.setValue(as + '/' + k, s.value(k));
}
bool bringBack(QSettings& s, const QString& from) {
    if (!s.value(from + "/kept").toBool()) return false;
    clear(s);
    const QString start = from + '/';
    for (auto& k : s.allKeys()) if (k.startsWith(start) && ours(k.mid(start.size()))) s.setValue(k.mid(start.size()), s.value(k));
    s.remove(from);
    return true;
}

QJsonObject firstLayout() {
    const auto panel = [](const char* type) { return QJsonObject{{"type", type}, {"caption", true}}; };
    const QJsonObject side{{"type", "vertical"}, {"sizes", QJsonArray{260, 150, 250}}, {"children", QJsonArray{panel("playlist_manager"), panel("item_details"), panel("artwork")}}};
    return {{"type", "horizontal"}, {"sizes", QJsonArray{250, 900}}, {"children", QJsonArray{side, QJsonObject{{"type", "playlist_tabs"}, {"children", QJsonArray{QJsonObject{{"type", "playlist"}}}}}}}};
}
} // namespace

bool active(const QSettings& s) { return s.value("interface").toString() == "columns"; }

void begin(QSettings& s) {
    for (auto* k : {"layout", "columns", "playlist_group", "playlist_style", "playlist_cover", "playlist_fit", "window/toolbars", "window/bar_widths", "window/buttons", "facets/columns"}) s.remove(k); // colours, fonts and texts are as they were
    s.setValue("layout", writeLayout(firstLayout()));
    s.setValue("playlist_group", "%album artist%\n['['%date%']' ]%album%" LV_DISC);
    saveColumns(s, {{"Cover", kCover, 130}, {"No.", "%tracknumber%", 45, true}, {"Title", "%title%", 330}, {"Artist", "%artist%", 220}, {"Codec", "%codec%", 60}, {"Duration", "[%length%]", 60, true}});
}

void switchTo(QSettings& s, bool columns) {
    if (active(s) == columns) return;
    keep(s, columns ? kStandard : kColumns);
    if (!bringBack(s, columns ? kColumns : kStandard) && columns) begin(s);
    s.setValue("interface", columns ? "columns" : "");
}

void keepForUndo(QSettings& s) { keep(s, before(s)); }
bool canUndo(const QSettings& s) { return s.value(before(s) + "/kept").toBool(); }
void undoImport(QSettings& s) { if (canUndo(s)) bringBack(s, before(s)); }

} // namespace lv::ui::columns
