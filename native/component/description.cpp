#include "description.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <stdexcept>

namespace description {

namespace {

constexpr size_t kLargest = 1 << 20;
constexpr int kDeepest = 50;

struct Stop { Problem problem; }; // what cannot be read on from

struct Token {
    enum Kind { End, Name, Number, String, Mark } kind = End;
    std::string text; // Mark: such as "{" or "&&"
    double number = 0;
    int line = 1;
};

class Words {
    std::string_view all_;
    size_t at_ = 0;
    int line_ = 1;
    Token next_;

    [[noreturn]] void fail(const std::string& what) const { throw Stop{{line_, what}}; }
    static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
    static bool digit(char c) { return c >= '0' && c <= '9'; }
    char peek(size_t ahead = 0) const { return at_ + ahead < all_.size() ? all_[at_ + ahead] : '\0'; }

    void skip() {
        for (;;) {
            if (peek() == '/' && peek(1) == '/') { while (at_ < all_.size() && peek() != '\n') ++at_; }
            else if (peek() == '/' && peek(1) == '*') {
                const int from = line_;
                for (at_ += 2; !(peek() == '*' && peek(1) == '/'); ++at_) {
                    if (at_ >= all_.size()) throw Stop{{from, "this comment has no end"}};
                    line_ += peek() == '\n';
                }
                at_ += 2;
            } else if (at_ < all_.size() && (peek() == ' ' || peek() == '\t' || peek() == '\r' || peek() == '\n')) line_ += all_[at_++] == '\n';
            else return;
        }
    }
    static void add(std::string& to, uint32_t c) { // as UTF-8
        if (c < 0x80) to += char(c);
        else if (c < 0x800) { to += char(0xC0 | c >> 6); to += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { to += char(0xE0 | c >> 12); to += char(0x80 | (c >> 6 & 63)); to += char(0x80 | (c & 63)); }
        else { to += char(0xF0 | c >> 18); to += char(0x80 | (c >> 12 & 63)); to += char(0x80 | (c >> 6 & 63)); to += char(0x80 | (c & 63)); }
    }
    uint32_t hex(int digits) {
        uint32_t v = 0;
        for (; digits; --digits, ++at_) {
            const char c = peek();
            if (digit(c)) v = v * 16 + uint32_t(c - '0');
            else if ((c | 32) >= 'a' && (c | 32) <= 'f') v = v * 16 + uint32_t((c | 32) - 'a' + 10);
            else fail("this \\u needs four hexadecimal digits");
        }
        return v;
    }
    Token read() {
        skip();
        Token t;
        t.line = line_;
        if (at_ >= all_.size()) return t;
        const char c = peek();
        if (letter(c)) {
            t.kind = Token::Name;
            while (letter(peek()) || digit(peek())) t.text += all_[at_++];
            return t;
        }
        if (digit(c) || (c == '.' && digit(peek(1)))) {
            t.kind = Token::Number;
            const char* const from = all_.data() + at_;
            const auto [end, error] = std::from_chars(from, all_.data() + all_.size(), t.number);
            at_ += size_t(end - from);
            if (error != std::errc() || letter(peek())) fail("this is not a number");
            return t;
        }
        if (c == '"' || c == '\'') {
            t.kind = Token::String;
            for (++at_; peek() != c;) {
                if (at_ >= all_.size() || peek() == '\n') throw Stop{{t.line, "this text has no closing quotation mark"}};
                if (peek() != '\\') { t.text += all_[at_++]; continue; }
                ++at_;
                const char e = at_ < all_.size() ? all_[at_++] : '\0';
                if (e == 'n') t.text += '\n';
                else if (e == 't') t.text += '\t';
                else if (e == 'u') {
                    uint32_t v = hex(4);
                    if (v >= 0xD800 && v < 0xDC00 && peek() == '\\' && peek(1) == 'u') {
                        at_ += 2;
                        const uint32_t low = hex(4);
                        v = low >= 0xDC00 && low < 0xE000 ? 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00) : 0xFFFD;
                    }
                    add(t.text, !v || (v >= 0xD800 && v < 0xE000) ? 0xFFFD : v);
                } else if (e == '\\' || e == '"' || e == '\'') t.text += e;
                else fail("only \\n, \\t, \\u, \\\\, \\\" and \\' are known");
            }
            ++at_;
            return t;
        }
        t.kind = Token::Mark;
        for (const char* two : {"===", "!==", "&&", "||", "==", "!=", "<=", ">="}) {
            const std::string_view m = two;
            if (all_.substr(at_, m.size()) != m) continue;
            at_ += m.size();
            t.text = m.size() == 3 ? m.substr(0, 2) : m;
            return t;
        }
        if (std::string_view("{}[]():;,.!<>+-").find(c) == std::string_view::npos) fail(std::string("'") + (c > ' ' ? std::string(1, c) : std::string("?")) + "' has no place here. Descriptions are no programs");
        t.text = all_[at_++];
        return t;
    }

public:
    explicit Words(std::string_view all) : all_(all) {
        if (all_.substr(0, 3) == "\xEF\xBB\xBF") at_ = 3;
        next_ = read();
    }
    const Token& next() const { return next_; }
    Token take() { Token t = std::move(next_); next_ = read(); return t; }
    bool is(const char* mark) const { return next_.kind == Token::Mark && next_.text == mark; }
    bool takeIf(const char* mark) { if (!is(mark)) return false; take(); return true; }
    [[noreturn]] void wrong(const std::string& wanted) const {
        throw Stop{{next_.line, wanted + " is expected here, and not " + (next_.kind == Token::End ? "the end of the file" : next_.kind == Token::Number ? "a number" : "'" + next_.text + "'")}};
    }
    void need(const char* mark) { if (!takeIf(mark)) wrong(std::string("'") + mark + "'"); }
};

struct Property { int line = 0; Expression value; std::vector<Expression> list; bool isList = false; };
struct Object {
    std::string kind;
    int line = 0;
    std::vector<std::pair<std::string, Property>> properties;
    std::vector<Object> inside;
};

// ---- What is written ----

Expression expression(Words& w, int depth);
Expression primary(Words& w, int depth) {
    if (depth > kDeepest) throw Stop{{w.next().line, "this is nested too deeply"}};
    Expression e;
    if (w.takeIf("(")) { e = expression(w, depth + 1); w.need(")"); return e; }
    if (w.takeIf("!")) { e.kind = Expression::Not; e.parts.push_back(primary(w, depth + 1)); return e; }
    if (w.takeIf("-")) { if (w.next().kind != Token::Number) w.wrong("a number"); e.value = -w.take().number; return e; }
    if (w.next().kind == Token::Number) { e.value = w.take().number; return e; }
    if (w.next().kind == Token::String) { e.value = w.take().text; return e; }
    if (w.next().kind != Token::Name) w.wrong("a value");
    const Token name = w.take();
    if (name.text == "true" || name.text == "false") { e.value = name.text == "true"; return e; }
    if (name.text == "qsTr" && w.takeIf("(")) { e = expression(w, depth + 1); w.need(")"); return e; }
    if (!w.takeIf(".")) throw Stop{{name.line, "'" + name.text + "' alone says nothing. A text needs quotation marks; of another element, write " + name.text + ".checked or " + name.text + ".value"}};
    if (w.next().kind != Token::Name) w.wrong("'checked' or 'value'");
    e.kind = Expression::Member;
    e.id = name.text;
    e.member = w.take().text;
    return e;
}
Expression both(Expression::Kind kind, Expression a, Expression b) { Expression e; e.kind = kind; e.parts.push_back(std::move(a)); e.parts.push_back(std::move(b)); return e; }
// One level for each strength of the operators
Expression level(Words& w, int depth, size_t which) {
    static const std::vector<std::vector<std::pair<const char*, Expression::Kind>>> kLevels{
        {{"||", Expression::Or}}, {{"&&", Expression::And}}, {{"==", Expression::Equal}, {"!=", Expression::Unequal}},
        {{"<", Expression::Less}, {"<=", Expression::LessEqual}, {">", Expression::More}, {">=", Expression::MoreEqual}}, {{"+", Expression::Plus}}};
    if (which == kLevels.size()) return primary(w, depth);
    Expression e = level(w, depth, which + 1);
    for (int n = 0;;) {
        const auto at = std::find_if(kLevels[which].begin(), kLevels[which].end(), [&](auto& o) { return w.is(o.first); });
        if (at == kLevels[which].end()) return e;
        if (++n > 1000) throw Stop{{w.next().line, "this is too long"}};
        w.take();
        Expression right = level(w, depth, which + 1);
        if (at->second == e.kind && (e.kind == Expression::And || e.kind == Expression::Or || e.kind == Expression::Plus)) e.parts.push_back(std::move(right)); // not one in another
        else e = both(at->second, std::move(e), std::move(right));
    }
}
Expression expression(Words& w, int depth) { return level(w, depth, 0); }

Object object(Words& w, Token name, int depth) { // after its name
    if (depth > kDeepest) throw Stop{{name.line, "this is nested too deeply"}};
    Object o;
    o.kind = name.text;
    o.line = name.line;
    w.need("{");
    while (!w.takeIf("}")) {
        if (w.takeIf(";")) continue;
        if (w.next().kind != Token::Name) w.wrong("a property, an element or '}'");
        Token first = w.take();
        if (w.is("{")) { o.inside.push_back(object(w, std::move(first), depth + 1)); continue; }
        Property p;
        p.line = first.line;
        w.need(":");
        if (first.text == "id") { // a name without quotation marks
            if (w.next().kind != Token::Name) w.wrong("a name");
            p.value.value = w.take().text;
        } else if (w.takeIf("[")) {
            p.isList = true;
            while (!w.takeIf("]")) { p.list.push_back(expression(w, 0)); if (!w.takeIf(",") && !w.is("]")) w.wrong("',' or ']'"); }
        } else p.value = expression(w, 0);
        if (!w.is(";") && !w.is("}") && w.next().line == p.line && w.next().kind != Token::End) w.wrong("';' or a new line");
        o.properties.emplace_back(std::move(first.text), std::move(p));
    }
    return o;
}

// ---- What it means ----

class Meaning {
    File& out_;
    std::map<std::string, Kind> ids_;

