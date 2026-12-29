// QuickJS as the engine. Compiled only where its development files are installed.
#include "engine.h"

extern "C" {
#include <quickjs.h>
}

#include <map>
#include <set>
#include <utility>

namespace lv::ui::script {

namespace {

class QuickJs;

struct Held : ScriptFunction { // stays usable, though without effect, once the engine is gone
    Held(QuickJs* e, JSValue f) : engine(e), function(f) {}
    ~Held() override;
    QuickJs* engine;
    JSValue function;
};
struct Kind { QuickJs* engine; JSValue prototype; };

class QuickJs : public Engine {
public:
    explicit QuickJs(const Limits& limits) : runtime_(JS_NewRuntime()) {
        if (!runtime_) throw Error("there is not enough memory for JavaScript");
        JS_SetMemoryLimit(runtime_, limits.memory);
        JS_SetMaxStackSize(runtime_, limits.stack);
        JS_SetInterruptHandler(runtime_, [](JSRuntime*, void* self) { return int(static_cast<QuickJs*>(self)->clock().over()); }, this);
        JS_SetHostPromiseRejectionTracker(runtime_, [](JSContext* c, JSValueConst promise, JSValueConst reason, auto handled, void* self) { static_cast<QuickJs*>(self)->rejected(c, promise, reason, handled); }, this);
        static JSClassID id = 0; // the same for all, as they run in one thread
        JS_NewClassID(&id);
        class_ = id;
        static const JSClassDef held{"HostObject", [](JSRuntime*, JSValue v) { delete static_cast<Object*>(JS_GetOpaque(v, id)); }, nullptr, nullptr, nullptr};
        JS_NewClass(runtime_, class_, &held);
        if (!(context_ = JS_NewContext(runtime_))) { JS_FreeRuntime(runtime_); throw Error("there is not enough memory for JavaScript"); }
        JS_SetContextOpaque(context_, this);
    }
    ~QuickJs() override {
        std::vector<JSValue> held; // freeing one can end others
        for (auto* f : functions_) { held.push_back(f->function); f->engine = nullptr; }
        functions_.clear();
        for (auto& f : held) JS_FreeValue(context_, f);
        for (auto& [name, prototype] : prototypes_) JS_FreeValue(context_, prototype);
        letGo();
        JS_FreeContext(context_);
        JS_FreeRuntime(runtime_);
    }
    const char* name() const override { return "QuickJS"; }

    void define(const std::vector<Member>& members) override {
        members_ = members;
        const JSValue global = JS_GetGlobalObject(context_);
        std::map<std::pair<QByteArray, QByteArray>, std::pair<JSValue, JSValue>> properties;
        for (size_t i = 0; i < members_.size(); ++i) {
            const auto& m = members_[i];
            JSValue number = JS_NewInt32(context_, int(i));
            const JSValue f = JS_NewCFunctionData(context_, &QuickJs::enter, 0, 0, 1, &number);
            if (m.type == Member::Method) { JS_SetPropertyStr(context_, owner(global, m.owner), m.name.constData(), f); continue; }
            auto& p = properties.try_emplace({m.owner, m.name}, JS_UNDEFINED, JS_UNDEFINED).first->second;
            (m.type == Member::Get ? p.first : p.second) = f;
        }
        for (auto& [name, p] : properties) {
            const JSAtom atom = JS_NewAtom(context_, name.second.constData());
            JS_DefinePropertyGetSet(context_, owner(global, name.first), atom, p.first, p.second, JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE); // takes both
            JS_FreeAtom(context_, atom);
        }
        JS_SetPropertyStr(context_, global, "__prototype", JS_NewCFunctionData(context_, [](JSContext* c, JSValueConst, int argc, JSValueConst* argv, int, JSValue*) {
            auto* self = static_cast<QuickJs*>(JS_GetContextOpaque(c));
            const QString kind = argc ? self->text(argv[0]) : QString();
            return JS_DupValue(c, self->prototype(kind.toUtf8()));
        }, 1, 0, 0, nullptr));
        JS_FreeValue(context_, global);
    }

