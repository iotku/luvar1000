#include "query.h"
#include "text.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <system_error>
#include <thread>

namespace lv::core {

struct Query::Node {
    enum class Kind { All, None, Words, And, Or, Not, Has, Is, Greater, Less, Equal, Present, Missing, Before, After, Since, During, Last } kind = Kind::None;
    std::vector<Node> children;
    std::string field;               // a tag's name; "*" for any; empty if format is used
    std::optional<TitleFormat> format;
    std::vector<std::string> words;  // folded
    std::string text;                // the right side; folded for Has and Is
    long long number = 0;            // the right side, or the seconds of Last
};

namespace {

using Node = Query::Node;
using Kind = Node::Kind;

struct Token { std::string text; bool quoted; };

std::vector<Token> split(std::string_view s) {
    std::vector<Token> out;
    for (size_t i = 0; i < s.size();) {
        const char c = s[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++i; continue; }
        if (c == '(' || c == ')') { out.push_back({std::string(1, c), false}); ++i; continue; }
        if (c == '"') {
            const size_t end = s.find('"', i + 1);
            if (end == s.npos) throw QueryError("a quotation mark is not closed");
            out.push_back({std::string(s.substr(i + 1, end - i - 1)), true});
            i = end + 1;
            continue;
        }
        std::string word;
        while (i < s.size() && !strchr(" \t\r\n()\"", s[i])) {
            const size_t end = s[i] == '%' ? s.find('%', i + 1) : s.npos; // %album artist% is one word
            const size_t to = end == s.npos ? i + 1 : end + 1;
            word += s.substr(i, to - i);
            i = to;
        }
        out.push_back({word, false});
    }
    return out;
}

// Dates are compared as text, so 2026 covers all of 2026-12-24 18:30:00.
struct Unit { const char* name; long long seconds; };
constexpr Unit kUnits[] = {{"SECOND", 1}, {"MINUTE", 60}, {"HOUR", 3600}, {"DAY", 86400}, {"WEEK", 604800}};

class Parser {
    std::vector<Token> tokens_;
    size_t at_ = 0;
    int depth_ = 0;

    bool is(const char* word, size_t ahead = 0) const {
        return at_ + ahead < tokens_.size() && !tokens_[at_ + ahead].quoted && tokens_[at_ + ahead].text == word;
    }
    bool take(const char* word) { return is(word) && ++at_; }
    bool ended() const { return at_ == tokens_.size() || is("AND") || is("OR") || is(")"); }

    static bool relation(const Token& t, Kind& kind) {
        static const std::pair<const char*, Kind> all[] = {
            {"HAS", Kind::Has}, {"IS", Kind::Is}, {"GREATER", Kind::Greater}, {"LESS", Kind::Less}, {"EQUAL", Kind::Equal}, {"PRESENT", Kind::Present},
            {"MISSING", Kind::Missing}, {"BEFORE", Kind::Before}, {"AFTER", Kind::After}, {"SINCE", Kind::Since}, {"DURING", Kind::During}};
        for (auto& [name, k] : all) if (!t.quoted && t.text == name) { kind = k; return true; }
        return false;
    }

    static Node words(const std::vector<std::string>& list) {
        Node n;
        n.kind = Kind::Words;
        for (auto& w : list) if (std::string f = fold(w); !f.empty()) n.words.push_back(std::move(f));
        return n;
    }

    Node condition() {
        const size_t start = at_;
        size_t op = at_;
        Kind kind = Kind::None;
        while (op < tokens_.size() && !relation(tokens_[op], kind)) {
            const Token& t = tokens_[op];
            if (!t.quoted && (t.text == "AND" || t.text == "OR" || t.text == "NOT" || t.text == "(" || t.text == ")")) break;
            ++op;
        }
        if (op == start || op == tokens_.size() || kind == Kind::None) { // no relation: plain words
            std::vector<std::string> list;
            while (!ended() && !is("NOT") && !is("(")) list.push_back(tokens_[at_++].text);
            if (list.empty()) throw QueryError(at_ == tokens_.size() ? "something is missing at the end" : "unexpected \"" + tokens_[at_].text + "\"");
            return words(list);
        }
        Node n;
        n.kind = kind;
        std::string left;
        for (size_t i = start; i < op; ++i) left += (i > start ? " " : "") + tokens_[i].text;
        const bool format = tokens_[start].quoted || left.find_first_of("%$") != left.npos;
        if (format) n.format.emplace(left);
        else n.field = lower(left);
        at_ = op + 1;
        if (kind == Kind::Present || kind == Kind::Missing) return n;

        if (kind == Kind::During && take("LAST")) {
            n.kind = Kind::Last;
            long long count = 1;
            if (!ended() && isdigit(uint8_t(tokens_[at_].text[0]))) count = toInteger(tokens_[at_++].text);
            for (auto& u : kUnits)
                if (take(u.name) || take((std::string(u.name) + "S").c_str())) {
                    if (__builtin_mul_overflow(count, u.seconds, &n.number)) n.number = 0x7FFFFFFFFFFF;
                    return n;
                }
            throw QueryError("LAST needs a time, such as LAST 2 WEEKS");
        }
        const size_t first = at_;
        while (!ended()) {
            if (Kind other; relation(tokens_[at_], other)) throw QueryError("\"" + tokens_[at_].text + "\" needs AND or OR before its field");
            n.text += (at_ > first ? " " : "") + tokens_[at_].text;
            ++at_;
        }
        if (at_ == first) throw QueryError("nothing follows " + tokens_[op].text);
        if (kind == Kind::Has || kind == Kind::Is) n.text = fold(n.text);
        n.number = toInteger(n.text);
        return n;
    }