    void problem(int line, std::string text) { out_.problems.push_back({line, std::move(text)}); }

    static bool constant(const Expression& e) { return e.kind != Expression::Member && std::all_of(e.parts.begin(), e.parts.end(), constant); }
    static Value now(const Expression& e) { return evaluate(e, [](const std::string&) { return Value(false); }); }

    // Takes properties out of an object, and complains about what is left
    struct Taker {
        Meaning& all;
        Object& from;
        std::set<std::string> known{};

        Property* find(const char* name) {
            known.insert(name);
            for (auto& [n, p] : from.properties) if (n == name) return &p;
            return nullptr;
        }
        const Property* fixed(const char* name) {
            const Property* p = find(name);
            if (!p) return nullptr;
            if (p->isList) { all.problem(p->line, std::string(name) + " is one value, and no list"); return nullptr; }
            if (!constant(p->value)) { all.problem(p->line, std::string("only enabled and visible can depend on other elements, and not ") + name); return nullptr; }
            return p;
        }
        bool text(const char* name, std::string& to) {
            const Property* p = fixed(name);
            if (!p) return false;
            const Value v = now(p->value);
            if (auto* s = std::get_if<std::string>(&v)) { to = *s; return true; }
            all.problem(p->line, std::string(name) + " is a text, in quotation marks");
            return false;
        }
        bool number(const char* name, double& to) {
            const Property* p = fixed(name);
            if (!p) return false;
            const Value v = now(p->value);
            if (auto* n = std::get_if<double>(&v)) { to = *n; return true; }
            all.problem(p->line, std::string(name) + " is a number");
            return false;
        }
        void flag(const char* name, bool& to) {
            const Property* p = fixed(name);
            if (!p) return;
            const Value v = now(p->value);
            if (auto* b = std::get_if<bool>(&v)) to = *b; else all.problem(p->line, std::string(name) + " is true or false");
        }
        bool id(const char* name, Id& to) {
            std::string s;
            if (!text(name, s)) return false;
            if (parseId(s, to)) return true;
            all.problem(find(name)->line, std::string(name) + " is a GUID, such as \"{01234567-89ab-cdef-0123-456789abcdef}\"");
            return false;
        }
        std::vector<Value> list(const char* name) {
            std::vector<Value> to;
            const Property* p = find(name);
            if (!p) return to;
            if (!p->isList) { all.problem(p->line, std::string(name) + " is a list: [\"One\", \"Two\"]"); return to; }
            for (auto& e : p->list) { if (!constant(e)) { all.problem(p->line, std::string(name) + " has fixed values"); return {}; } to.push_back(now(e)); }
            return to;
        }
        void need(const char* name, bool has) { if (!has && !find(name)) all.problem(from.line, from.kind + " needs " + name); }
        ~Taker() {
            std::set<std::string> seen;
            for (auto& [n, p] : from.properties) {
                if (!seen.insert(n).second) all.problem(p.line, n + " is there twice");
                if (known.count(n)) continue;
                std::string list;
                for (auto& k : known) list += (list.empty() ? "" : ", ") + k;
                all.problem(p.line, from.kind + " has no " + n + ". It has " + list);
            }
        }
    };