    Value run(const QString& source, const QString& file) override {
        const QByteArray s = source.toUtf8(); // ends with a zero, as the engine wants
        return finish(JS_Eval(context_, s.constData(), size_t(s.size()), file.toUtf8().constData(), JS_EVAL_TYPE_GLOBAL));
    }
    bool has(const QString& function) override {
        const JSValue f = global(function);
        const bool is = JS_IsFunction(context_, f);
        JS_FreeValue(context_, f);
        return is;
    }
    Value call(const QString& function, const List& args) override {
        const JSValue f = global(function);
        return invoke(f, args);
    }
    Value call(const Function& function, const List& args) override {
        const auto* held = dynamic_cast<Held*>(function.get());
        if (!held || held->engine != this) throw Error("this function belongs to another script");
        return invoke(JS_DupValue(context_, held->function), args);
    }
    size_t memory() override {
        JSMemoryUsage u;
        JS_ComputeMemoryUsage(runtime_, &u);
        return size_t(u.malloc_size);
    }
    void forget(Held* f) { functions_.erase(f); JS_FreeValue(context_, f->function); }

private:
    JSValueConst owner(JSValueConst global, const QByteArray& name) { // borrowed
        if (name.isEmpty()) return global;
        if (name[0] >= 'A' && name[0] <= 'Z') return prototype(name);
        JSValue o = JS_GetPropertyStr(context_, global, name.constData());
        if (!JS_IsObject(o)) JS_SetPropertyStr(context_, global, name.constData(), JS_DupValue(context_, o = JS_NewObject(context_)));
        JS_FreeValue(context_, o); // the global object has it
        return o;
    }
    JSValueConst prototype(const QByteArray& kind) {
        auto i = prototypes_.find(kind);
        if (i == prototypes_.end()) i = prototypes_.emplace(kind, JS_NewObject(context_)).first;
        return i->second;
    }
    JSValue global(const QString& name) {
        const JSValue all = JS_GetGlobalObject(context_), v = JS_GetPropertyStr(context_, all, name.toUtf8().constData());
        JS_FreeValue(context_, all);
        return v;
    }
    Value invoke(JSValue function, const List& args) { // takes the function
        std::vector<JSValue> in;
        for (auto& a : args) in.push_back(toScript(a));
        const JSValue out = JS_Call(context_, function, JS_UNDEFINED, int(in.size()), in.data());
        for (auto& v : in) JS_FreeValue(context_, v);
        JS_FreeValue(context_, function);
        return finish(out);
    }
    Value finish(JSValue v) { // takes it
        if (JS_IsException(v)) fail();
        Value out;
        try { out = fromScript(v); } catch (...) { JS_FreeValue(context_, v); throw; }
        JS_FreeValue(context_, v);
        JSContext* where = nullptr;
        for (int r; (r = JS_ExecutePendingJob(runtime_, &where)) != 0;) { // of promises, which may make more without an end
            if (r < 0) fail();
            if (clock().over()) throw Stopped("the script took too long and was stopped");
        }
        if (!rejections_.empty()) { // nobody caught it
            const JSValue reason = JS_DupValue(context_, rejections_.front().second);
            letGo();
            JS_Throw(context_, reason);
            fail();
        }
        return out;
    }
    void rejected(JSContext* c, JSValueConst promise, JSValueConst reason, bool handled) {
        if (!handled) return void(rejections_.emplace_back(JS_DupValue(c, promise), JS_DupValue(c, reason)));
        for (auto i = rejections_.begin(); i != rejections_.end(); ++i) if (JS_VALUE_GET_PTR(i->first) == JS_VALUE_GET_PTR(promise)) { // later, but in time
            JS_FreeValue(c, i->first);
            JS_FreeValue(c, i->second);
            rejections_.erase(i);
            return;
        }
    }
    void letGo() {
        for (auto& [promise, reason] : std::exchange(rejections_, {})) { JS_FreeValue(context_, promise); JS_FreeValue(context_, reason); }
    }
    [[noreturn]] void fail() {
        const bool late = clock().over();
        const JSValue e = JS_GetException(context_);
        QString what = text(e);
        if (JS_IsError(context_, e)) {
            const JSValue stack = JS_GetPropertyStr(context_, e, "stack");
            if (!JS_IsUndefined(stack) && !JS_IsException(stack)) what += "\n" + text(stack).trimmed();
            JS_FreeValue(context_, stack);
        }
        JS_FreeValue(context_, e);
        if (late) throw Stopped(why_.isEmpty() ? "the script took too long and was stopped" : why_);
        if (what.startsWith("InternalError: out of memory") || what == "null") throw Stopped("the script took too much memory and was stopped");
        throw Error(what);
    }
    QString text(JSValueConst v) {
        size_t n = 0;
        const char* s = JS_ToCStringLen(context_, &n, v);
        if (!s) { JS_FreeValue(context_, JS_GetException(context_)); return {}; }
        const QString out = QString::fromUtf8(s, qsizetype(n));
        JS_FreeCString(context_, s);
        return out;
    }

    static JSValue enter(JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int, JSValue* data) {
        auto* engine = static_cast<QuickJs*>(JS_GetContextOpaque(c));
        int number = 0;
        JS_ToInt32(c, &number, data[0]);
        QByteArray problem;
        bool stopped = false;
        try {
            const auto& m = engine->members_[size_t(number)];
            Object me; // holds it, as the call may drop the last reference
            if (!m.owner.isEmpty() && m.owner[0] >= 'A' && m.owner[0] <= 'Z') {
                const auto* o = static_cast<Object*>(JS_GetOpaque(self, engine->class_));
                if (!o || m.owner != (*o)->kind()) return JS_ThrowTypeError(c, "%s.%s: this is no %s", m.owner.constData(), m.name.constData(), m.owner.constData());
                me = *o;
            }
            List args;
            for (int i = 0; i < argc; ++i) args.push_back(engine->fromScript(argv[i]));
            try { return engine->toScript(m.call(me.get(), Args(args))); }
            catch (const Stopped& e) { stopped = true; problem = e.what(); }
            catch (const std::exception& e) { problem = (m.owner.isEmpty() ? QByteArray() : m.owner + ".") + m.name + ": " + e.what(); }
        } catch (const std::exception& e) { problem = e.what(); }
        if (stopped) { engine->why_ = QString::fromUtf8(problem); engine->clock().end(); } // cannot be caught, as the next look at the clock ends it
        return JS_ThrowInternalError(c, "%s", problem.constData());
    }

