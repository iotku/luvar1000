#include "value.h"

#include <QLocale>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace lv::ui::script {

static QString numberText(double n) {
    if (std::isnan(n)) return "NaN";
    if (std::isinf(n)) return n > 0 ? "Infinity" : "-Infinity";
    return n == std::floor(n) && std::abs(n) < 1e15 ? QString::number(qint64(n)) : QString::number(n, 'g', QLocale::FloatingPointShortest);
}

QString toText(const Value& v) {
    if (v.get<std::monostate>()) return "undefined";
    if (v.get<Value::Null>()) return "null";
    if (const auto* b = v.get<bool>()) return *b ? "true" : "false";
    if (const auto* n = v.get<double>()) return numberText(*n);
    if (const auto* s = v.get<QString>()) return *s;
    if (const auto* l = v.get<List>()) {
        QStringList parts;
        for (auto& i : *l) parts.append(i.missing() ? QString() : toText(i));
        return parts.join(',');
    }
    if (const auto* m = v.get<Map>()) {
        QStringList parts;
        for (auto& [name, value] : *m) parts.append(name + ": " + toText(value));
        return "{" + parts.join(", ") + "}";
    }
    if (const auto* o = v.get<Object>()) return QString("[object %1]").arg((*o)->kind());
    return "[function]";
}

Error Args::wrong(size_t i, const char* wanted) const {
    const Value& v = (*this)[i];
    const auto* o = v.get<Object>();
    const QString is = i >= list_.size() || v.get<std::monostate>() ? "missing" : v.missing() ? "null" : o ? QString((*o)->kind()) : v.get<Map>() ? "an object" : v.get<Function>() ? "a function" : "\"" + toText(v).left(40) + "\"";
    return Error(QString("argument %1 has to be %2 %3, but is %4").arg(i + 1).arg(wanted[0] == 'a' ? "an" : "a", wanted, is));
}
double Args::number(size_t i) const {
    const Value& v = (*this)[i];
    if (const auto* n = v.get<double>()) return *n;
    if (const auto* b = v.get<bool>()) return *b;
    if (v.get<Value::Null>()) return 0;
    if (const auto* s = v.get<QString>()) {
        bool ok = false;
        const double n = s->trimmed().toDouble(&ok);
        if (ok || s->trimmed().isEmpty()) return n;
    }
    throw wrong(i, "number");
}
int Args::whole(size_t i) const {
    const double n = number(i);
    return std::isnan(n) ? 0 : int(std::clamp(std::trunc(n), -2147483648.0, 2147483647.0));
}
bool Args::flag(size_t i, bool otherwise) const {
    const Value& v = (*this)[i];
    if (v.get<std::monostate>()) return otherwise;
    if (const auto* b = v.get<bool>()) return *b;
    if (const auto* n = v.get<double>()) return *n != 0 && !std::isnan(*n);
    if (const auto* s = v.get<QString>()) return !s->isEmpty();
    return !v.missing();
}
QString Args::text(size_t i) const {
    const Value& v = (*this)[i];
    if (v.get<std::monostate>() || v.get<Object>() || v.get<Map>() || v.get<Function>()) throw wrong(i, "text");
    return toText(v);
}
const List& Args::list(size_t i) const {
    if (const auto* l = (*this)[i].get<List>()) return *l;
    throw wrong(i, "array");
}
Function Args::function(size_t i) const {
    if (const auto* f = (*this)[i].get<Function>()) return *f;
    throw wrong(i, "function");
}

} // namespace lv::ui::script