    void condition(Taker& t, const char* name, Expression& to) {
        Property* p = t.find(name);
        if (!p) return;
        if (p->isList) return problem(p->line, std::string(name) + " is true or false, or depends on other elements");
        if (check(p->value, p->line)) to = p->value;
    }
    bool check(const Expression& e, int line) {
        if (e.kind == Expression::Member) {
            const auto at = ids_.find(e.id);
            if (at == ids_.end()) { problem(line, "there is no element with id: " + e.id); return false; }
            if (e.member == (at->second == Kind::Toggle ? "checked" : "value")) return true;
            problem(line, e.id + " has " + (at->second == Kind::Toggle ? "checked" : "value") + ", and no " + e.member);
            return false;
        }
        return std::all_of(e.parts.begin(), e.parts.end(), [&](auto& p) { return check(p, line); });
    }

    void element(Object& o, Window& to, bool sameRow, int depth) {
        static const std::map<std::string, Kind> kKinds{{"Group", Kind::Group}, {"Note", Kind::Note}, {"Link", Kind::Link}, {"Text", Kind::Text}, {"Lines", Kind::Lines}, {"Password", Kind::Password},
                                                       {"Folder", Kind::Folder}, {"Number", Kind::Number}, {"Toggle", Kind::Toggle}, {"Choice", Kind::Choice}, {"Button", Kind::Button}};
        if (o.kind == "Row") {
            { Taker t{*this, o}; }
            bool first = true;
            for (auto& i : o.inside) {
                if (i.kind == "Row" || i.kind == "Group") problem(i.line, "a Row has only single elements");
                else element(i, to, !std::exchange(first, false) || sameRow, depth);
            }
            return;
        }
        const auto kind = kKinds.find(o.kind);
        if (kind == kKinds.end()) return problem(o.line, "there is no element called " + o.kind + ". There are Group, Row, Note, Link, Text, Lines, Password, Folder, Number, Toggle, Choice and Button");
        Element e;
        e.kind = kind->second;
        e.line = o.line;
        e.sameRow = sameRow;
        bool good = true;
        {
            Taker t{*this, o};
            t.text("id", e.id);
            condition(t, "enabled", e.enabled);
            condition(t, "visible", e.visible);
            if (e.kind == Kind::Group) t.need("title", t.text("title", e.label));
            else if (e.kind == Kind::Note) { t.need("text", t.text("text", e.label)); t.flag("warning", e.warning); }
            else if (e.kind == Kind::Link) { t.need("text", t.text("text", e.label)); t.need("url", t.text("url", e.url)); }
            else if (e.kind == Kind::Button) {
                t.need("id", !e.id.empty());
                t.need("label", t.text("label", e.label));
                t.text("help", e.help);
                t.text("question", e.question);
                if (to.dialog && t.find("saves")) problem(t.find("saves")->line, "saves is for a Page. In a Dialog everything is heard at once");
                else t.flag("saves", e.saves);
                good = !e.id.empty();
            }
            else {
                t.text("label", e.label);
                t.text("help", e.help);
                good = store(t, e, to.dialog);
                if (e.kind == Kind::Number) {
                    t.number("from", e.from);
                    if (!t.number("to", e.to)) { if (t.find("from")) e.to = 1e9; else e.from = e.to = 0; }
                    else if (e.to <= e.from) problem(o.line, "to has to be more than from");
                    if (t.number("stepSize", e.step) && !(e.step > 0)) { problem(o.line, "stepSize has to be more than 0"); e.step = 1; }
                    t.text("suffix", e.suffix);
                }
                if (e.kind == Kind::Choice) {
                    for (auto& v : t.list("options")) e.options.push_back(std::holds_alternative<std::string>(v) ? std::get<std::string>(v) : std::holds_alternative<double>(v) ? print(std::get<double>(v)) : "");
                    e.values = t.list("values");
                    e.listed = !t.find("options") && !e.id.empty();
                    if (e.listed && t.find("values")) problem(t.find("values")->line, "values belong to options, which are not here");
                    if (!e.listed && e.options.empty()) problem(o.line, "Choice needs options, or an id and a luvar::choices in the component");
                    if (!e.values.empty() && e.values.size() != e.options.size()) { problem(o.line, "there are " + std::to_string(e.options.size()) + " options and " + std::to_string(e.values.size()) + " values"); e.values.clear(); }
                }
            }
        }
        if (e.kind != Kind::Group) for (auto& i : o.inside) problem(i.line, "nothing can be inside of " + o.kind);
        if (good) to.elements.push_back(std::move(e));
        if (kind->second != Kind::Group) return;
        if (depth) problem(o.line, "a Group cannot be inside of another one");
        for (auto& i : o.inside) element(i, to, false, depth + 1);
    }
    bool store(Taker& t, Element& e, bool preset) {
        static const std::map<std::string, Type> kTypes{{"bool", Type::Bool}, {"uint8", Type::Uint8}, {"int32", Type::Int32}, {"int64", Type::Int64}, {"float", Type::Float}, {"double", Type::Double}};
        std::string type;
        const int line = t.from.line;
        if (t.text("type", type)) {
            const auto at = kTypes.find(type);
            if (at == kTypes.end()) { problem(line, "type is \"bool\", \"uint8\", \"int32\", \"int64\", \"float\" or \"double\""); return false; }
            e.type = at->second;
        }
        e.stored = true;
        if (!preset) {
            if (!t.find("setting")) { problem(line, t.from.kind + " needs setting, the GUID of a cfg_var of the component"); return false; }
            return t.id("setting", e.setting);
        }
        double at = 0;
        if (!t.find("at")) { problem(line, t.from.kind + " needs at, the byte in the preset of the DSP where its value begins"); return false; }
        if (!t.number("at", at)) return false;
        if (at < 0 || at > 65535 || at != std::floor(at)) { problem(line, "at is a whole number, from 0 on"); return false; }
        e.at = size_t(at);
        if (e.kind != Kind::Toggle && e.kind != Kind::Number && e.kind != Kind::Choice) { problem(line, "a preset can only have Toggle, Number and Choice"); return false; }
        if (e.type == Type::Unknown && e.kind == Kind::Toggle) e.type = Type::Bool;
        if (e.type == Type::Unknown) { problem(line, t.from.kind + " needs type here: \"int32\", \"float\" and so on"); return false; }
        return true;
    }
    void names(const Object& o) { // before anything asks for them
        static const std::map<std::string, Kind> kKinds{{"Text", Kind::Text}, {"Lines", Kind::Lines}, {"Password", Kind::Password}, {"Folder", Kind::Folder}, {"Number", Kind::Number}, {"Toggle", Kind::Toggle}, {"Choice", Kind::Choice}};
        for (auto& i : o.inside) {
            for (auto& [n, p] : i.properties) {
                if (n != "id") continue;
                const auto& id = std::get<std::string>(p.value.value);
                const auto kind = kKinds.find(i.kind);
                if (taken_.insert(id).second) { if (kind != kKinds.end()) ids_[id] = kind->second; }
                else problem(p.line, "there is another element with id: " + id);
            }
            names(i);
        }
    }
    std::set<std::string> taken_;

public:
    explicit Meaning(File& out) : out_(out) {}
    void window(Object& o) {
        Window w;
        w.dialog = o.kind == "Dialog";
        w.line = o.line;
        if (!w.dialog && o.kind != "Page") return problem(o.line, "the outermost is a Page, a Dialog, or Windows with several of these, and not " + o.kind);
        ids_.clear();
        taken_.clear();
        names(o);
        bool good;
        {
            Taker t{*this, o};
            if (w.dialog) { t.need("title", t.text("title", w.name)); good = t.id("dsp", w.guid); t.need("dsp", good); }
            else {
                t.need("name", t.text("name", w.name));
                good = t.id("guid", w.guid);
                t.need("guid", good);
                static const std::set<std::string> kParents{"tools", "input", "output", "display", "playback", "dsp", "library", "tagging", "visualisations", "root"};
                Id id{};
                if (!t.text("parent", w.parent)) w.parent = "tools";
                else if (!kParents.count(w.parent)) {
                    if (parseId(w.parent, id)) {
                        static const char* const kDigits = "0123456789abcdef";
                        w.parent.clear();
                        for (const uint8_t b : id) { w.parent += kDigits[b >> 4]; w.parent += kDigits[b & 15]; }
                    } else {
                        std::string all;
                        for (auto& p : kParents) all += p + ", ";
                        problem(t.find("parent")->line, "parent is one of " + all + "or the GUID of another page");
                        w.parent = "tools";
                    }
                }
            }
        }
        bool grouped = false;
        for (auto& i : o.inside) {
            if (i.kind == "Group") grouped = true;
            else if (grouped) problem(i.line, "what is in no Group comes before all Groups");
            element(i, w, false, 0);
        }
        if (good) out_.windows.push_back(std::move(w));
    }
    void all(Object& o) {
        if (o.kind != "Windows") return window(o);
        { Taker t{*this, o}; }
        for (auto& i : o.inside) window(i);
    }
};

int compare(const Value& a, const Value& b, bool& comparable) {
    comparable = a.index() == b.index();
    return !comparable ? 0 : a < b ? -1 : b < a ? 1 : 0;
}

} // namespace

bool isTrue(const Value& v) {
    if (auto* b = std::get_if<bool>(&v)) return *b;
    if (auto* n = std::get_if<double>(&v)) return *n != 0;
    return !std::get<std::string>(v).empty();
}
Value evaluate(const Expression& e, const std::function<Value(const std::string&)>& of) {
    const auto part = [&](size_t i) { return evaluate(e.parts.at(i), of); };
    switch (e.kind) {
    case Expression::Constant: return e.value;
    case Expression::Member: return of(e.id);
    case Expression::Not: return !isTrue(part(0));
    case Expression::And: return std::all_of(e.parts.begin(), e.parts.end(), [&](auto& p) { return isTrue(evaluate(p, of)); });
    case Expression::Or: return std::any_of(e.parts.begin(), e.parts.end(), [&](auto& p) { return isTrue(evaluate(p, of)); });
    case Expression::Plus: {
        Value sum = part(0);
        for (size_t i = 1; i < e.parts.size(); ++i) {
            const Value v = part(i);
            if (sum.index() != v.index() || std::holds_alternative<bool>(v)) return Value(std::string());
            if (auto* n = std::get_if<double>(&sum)) *n += std::get<double>(v); else std::get<std::string>(sum) += std::get<std::string>(v);
        }
        return sum;
    }
    default: break;
    }
    bool comparable = false;
    const int c = compare(part(0), part(1), comparable);
    switch (e.kind) {
    case Expression::Equal: return comparable && !c;
    case Expression::Unequal: return !comparable || c;
    case Expression::Less: return comparable && c < 0;
    case Expression::LessEqual: return comparable && c <= 0;
    case Expression::More: return comparable && c > 0;
    default: return comparable && c >= 0;
    }
}
size_t sizeOf(Type t) { return t == Type::Bool || t == Type::Uint8 ? 1 : t == Type::Int32 || t == Type::Float ? 4 : t == Type::Int64 || t == Type::Double ? 8 : 0; }

File read(std::string_view text) {
    File out;
    if (text.size() > kLargest) { out.problems.push_back({1, "this file is too large"}); return out; }
    try {
        Words w(text);
        while (w.next().kind == Token::Name && w.next().text == "import") {
            const int line = w.take().line;
            bool first = true;
            for (; w.next().kind != Token::End && w.next().line == line && !w.is(";"); w.take())
                if (std::exchange(first, false) && w.next().text != "luvar") out.problems.push_back({line, "only luvar can be imported. There is no Qt Quick here"});
            w.takeIf(";");
        }
        if (w.next().kind != Token::Name) w.wrong("a Page, a Dialog or Windows");
        Token name = w.take();
        Object o = object(w, std::move(name), 0);
        if (w.next().kind != Token::End) w.wrong("the end of the file");
        Meaning(out).all(o);
    } catch (Stop const& s) { out.windows.clear(); out.problems.push_back(s.problem); }
    std::stable_sort(out.problems.begin(), out.problems.end(), [](auto& a, auto& b) { return a.line < b.line; });
    return out;
}

bool parseId(std::string_view text, Id& out) {
    // The parts, each with how many digits it has if it is written without 0x
    const bool c = text.find("0x") != text.npos || text.find("0X") != text.npos;
    std::vector<std::string> parts;
    std::string part;
    const auto end = [&] { if (!part.empty()) parts.push_back(std::move(part)); part.clear(); };
    for (size_t i = 0; i < text.size(); ++i) {
        const char l = char(text[i] | 32);
        if (c && text[i] == '0' && i + 1 < text.size() && (text[i + 1] | 32) == 'x') { end(); ++i; }
        else if ((text[i] >= '0' && text[i] <= '9') || (l >= 'a' && l <= 'f')) part += l;
        else if (text[i] == '{' || text[i] == '}' || text[i] == ' ' || (c ? text[i] == ',' : text[i] == '-')) end();
        else return false;
    }
    end();
    std::string all;
    if (c) {
        if (parts.size() != 11) return false;
        for (size_t i = 0; i < 11; ++i) {
            const size_t digits = i == 0 ? 8 : i < 3 ? 4 : 2;
            if (parts[i].size() > digits) return false;
            all += std::string(digits - parts[i].size(), '0') + parts[i];
        }
    } else {
        if (parts.size() != 5 && parts.size() != 1) return false;
        constexpr size_t kDigits[] = {8, 4, 4, 4, 12};
        for (size_t i = 0; i < parts.size(); ++i) { if (parts.size() == 5 && parts[i].size() != kDigits[i]) return false; all += parts[i]; }
    }
    if (all.size() != 32) return false;
    constexpr uint8_t kPlace[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15}; // the first three are numbers
    for (size_t i = 0; i < 16; ++i) std::from_chars(all.data() + i * 2, all.data() + i * 2 + 2, out[kPlace[i]], 16);
    return true;
}
std::string print(double v) {
    char text[64];
    return std::string(text, std::to_chars(text, text + sizeof text, v).ptr);
}

} // namespace description
