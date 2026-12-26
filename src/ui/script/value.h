// What passes between a script and the player: plain values, and objects of either side. Needs no engine.
#pragma once
#include <QString>

#include <memory>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

namespace lv::ui::script {

struct Error : std::runtime_error { // what the script did wrong, or was refused. It can catch this
    explicit Error(const QString& text) : std::runtime_error(text.toStdString()) {}
    QString text() const { return QString::fromUtf8(what()); }
};

class HostObject { // of ours, held by a script
public:
    virtual ~HostObject() = default;
    virtual const char* kind() const = 0; // what scripts call it, such as "GdiFont"
};
using Object = std::shared_ptr<HostObject>;

struct ScriptFunction { virtual ~ScriptFunction() = default; }; // of the script, held by us. The engine makes these
using Function = std::shared_ptr<ScriptFunction>;

struct Value;
using List = std::vector<Value>;
using Map = std::vector<std::pair<QString, Value>>; // in the script's order

struct Value {
    using Null = std::nullptr_t;
    std::variant<std::monostate, Null, bool, double, QString, List, Map, Object, Function> is; // monostate: undefined

    Value() = default;
    Value(Null) : is(nullptr) {}
    Value(bool b) : is(b) {}
    template <class N> requires(std::is_arithmetic_v<N> && !std::is_same_v<N, bool>) Value(N n) : is(double(n)) {}
    Value(QString s) : is(std::move(s)) {}
    Value(const char* s) : is(QString::fromUtf8(s)) {}
    Value(List l) : is(std::move(l)) {}
    Value(Map m) : is(std::move(m)) {}
    Value(Function f) : is(std::move(f)) {}
    template <class T> requires std::is_base_of_v<HostObject, T> Value(std::shared_ptr<T> o) { if (o) is = Object(std::move(o)); else is = nullptr; } // null for none

    bool missing() const { return is.index() < 2; } // undefined or null
    template <class T> const T* get() const { return std::get_if<T>(&is); }
    template <class T> T* object() const { const auto* o = get<Object>(); return o ? dynamic_cast<T*>(o->get()) : nullptr; }
};

// Text as JavaScript would write it
QString toText(const Value& v);

// The arguments of a call. Those that are missing or of another kind are the script's mistake
class Args {
public:
    Args(const List& list) : list_(list) {}
    size_t size() const { return list_.size(); }
    const Value& operator[](size_t i) const { static const Value none; return i < list_.size() ? list_[i] : none; }
    bool has(size_t i) const { return !(*this)[i].missing(); }
    double number(size_t i) const;
    double number(size_t i, double otherwise) const { return has(i) ? number(i) : otherwise; }
    int whole(size_t i) const;      // cut off, and within what an int holds
    int whole(size_t i, int otherwise) const { return has(i) ? whole(i) : otherwise; }
    bool flag(size_t i, bool otherwise = false) const;
    QString text(size_t i) const;
    QString text(size_t i, const QString& otherwise) const { return has(i) ? text(i) : otherwise; }
    const List& list(size_t i) const;
    Function function(size_t i) const;
    template <class T> std::shared_ptr<T> object(size_t i) const {
        const auto* o = (*this)[i].get<Object>();
        auto t = o ? std::dynamic_pointer_cast<T>(*o) : nullptr;
        if (!t) throw wrong(i, T::kKind);
        return t;
    }

private:
    Error wrong(size_t i, const char* wanted) const;
    const List& list_;
};

} // namespace lv::ui::script