    Node unary() {
        if (++depth_ > 200) throw QueryError("too many levels");
        Node n;
        if (take("NOT")) {
            n.kind = Kind::Not;
            n.children.push_back(unary());
        } else if (take("(")) {
            n = either();
            if (!take(")")) throw QueryError("a parenthesis is not closed");
        } else if (is("ALL") && (at_ + 1 == tokens_.size() || is("AND", 1) || is("OR", 1) || is(")", 1))) {
            ++at_;
            n.kind = Kind::All;
        } else {
            n = condition();
        }
        --depth_;
        return n;
    }
    template <class F> Node chain(const char* word, Kind kind, F next) {
        Node first = next();
        if (!is(word)) return first;
        Node all;
        all.kind = kind;
        all.children.push_back(std::move(first));
        while (take(word)) all.children.push_back(next());
        return all;
    }
    Node both() { return chain("AND", Kind::And, [this] { return unary(); }); }
    Node either() { return chain("OR", Kind::Or, [this] { return both(); }); }

public:
    explicit Parser(std::string_view s) : tokens_(split(s)) {}
    Node parse() {
        if (tokens_.empty()) return {};
        Node n = either();
        if (at_ < tokens_.size()) throw QueryError("unexpected \"" + tokens_[at_].text + "\"");
        return n;
    }
};

bool contains(const std::string& folded, const std::string& what) { return folded.find(what) != folded.npos; }

int64_t parseDate(const std::string& s) { // local time; -1 if it is not a full date
    tm t{};
    if (std::sscanf(s.c_str(), "%d-%d-%d %d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) < 3) return -1;
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    t.tm_isdst = -1;
    return int64_t(mktime(&t));
}

bool test(const Node& n, const Track& t, int64_t now) {
    switch (n.kind) {
    case Kind::All: return true;
    case Kind::None: return false;
    case Kind::And: return std::all_of(n.children.begin(), n.children.end(), [&](auto& c) { return test(c, t, now); });
    case Kind::Or: return std::any_of(n.children.begin(), n.children.end(), [&](auto& c) { return test(c, t, now); });
    case Kind::Not: return !test(n.children[0], t, now);
    case Kind::Words: { // each must appear somewhere
        std::vector<const std::string*> missing;
        for (auto& w : n.words) missing.push_back(&w);
        const auto look = [&](std::string_view value) {
            const std::string folded = fold(value);
            std::erase_if(missing, [&](auto* w) { return contains(folded, *w); });
            return missing.empty();
        };
        for (auto& [name, value] : t.tags) if (look(value)) return true;
        const std::string path = t.path;
        return look(std::string_view(path).substr(path.rfind('/') + 1));
    }
    default: break;
    }

    // The field's values: a tag may have several, and one match is enough.
    std::vector<std::string> values;
    if (n.format) {
        Value v = n.format->evaluate(t);
        if (v.truth) values.push_back(std::move(v.text));
    } else if (n.field == "*") {
        for (auto& [name, value] : t.tags) values.emplace_back(value);
    } else {
        values = t.values(n.field);
        if (values.empty()) if (Value v = trackField(t, n.field); v.truth) values.push_back(std::move(v.text));
    }
    if (n.kind == Kind::Present) return !values.empty();
    if (n.kind == Kind::Missing) return values.empty();
    return std::any_of(values.begin(), values.end(), [&](const std::string& v) {
        const auto start = std::string_view(v).substr(0, n.text.size());
        switch (n.kind) {
        case Kind::Has: return contains(fold(v), n.text);
        case Kind::Is: return fold(v) == n.text;
        case Kind::Greater: return toInteger(v) > n.number;
        case Kind::Less: return toInteger(v) < n.number;
        case Kind::Equal: return toInteger(v) == n.number;
        case Kind::Before: return start < n.text;
        case Kind::After: return start > n.text;
        case Kind::Since: return start >= n.text;
        case Kind::During: return start == n.text;
        case Kind::Last: { const int64_t at = parseDate(v); return at >= 0 && at <= now && now - at <= n.number; }
        default: return false;
        }
    });
}

} // namespace

int compareNatural(std::string_view first, std::string_view second) { return compareFolded(fold(first), fold(second)); }
int compareFolded(std::string_view x, std::string_view y) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    size_t i = 0, j = 0;
    while (i < x.size() && j < y.size()) {
        if (digit(x[i]) && digit(y[j])) {
            while (i < x.size() && x[i] == '0') ++i;
            while (j < y.size() && y[j] == '0') ++j;
            const size_t a = i, b = j;
            while (i < x.size() && digit(x[i])) ++i;
            while (j < y.size() && digit(y[j])) ++j;
            if (i - a != j - b) return i - a < j - b ? -1 : 1;
            if (const int c = x.substr(a, i - a).compare(y.substr(b, j - b))) return c;
        } else if (x[i] != y[j]) {
            return uint8_t(x[i]) < uint8_t(y[j]) ? -1 : 1;
        } else {
            ++i;
            ++j;
        }
    }
    return i < x.size() ? 1 : j < y.size() ? -1 : 0;
}

Query::Query(std::string_view text) {
    // Everything after SORT BY is a format, which may hold any characters.
    size_t end = text.size();
    for (auto& [words, descending] : {std::pair{"SORT DESCENDING BY ", true}, {"SORT ASCENDING BY ", false}, {"SORT BY ", false}}) {
        const size_t at = text.rfind(words);
        if (at == text.npos || (at > 0 && text[at - 1] != ' ')) continue;
        if (std::count(text.begin(), text.begin() + long(at), '"') % 2) continue; // inside quotes
        std::string_view format = text.substr(at + std::string_view(words).size());
        while (!format.empty() && format.back() == ' ') format.remove_suffix(1);
        if (format.size() > 1 && format.front() == '"' && format.back() == '"') format = format.substr(1, format.size() - 2);
        if (format.empty()) throw QueryError("nothing follows SORT BY");
        const bool plain = format.find_first_of("%$") == format.npos;
        sort_.emplace(plain ? "%" + std::string(format) + "%" : std::string(format));
        descending_ = descending;
        end = at;
        break;
    }
    root_ = std::make_shared<const Node>(Parser(text.substr(0, end)).parse());
    if (sorted() && root_->kind == Kind::None) { // SORT BY alone sorts everything
        Node all;
        all.kind = Kind::All;
        root_ = std::make_shared<const Node>(std::move(all));
    }
}

bool Query::matches(const Track& track, int64_t now) const { return test(*root_, track, now); }

std::vector<size_t> Query::select(const std::vector<Track>& tracks, int64_t now, const std::atomic<bool>* stop) const {
    constexpr size_t kPart = 2000;
    const size_t parts = (tracks.size() + kPart - 1) / kPart;
    std::vector<std::vector<size_t>> found(parts);
    std::atomic<size_t> next{0};
    const auto work = [&] {
        for (size_t p; (p = next++) < parts && !(stop && *stop);)
            for (size_t i = p * kPart; i < std::min((p + 1) * kPart, tracks.size()); ++i) if (matches(tracks[i], now)) found[p].push_back(i);
    };
    {
        std::vector<std::jthread> others;
        const size_t threads = std::min({parts / 2, size_t(std::max(1u, std::thread::hardware_concurrency())), size_t(8)});
        for (size_t i = 1; i < threads; ++i) {
            try { others.emplace_back(work); } catch (const std::system_error&) { break; } // this one does it all
        }
        work();
    }
    std::vector<size_t> out;
    for (auto& f : found) out.insert(out.end(), f.begin(), f.end());
    if (!sorted()) return out;
    std::vector<std::string> keys(tracks.size());
    for (const size_t i : out) keys[i] = fold((*sort_)(tracks[i]));
    std::stable_sort(out.begin(), out.end(), [&](size_t a, size_t b) {
        const int c = compareFolded(keys[a], keys[b]);
        return descending_ ? c > 0 : c < 0;
    });
    return out;
}

} // namespace lv::core