    JSValue toScript(const Value& v) {
        if (v.get<std::monostate>()) return JS_UNDEFINED;
        if (v.get<Value::Null>()) return JS_NULL;
        if (const auto* b = v.get<bool>()) return JS_NewBool(context_, *b);
        if (const auto* n = v.get<double>()) return JS_NewFloat64(context_, *n);
        if (const auto* s = v.get<QString>()) { const QByteArray u = s->toUtf8(); return JS_NewStringLen(context_, u.constData(), size_t(u.size())); }
        if (const auto* l = v.get<List>()) {
            const JSValue a = JS_NewArray(context_);
            for (size_t i = 0; i < l->size(); ++i) JS_SetPropertyUint32(context_, a, uint32_t(i), toScript((*l)[i]));
            return a;
        }
        if (const auto* m = v.get<Map>()) {
            const JSValue o = JS_NewObject(context_);
            for (auto& [name, value] : *m) JS_SetPropertyStr(context_, o, name.toUtf8().constData(), toScript(value));
            return o;
        }
        if (const auto* o = v.get<Object>()) {
            const JSValue js = JS_NewObjectProtoClass(context_, prototype((*o)->kind()), class_);
            if (!JS_IsException(js)) JS_SetOpaque(js, new Object(*o));
            return js;
        }
        if (const auto* f = v.get<Function>()) if (const auto* held = dynamic_cast<Held*>(f->get()); held && held->engine == this) return JS_DupValue(context_, held->function);
        return JS_UNDEFINED; // of another panel
    }
    Value fromScript(JSValueConst v, int depth = 0) {
        if (depth > 32) throw Error("an object is nested too deeply, or contains itself");
        if (JS_IsUndefined(v)) return {};
        if (JS_IsNull(v)) return nullptr;
        if (JS_IsBool(v)) return JS_ToBool(context_, v) > 0;
        if (JS_IsNumber(v)) { double n = 0; JS_ToFloat64(context_, &n, v); return n; }
        if (JS_IsString(v)) return text(v);
        if (!JS_IsObject(v)) return text(v);
        if (const auto* o = static_cast<Object*>(JS_GetOpaque(v, class_))) { Value out; out.is = *o; return out; }
        if (JS_IsFunction(context_, v)) {
            auto f = std::make_shared<Held>(this, JS_DupValue(context_, v));
            functions_.insert(f.get());
            return Function(std::move(f));
        }
        if (JS_IsArray(context_, v) > 0) {
            const JSValue length = JS_GetPropertyStr(context_, v, "length");
            double n = 0;
            JS_ToFloat64(context_, &n, length);
            JS_FreeValue(context_, length);
            if (!(n >= 0 && n <= 10'000'000)) throw Error("an array is too long"); // a Proxy may say anything
            List l;
            for (uint32_t i = 0; i < uint32_t(n); ++i) {
                if (i % 4096 == 4095 && clock().over()) throw Stopped("the script took too long and was stopped");
                l.push_back(taken(JS_GetPropertyUint32(context_, v, i), depth));
            }
            return l;
        }
        Map m;
        JSPropertyEnum* names = nullptr;
        uint32_t count = 0;
        if (JS_GetOwnPropertyNames(context_, &names, &count, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) { JS_FreeValue(context_, JS_GetException(context_)); return m; }
        std::exception_ptr problem;
        for (uint32_t i = 0; i < count; ++i) {
            if (!problem) try {
                const char* s = JS_AtomToCString(context_, names[i].atom);
                const QString name = QString::fromUtf8(s ? s : "");
                if (s) JS_FreeCString(context_, s);
                m.emplace_back(name, taken(JS_GetProperty(context_, v, names[i].atom), depth));
            } catch (...) { problem = std::current_exception(); }
            JS_FreeAtom(context_, names[i].atom);
        }
        js_free(context_, names);
        if (problem) std::rethrow_exception(problem);
        return m;
    }
    Value taken(JSValue v, int depth) {
        if (JS_IsException(v)) { JS_FreeValue(context_, JS_GetException(context_)); return {}; }
        struct Free { JSContext* c; JSValue v; ~Free() { JS_FreeValue(c, v); } } later{context_, v};
        return fromScript(v, depth + 1);
    }

    JSRuntime* runtime_;
    JSContext* context_ = nullptr;
    JSClassID class_ = 0;
    std::vector<Member> members_;
    std::map<QByteArray, JSValue> prototypes_;
    std::set<Held*> functions_;
    std::vector<std::pair<JSValue, JSValue>> rejections_; // promises and their reasons
    QString why_; // it was stopped, if not for the time
};

Held::~Held() { if (engine) engine->forget(this); }

} // namespace

std::unique_ptr<Engine> makeQuickJs(const Engine::Limits& limits) { return std::make_unique<QuickJs>(limits); }

} // namespace lv::ui::script
