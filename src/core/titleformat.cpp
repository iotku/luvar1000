#include "titleformat.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <unordered_map>

namespace lv::core {

using Context = TitleFormat::Context;
using Node = TitleFormat::Node;

struct TitleFormat::Node {
    enum class Kind { Text, Field, Call, Sequence, Optional } kind = Kind::Text;
    std::string text; // literal, or the field's name
    const void* function = nullptr;
    std::vector<Node> children;
};

namespace {

using Nodes = std::vector<Node>;
constexpr size_t kLimit = 1 << 20; // characters a function may produce, against runaway repetition
constexpr int kDepth = 200;        // of nesting

struct Function {
    size_t least, most; // arguments
    Value (*call)(Context&, const Nodes&);
};

Value run(const Node& n, Context& c);

// Arguments, evaluated on first use only where a function asks for them.
std::string text(Context& c, const Nodes& a, size_t i) { return run(a[i], c).text; }
long long number(Context& c, const Nodes& a, size_t i) { return toInteger(run(a[i], c).text); }
Value truth(bool b) { return {"", b}; }
Value result(long long n, bool t) { return {std::to_string(n), t}; }

template <class F> Value onText(Context& c, const Nodes& a, F f) { // keeps the first argument's truth
    Value v = run(a[0], c);
    std::u32string s = decode(v.text);
    f(s);
    return {encode(s), v.truth};
}

long long clamp(long long n) { return std::clamp<long long>(n, 0, kLimit); }

template <class F> Value foldNumbers(Context& c, const Nodes& a, F f) {
    Value v = run(a[0], c);
    long long n = toInteger(v.text);
    for (size_t i = 1; i < a.size(); ++i) {
        const Value next = run(a[i], c);
        n = f(n, toInteger(next.text));
        v.truth = v.truth || next.truth;
    }
    return result(n, v.truth);
}

long long wrapAdd(long long a, long long b) { return (long long)((unsigned long long)a + (unsigned long long)b); }
long long wrapSub(long long a, long long b) { return (long long)((unsigned long long)a - (unsigned long long)b); }
long long wrapMul(long long a, long long b) { return (long long)((unsigned long long)a * (unsigned long long)b); }
long long divide(long long a, long long b) { return b == 0 ? a : b == -1 ? wrapSub(0, a) : a / b; }
long long modulo(long long a, long long b) { return b == 0 ? a : b == -1 ? 0 : a % b; }

std::u32string cutTo(std::u32string s, long long n) { return s.substr(0, size_t(clamp(n))); }

Value pad(Context& c, const Nodes& a, bool cut, bool right) {
    const long long width = clamp(number(c, a, 1));
    const std::u32string with = a.size() > 2 ? decode(text(c, a, 2)) : U" ";
    return onText(c, a, [&](std::u32string& s) {
        if (cut) s = cutTo(std::move(s), width);
        if ((long long)s.size() >= width || with.empty()) return;
        const std::u32string fill(size_t(width) - s.size(), with[0]);
        s = right ? fill + s : s + fill;
    });
}

Value words(Context& c, const Nodes& a, bool lowerRest) {
    return onText(c, a, [&](std::u32string& s) {
        bool inside = false;
        for (char32_t& ch : s) {
            if (!inside) ch = upper(ch);
            else if (lowerRest) ch = lower(ch);
            inside = isLetterOrDigit(ch) || ch == '\'' || ch == 0x2019;
        }
    });
}

bool startsWithWord(const std::u32string& s, const std::u32string& word) {
    if (s.size() <= word.size() + 1 || s[word.size()] != ' ') return false;
    for (size_t i = 0; i < word.size(); ++i) if (lower(s[i]) != lower(word[i])) return false;
    return true;
}
Value prefix(Context& c, const Nodes& a, bool swap) {
    std::vector<std::u32string> list;
    for (size_t i = 1; i < a.size(); ++i) list.push_back(decode(text(c, a, i)));
    if (list.empty()) list = {U"A", U"The"};
    return onText(c, a, [&](std::u32string& s) {
        for (auto& p : list)
            if (startsWithWord(s, p)) {
                const std::u32string found = s.substr(0, p.size());
                s.erase(0, p.size() + 1);
                if (swap) s += U", " + found;
                return;
            }
    });
}

Value longestOf(Context& c, const Nodes& a, bool longest) {
    Value best;
    size_t size = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        Value v = run(a[i], c);
        const size_t n = decode(v.text).size();
        if (i == 0 || (longest ? n > size : n < size)) { best = std::move(v); size = n; }
    }
    return best;
}

Value find(Context& c, const Nodes& a, bool one, bool last) {
    const std::u32string s = decode(text(c, a, 0));
    std::u32string what = decode(text(c, a, 1));
    if (one) what = what.substr(0, 1);
    const size_t at = what.empty() ? s.npos : last ? s.rfind(what) : s.find(what);
    return at == s.npos ? result(0, false) : result((long long)at + 1, true);
}

Value compare(Context& c, const Nodes& a, bool ignoreCase) {
    const std::string x = text(c, a, 0), y = text(c, a, 1);
    return truth(ignoreCase ? lower(x) == lower(y) : x == y);
}

Value branch(bool condition, Context& c, const Nodes& a, size_t yes) {
    if (condition) return run(a[yes], c);
    return a.size() > yes + 1 ? run(a[yes + 1], c) : Value{};
}

std::string roman(long long n) {
    if (n <= 0 || n > 100000) return "";
    constexpr std::pair<int, const char*> parts[] = {{1000, "M"}, {900, "CM"}, {500, "D"}, {400, "CD"}, {100, "C"}, {90, "XC"},
                                                     {50, "L"}, {40, "XL"}, {10, "X"}, {9, "IX"}, {5, "V"}, {4, "IV"}, {1, "I"}};
    std::string out;
    for (auto& [value, symbol] : parts) for (; n >= value; n -= value) out += symbol;
    return out;
}

// x * y / by, however large the product is; saturates. nearest: rounded, otherwise cut off
long long scale(long long x, long long y, long long by, bool nearest) {
    if (!by) return 0;
    const auto size = [](long long n) { return n < 0 ? 0 - uint64_t(n) : uint64_t(n); };
    const uint64_t a = size(x), b = size(y), d = size(by), most = uint64_t(1) << 63;
    uint64_t q = 0, rest = 0; // of what was multiplied so far
    const auto carry = [&] { if (rest >= d) { rest -= d; ++q; } };
    for (int bit = 63; bit >= 0; --bit) {
        if (q >= most) { q = most; break; }
        q *= 2;
        rest *= 2;
        carry();
        if (!(a >> bit & 1)) continue;
        q = b / d > most - std::min(q, most) ? most : q + b / d;
        rest += b % d;
        carry();
    }
    if (nearest && q < most && rest >= d - d / 2) ++q;
    const bool negative = (x < 0) != (y < 0) ? by > 0 : by < 0;
    if (negative) return q >= most ? LLONG_MIN : -(long long)q;
    return q >= most ? LLONG_MAX : (long long)q;
}
long long scaled(long long at, long long length, long long range, long long most) {
    return std::clamp<long long>(scale(at, length, range, false), 0, most);
}

Value progress(Context& c, const Nodes& a, bool second) {
    const long long at = number(c, a, 0), range = number(c, a, 1), length = clamp(number(c, a, 2));
    const std::string x = text(c, a, 3), y = text(c, a, 4);
    std::string out;
    if (second) { // filled up to the position
        const long long filled = range > 0 ? scaled(at, length, range, length) : 0;
        for (long long i = 0; i < length && out.size() < kLimit; ++i) out += i < filled ? x : y;
    } else {      // a marker on a bar
        const long long marker = range > 0 && length > 0 ? scaled(at, length, range, length - 1) : 0;
        for (long long i = 0; i < length && out.size() < kLimit; ++i) out += i == marker ? x : y;
    }
    return {out, range > 0};
}

std::string pathPart(const std::string& p, const char* what) {
    const size_t slash = p.rfind('/');
    const std::string file = slash == p.npos ? p : p.substr(slash + 1);
    const size_t dot = file.rfind('.');
    if (*what == 'n') return file.substr(0, dot);
    if (*what == 'e') return dot == file.npos ? "" : file.substr(dot + 1);
    return slash == p.npos ? "" : p.substr(0, slash);
}

uint32_t crc32(const std::string& s) {
    uint32_t crc = ~0u;
    for (const char ch : s) {
        crc ^= uint8_t(ch);
        for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
    }
    return ~crc;
}

Value datePart(Context& c, const Nodes& a, size_t from, size_t size) {
    const Value v = run(a[0], c);
    // Accepts 2026, 2026-12, 2026-12-24 and 2026-12-24 18:30:00.
    if (v.text.size() < from + size || !isdigit(uint8_t(v.text[0]))) return {"", false};
    return {v.text.substr(from, size), v.truth};
}

// Colours: 0xBBGGRR for ordinary and for selected text, see TitleFormat::kColours
struct Colour { uint32_t usual = 0; std::optional<uint32_t> selected; };
bool coloured(const Context& c) { return c.extra && c.extra(TitleFormat::kColours); }
Value font(Context& c, const Nodes& a, char kind) {
    if (!c.extra || !c.extra(TitleFormat::kFonts)) return {};
    std::string out = std::string(TitleFormat::kFonts) + kind;
    for (size_t i = 0; i < a.size(); ++i) out += (i ? "\5" : "") + text(c, a, i);
    return {out + TitleFormat::kFonts, false};
}
std::string write(const Colour& c) {
    char s[24];
    if (c.selected) std::snprintf(s, sizeof s, "\3%06X|%06X\3", unsigned(c.usual), unsigned(*c.selected));
    else std::snprintf(s, sizeof s, "\3%06X\3", unsigned(c.usual));
    return s;
}
std::optional<Colour> readColour(const std::string& s) { // as written above
    if ((s.size() != 8 && s.size() != 15) || s[0] != 3 || s.back() != 3) return {};
    Colour c;
    c.usual = uint32_t(std::strtoul(s.c_str() + 1, nullptr, 16));
    if (s.size() == 15) c.selected = uint32_t(std::strtoul(s.c_str() + 8, nullptr, 16));
    return c;
}
uint32_t mix(uint32_t a, uint32_t b, long long part, long long total) {
    if (total <= 0 || part <= 0) return a;
    if (part >= total) return b;
    uint32_t out = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        const int x = a >> shift & 255, y = b >> shift & 255;
        out |= uint32_t(std::lround(x + (y - x) * (double(part) / double(total)))) << shift;
    }
    return out;
}
Colour mix(const Colour& a, const Colour& b, long long part, long long total) {
    Colour c{mix(a.usual, b.usual, part, total), {}};
    if (a.selected || b.selected) c.selected = mix(a.selected.value_or(a.usual), b.selected.value_or(b.usual), part, total);
    return c;
}
uint32_t part(Context& c, const Nodes& a, size_t i, long long most) { return uint32_t(std::clamp<long long>(number(c, a, i), 0, most)); }
uint32_t fromHsl(double h, double s, double l) { // each 0..1
    const double range = s * std::min(l, 1 - l);
    uint32_t out = 0;
    for (const double at : {4.0, 8.0, 0.0}) { // blue, green, red
        const double k = std::fmod(at + h * 12, 12);
        out = out << 8 | uint32_t(std::lround(255 * (l - range * std::max(-1.0, std::min({k - 3, 9 - k, 1.0})))));
    }
    return out;
}

std::vector<std::string> meta(Context& c, const Nodes& a) { return c.track.values(lower(text(c, a, 0))); }

const std::unordered_map<std::string, Function>& functions() {
    constexpr size_t many = SIZE_MAX;
#define F [](Context & c, const Nodes& a) -> Value
    static const std::unordered_map<std::string, Function> all = {
        // Arithmetic. True if any argument is.
        {"add", {1, many, F { return foldNumbers(c, a, wrapAdd); }}},
        {"sub", {2, many, F { return foldNumbers(c, a, wrapSub); }}},
        {"mul", {1, many, F { return foldNumbers(c, a, wrapMul); }}},
        {"div", {2, many, F { return foldNumbers(c, a, divide); }}},
        {"mod", {2, many, F { return foldNumbers(c, a, modulo); }}},
        {"max", {1, many, F { return foldNumbers(c, a, [](long long x, long long y) { return std::max(x, y); }); }}},
        {"min", {1, many, F { return foldNumbers(c, a, [](long long x, long long y) { return std::min(x, y); }); }}},
        {"muldiv", {3, 3, F {
            const Value x = run(a[0], c), y = run(a[1], c), z = run(a[2], c);
            return result(scale(toInteger(x.text), toInteger(y.text), toInteger(z.text), true), x.truth || y.truth || z.truth);
        }}},
        {"rand", {0, 0, [](Context&, const Nodes&) -> Value { static thread_local std::mt19937 r{std::random_device{}()}; return result(r() >> 1, true); }}},

        // Logic. These give truth, not text.
        {"and", {1, many, F { for (auto& n : a) if (!run(n, c).truth) return truth(false); return truth(true); }}},
        {"or", {1, many, F { for (auto& n : a) if (run(n, c).truth) return truth(true); return truth(false); }}},
        {"not", {1, 1, F { return truth(!run(a[0], c).truth); }}},
        {"xor", {1, many, F { bool v = false; for (auto& n : a) v ^= run(n, c).truth; return truth(v); }}},
        {"greater", {2, 2, F { return truth(number(c, a, 0) > number(c, a, 1)); }}},
        {"strcmp", {2, 2, F { return compare(c, a, false); }}},
        {"stricmp", {2, 2, F { return compare(c, a, true); }}},
        {"longer", {2, 2, F { return truth(decode(text(c, a, 0)).size() > decode(text(c, a, 1)).size()); }}},

        // Choices
        {"if", {2, 3, F { return branch(run(a[0], c).truth, c, a, 1); }}},
        {"if2", {2, 2, F { Value v = run(a[0], c); return v.truth ? v : run(a[1], c); }}},
        {"if3", {1, many, F { for (size_t i = 0; i + 1 < a.size(); ++i) if (Value v = run(a[i], c); v.truth) return v; return run(a.back(), c); }}},
        {"ifequal", {3, 4, F { return branch(number(c, a, 0) == number(c, a, 1), c, a, 2); }}},
        {"ifgreater", {3, 4, F { return branch(number(c, a, 0) > number(c, a, 1), c, a, 2); }}},
        {"iflonger", {3, 4, F { return branch((long long)decode(text(c, a, 0)).size() > number(c, a, 1), c, a, 2); }}},
        {"select", {2, many, F { const long long n = number(c, a, 0); return n >= 1 && n < (long long)a.size() ? run(a[size_t(n)], c) : Value{}; }}},

        // Text
        {"upper", {1, 1, F { return onText(c, a, [](auto& s) { for (char32_t& x : s) x = upper(x); }); }}},
        {"lower", {1, 1, F { return onText(c, a, [](auto& s) { for (char32_t& x : s) x = lower(x); }); }}},
        {"caps", {1, 1, F { return words(c, a, true); }}},
        {"caps2", {1, 1, F { return words(c, a, false); }}},
        {"ascii", {1, 1, F {
            const Value v = run(a[0], c);
            std::u32string s = decode(withoutAccents(v.text));
            for (char32_t& x : s) if (x >= 0x80) x = '?';
            return {encode(s), v.truth};
        }}},
        {"ansi", {1, 1, F { // only what Windows' Western code page has
            const Value v = run(a[0], c);
            std::string out;
            for (const char32_t x : decode(v.text)) {
                constexpr std::u32string_view more = U"\u20ac\u201a\u0192\u201e\u2026\u2020\u2021\u02c6\u2030\u0160\u2039\u0152\u017d\u2018\u2019\u201c\u201d\u2022\u2013\u2014\u02dc\u2122\u0161\u203a\u0153\u017e\u0178";
                const auto kept = [&](char32_t k) { return k < 0x80 || (k >= 0xA0 && k <= 0xFF) || more.find(k) != more.npos; };
                const std::string one = encode(std::u32string(1, x));
                const std::u32string plain = kept(x) ? std::u32string(1, x) : decode(withoutAccents(one));
                out += std::all_of(plain.begin(), plain.end(), kept) ? encode(plain) : "?";
            }
            return {out, v.truth};
        }}},
        {"left", {2, 2, F { const long long n = number(c, a, 1); return onText(c, a, [n](auto& s) { s = cutTo(std::move(s), n); }); }}},
        {"cut", {2, 2, F { const long long n = number(c, a, 1); return onText(c, a, [n](auto& s) { s = cutTo(std::move(s), n); }); }}},
        {"right", {2, 2, F { const auto n = size_t(clamp(number(c, a, 1))); return onText(c, a, [n](auto& s) { if (s.size() > n) s.erase(0, s.size() - n); }); }}},
        {"substr", {3, 3, F { // from and to count from 1, both included
            const long long from = std::max(1LL, clamp(number(c, a, 1))), to = clamp(number(c, a, 2));
            return onText(c, a, [=](auto& s) { s = from > to || size_t(from) > s.size() ? U"" : s.substr(size_t(from - 1), size_t(to - from + 1)); });
        }}},
        {"insert", {3, 3, F {
            const std::u32string what = decode(text(c, a, 1));
            const auto at = size_t(clamp(number(c, a, 2)));
            return onText(c, a, [&](auto& s) { s.insert(std::min(at, s.size()), what); });
        }}},
        {"repeat", {2, 2, F {
            const long long n = clamp(number(c, a, 1));
            const Value v = run(a[0], c);
            Value out{"", v.truth};
            for (long long i = 0; i < n && out.text.size() + v.text.size() <= kLimit && !v.text.empty(); ++i) out.text += v.text;
            return out;
        }}},
        {"replace", {3, many, F {
            Value v = run(a[0], c);
            for (size_t i = 1; i + 1 < a.size(); i += 2) {
                const std::string from = text(c, a, i), to = text(c, a, i + 1);
                if (from.empty()) continue;
                for (size_t at = 0; (at = v.text.find(from, at)) != v.text.npos && v.text.size() < kLimit; at += to.size()) v.text.replace(at, from.size(), to);
            }
            return v;
        }}},
        {"trim", {1, 1, F { return onText(c, a, [](auto& s) { s.erase(0, std::min(s.find_first_not_of(U' '), s.size())); while (!s.empty() && s.back() == ' ') s.pop_back(); }); }}},
        {"pad", {2, 3, F { return pad(c, a, false, false); }}},
        {"pad_right", {2, 3, F { return pad(c, a, false, true); }}},
        {"padcut", {2, 3, F { return pad(c, a, true, false); }}},
        {"padcut_right", {2, 3, F { return pad(c, a, true, true); }}},
        {"num", {2, 2, F {
            const Value v = run(a[0], c);
            const long long n = toInteger(v.text);
            std::string digits = std::to_string(n);
            const size_t width = size_t(std::min(clamp(number(c, a, 1)), 200LL)), sign = n < 0;
            if (digits.size() < width) digits.insert(sign, width - digits.size(), '0');
            return {digits, v.truth};
        }}},
        {"hex", {1, 2, F {
            const Value v = run(a[0], c);
            char s[32];
            std::snprintf(s, sizeof s, "%0*llX", a.size() > 1 ? int(std::min(clamp(number(c, a, 1)), 16LL)) : 0, toInteger(v.text));
            return {s, v.truth};
        }}},
        {"roman", {1, 1, F { const Value v = run(a[0], c); return {roman(toInteger(v.text)), v.truth}; }}},
        {"abbr", {1, 2, F { // first characters of the words; optionally only for text longer than that
            const Value v = run(a[0], c);
            const std::u32string s = decode(v.text);
            if (a.size() > 1 && (long long)s.size() <= number(c, a, 1)) return v;
            std::u32string out;
            bool inside = false;
            for (const char32_t x : s) {
                if (x == '[' || x == ']') { out += x; inside = false; continue; }
                if (x == ' ' || x == '/' || x == '(' || x == ')') { inside = false; continue; }
                if (!inside && isLetterOrDigit(x)) { out += x; inside = true; }
            }
            return {encode(out), v.truth};
        }}},
        {"stripprefix", {1, many, F { return prefix(c, a, false); }}},
        {"swapprefix", {1, many, F { return prefix(c, a, true); }}},
        {"longest", {1, many, F { return longestOf(c, a, true); }}},
        {"shortest", {1, many, F { return longestOf(c, a, false); }}},
        {"len", {1, 1, F { const Value v = run(a[0], c); return result((long long)decode(v.text).size(), v.truth); }}},
        {"len2", {1, 1, F { const Value v = run(a[0], c); long long n = 0; for (const char32_t x : decode(v.text)) n += columns(x); return result(n, v.truth); }}},
        {"strchr", {2, 2, F { return find(c, a, true, false); }}},
        {"strrchr", {2, 2, F { return find(c, a, true, true); }}},
        {"strstr", {2, 2, F { return find(c, a, false, false); }}},
        {"rot13", {1, 1, F { return onText(c, a, [](auto& s) { for (char32_t& x : s) { if ((x | 32) >= 'a' && (x | 32) <= 'z') x = (x & ~31u) + ((x & 31) - 1 + 13) % 26 + 1; } }); }}},
        {"crc32", {1, 1, F { const Value v = run(a[0], c); return result(crc32(v.text), v.truth); }}},
        {"char", {1, 1, F { const long long n = number(c, a, 0); const auto x = char32_t(n); return n > 0 && n <= 0x10FFFF && !(n >= 0xD800 && n < 0xE000) ? Value{encode(std::u32string_view(&x, 1)), false} : Value{}; }}},
        {"crlf", {0, 0, [](Context&, const Nodes&) -> Value { return {"\r\n", false}; }}},
        {"tab", {0, 1, F { return {std::string(a.empty() ? 1 : size_t(clamp(number(c, a, 0))), '\t'), false}; }}},
        {"fix_eol", {1, 2, F { // for places that show a single line
            Value v = run(a[0], c);
            const size_t at = v.text.find_first_of("\r\n");
            if (at != v.text.npos) v.text = v.text.substr(0, at) + (a.size() > 1 ? text(c, a, 1) : " (...)");
            return v;
        }}},
        {"progress", {5, 5, F { return progress(c, a, false); }}},
        {"progress2", {5, 5, F { return progress(c, a, true); }}},

        // Colours, where they can be shown. They count as false, so that [...] is not shown for them alone
        {"rgb", {0, 6, F {
            if (!coloured(c)) return {};
            const auto one = [&](size_t i) { return part(c, a, i, 255) | part(c, a, i + 1, 255) << 8 | part(c, a, i + 2, 255) << 16; };
            if (a.size() >= 6) return {write({one(0), one(3)}), false};
            return {a.size() >= 3 ? write({one(0), {}}) : "\3\3", false};
        }}},
        {"hsl", {0, 3, F {
            if (!coloured(c)) return {};
            return {a.size() == 3 ? write({fromHsl(part(c, a, 0, 240) / 240.0, part(c, a, 1, 240) / 240.0, part(c, a, 2, 240) / 240.0), {}}) : "\3\3", false};
        }}},
        {"blend", {4, 4, F {
            if (!coloured(c)) return {};
            const std::string first = text(c, a, 0);
            const auto x = readColour(first), y = readColour(text(c, a, 1));
            return {x && y ? write(mix(*x, *y, number(c, a, 2), number(c, a, 3))) : first, false};
        }}},
        {"transition", {3, 3, F {
            const Value v = run(a[0], c);
            if (!coloured(c)) return v;
            const auto x = readColour(text(c, a, 1)), y = readColour(text(c, a, 2));
            if (!x || !y || v.text.find('\3') != v.text.npos) return v;
            const std::u32string s = decode(v.text);
            Value out{"", v.truth};
            for (size_t i = 0; i < s.size() && out.text.size() < kLimit; ++i) out.text += write(mix(*x, *y, (long long)i, (long long)s.size() - 1)) + encode(std::u32string_view(&s[i], 1));
            return out;
        }}},

        {"offset_colour", {3, 3, F { // each part goes towards the other colour by so much, but not beyond it
            if (!coloured(c)) return {};
            const std::string first = text(c, a, 0);
            const auto x = readColour(first), y = readColour(text(c, a, 1));
            if (!x || !y) return {first, false};
            const int by = int(std::clamp<long long>(number(c, a, 2), 0, 255));
            uint32_t out = 0;
            for (int shift = 0; shift < 24; shift += 8) {
                const int from = x->usual >> shift & 255, to = y->usual >> shift & 255;
                out |= uint32_t(from < to ? std::min(from + by, to) : std::max(from - by, to)) << shift;
            }
            return {write({out, {}}), false};
        }}},
        {"calculate_blend_target", {1, 1, F {
            if (!coloured(c)) return {};
            const auto x = readColour(text(c, a, 0));
            if (!x) return {};
            return {write({(x->usual & 255) + (x->usual >> 8 & 255) + (x->usual >> 16 & 255) >= 3 * 128 ? 0u : 0xFFFFFFu, {}}), false};
        }}},
        {"set_style", {1, many, F {
            if (!c.extra || !c.extra(TitleFormat::kStyles)) return {};
            std::string out = TitleFormat::kStyles;
            for (size_t i = 0; i < a.size(); ++i) out += (i ? "\5" : "") + text(c, a, i);
            return {out + TitleFormat::kStyles, false};
        }}},

        {"set_font", {1, 3, F { return font(c, a, 'f'); }}},
        {"set_format", {1, many, F { return font(c, a, 's'); }}},
        {"reset_font", {0, 0, F { return font(c, a, 'r'); }}},
        {"reset_format", {0, 0, F { return font(c, a, 'r'); }}},

        // Paths
        {"filename", {1, 1, F { const Value v = run(a[0], c); return {pathPart(v.text, "name"), v.truth}; }}},
        {"ext", {1, 1, F { const Value v = run(a[0], c); return {pathPart(v.text, "extension"), v.truth}; }}},
        {"directory_path", {1, 1, F { const Value v = run(a[0], c); return {pathPart(v.text, "directory"), v.truth}; }}},
        {"directory", {1, 2, F { // the folder's name, or that of the folder n levels up
            const Value v = run(a[0], c);
            std::string p = v.text;
            for (long long i = a.size() > 1 ? std::min(clamp(number(c, a, 1)), 4096LL) : 1; i > 0; --i) p = pathPart(p, "directory");
            return {p.substr(p.rfind('/') + 1), v.truth};
        }}},

        // Dates
        {"year", {1, 1, F { return datePart(c, a, 0, 4); }}},
        {"month", {1, 1, F { return datePart(c, a, 5, 2); }}},
        {"day_of_month", {1, 1, F { return datePart(c, a, 8, 2); }}},
        {"date", {1, 1, F { return datePart(c, a, 0, 10); }}},
        {"time", {1, 1, F { return datePart(c, a, 11, 8); }}},

        // The file's tags as they are, without fallbacks
        {"meta", {1, 2, F {
            const auto v = meta(c, a);
            if (a.size() > 1) { const long long n = number(c, a, 1); return n >= 0 && n < (long long)v.size() ? Value{v[size_t(n)], true} : Value{}; }
            std::string out;
            for (size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + v[i];
            return {out, !v.empty()};
        }}},
        {"meta_sep", {2, 3, F {
            const auto v = meta(c, a);
            const std::string between = text(c, a, 1), last = a.size() > 2 ? text(c, a, 2) : between;
            std::string out;
            for (size_t i = 0; i < v.size(); ++i) out += (i == 0 ? "" : i + 1 == v.size() ? last : between) + v[i];
            return {out, !v.empty()};
        }}},
        {"meta_num", {1, 1, F { const auto n = meta(c, a).size(); return result((long long)n, n > 0); }}},
        {"meta_test", {1, many, F { for (auto& n : a) if (!c.track.has(lower(run(n, c).text))) return truth(false); return {"1", true}; }}},
        {"channels", {0, 0, [](Context& c, const Nodes&) -> Value { return trackField(c.track, "channels"); }}},
        {"info", {1, 1, F { const auto s = c.track.information(lower(text(c, a, 0))); return s ? Value{std::string(*s), true} : Value{}; }}},

        // Variables
        {"put", {2, 2, F { Value v = run(a[1], c); c.variables[text(c, a, 0)] = v.text; return v; }}},
        {"puts", {2, 2, F { const Value v = run(a[1], c); c.variables[text(c, a, 0)] = v.text; return truth(v.truth); }}},
        {"get", {1, 1, F { const auto i = c.variables.find(text(c, a, 0)); return i == c.variables.end() ? Value{} : Value{i->second, !i->second.empty()}; }}},
    };
#undef F
    return all;
}

// Names that the original once had and still takes, as in the column "Length" of Columns UI
std::string_view newName(std::string_view old) {
    static constexpr std::pair<std::string_view, std::string_view> all[] = {
        {"_length", "length"}, {"_time_total", "length"}, {"_length_seconds", "length_seconds"}, {"_time_total_seconds", "length_seconds"},
        {"_time_elapsed", "playback_time"}, {"_time_elapsed_seconds", "playback_time_seconds"},
        {"_time_remaining", "playback_time_remaining"}, {"_time_remaining_seconds", "playback_time_remaining_seconds"}, {"_filesize", "filesize"}};
    if (!old.starts_with('_')) return {};
    for (auto& [name, now] : all) if (name == old) return now;
    return {};
}

Value field(std::string_view name, Context& c) {
    if (c.extra) if (auto v = c.extra(name)) return *v;
    if (const auto now = newName(name); !now.empty()) if (const Value v = trackField(c.track, name); !v.truth) return field(now, c); // unless there is a tag of that name
    return trackField(c.track, name);
}

Value run(const Node& n, Context& c) {
    switch (n.kind) {
    case Node::Kind::Text: return {n.text, false};
    case Node::Kind::Field: return field(n.text, c);
    case Node::Kind::Call: return static_cast<const Function*>(n.function)->call(c, n.children);
    default: break;
    }
    Value out;
    for (auto& child : n.children) {
        const Value v = run(child, c);
        if (out.text.size() < kLimit) out.text += v.text;
        out.truth = out.truth || v.truth;
    }
    return n.kind == Node::Kind::Optional && !out.truth ? Value{} : out;
}

struct SyntaxError {};

class Parser {
    std::string_view s_;
    size_t at_ = 0;
    int depth_ = 0;

    static std::string withoutComments(std::string_view s) {
        std::string out;
        for (size_t at = 0; at < s.size();) {
            const size_t end = std::min(s.find('\n', at), s.size());
            const std::string_view line = s.substr(at, end - at);
            if (line.substr(0, 2) != "//") out += line;
            at = end + 1;
        }
        std::erase(out, '\r');
        return out;
    }

    // Until one of the characters in end, which stays unread; or the end of the text if end is empty.
    Node sequence(std::string_view end) {
        if (++depth_ > kDepth) throw SyntaxError{};
        Node all{Node::Kind::Sequence, "", nullptr, {}};
        const auto literal = [&](std::string_view t) {
            if (all.children.empty() || all.children.back().kind != Node::Kind::Text) all.children.push_back({Node::Kind::Text, "", nullptr, {}});
            all.children.back().text += t;
        };
        for (;;) {
            if (at_ == s_.size()) { if (!end.empty()) throw SyntaxError{}; break; }
            const char c = s_[at_];
            if (end.find(c) != end.npos) break;
            ++at_;
            if (c == '\'') {
                const size_t close = s_.find('\'', at_);
                if (close == s_.npos) throw SyntaxError{};
                literal(close == at_ ? "'" : s_.substr(at_, close - at_));
                at_ = close + 1;
            } else if (c == '%') {
                const size_t close = s_.find('%', at_);
                if (close == s_.npos) throw SyntaxError{};
                if (close == at_) literal("%");
                else all.children.push_back({Node::Kind::Field, lower(s_.substr(at_, close - at_)), nullptr, {}});
                at_ = close + 1;
            } else if (c == '$') {
                if (at_ < s_.size() && s_[at_] == '$') { ++at_; literal("$"); continue; }
                all.children.push_back(call());
            } else if (c == '[') {
                Node inner = sequence("]");
                ++at_;
                Node optional{Node::Kind::Optional, "", nullptr, {}};
                optional.children.push_back(std::move(inner));
                all.children.push_back(std::move(optional));
            } else if (c == ']') {
                throw SyntaxError{};
            } else {
                literal(std::string_view(&s_[at_ - 1], 1));
            }
        }
        --depth_;
        if (all.children.size() == 1) { Node only = std::move(all.children[0]); return only; }
        return all;
    }

    Node call() {
        const size_t start = at_;
        while (at_ < s_.size() && (isalnum(uint8_t(s_[at_])) || s_[at_] == '_')) ++at_;
        const std::string name = lower(s_.substr(start, at_ - start));
        if (at_ == s_.size() || s_[at_] != '(') throw SyntaxError{};
        ++at_;
        Nodes arguments;
        if (at_ < s_.size() && s_[at_] == ')') ++at_;
        else for (;;) {
            arguments.push_back(sequence(",)"));
            if (s_[at_++] == ')') break;
        }
        const auto f = functions().find(name);
        if (f == functions().end()) return {Node::Kind::Text, "[UNKNOWN FUNCTION]", nullptr, {}};
        if (arguments.size() < f->second.least || arguments.size() > f->second.most) {
            std::string upperName = name;
            for (char& c : upperName) c = char(toupper(uint8_t(c)));
            return {Node::Kind::Text, "[INVALID $" + upperName + " SYNTAX]", nullptr, {}};
        }
        return {Node::Kind::Call, name, &f->second, std::move(arguments)};
    }

public:
    static Node parse(std::string_view source) {
        const std::string clean = withoutComments(source);
        Parser p;
        p.s_ = clean;
        try { return p.sequence(""); }
        catch (const SyntaxError&) { return {Node::Kind::Text, "[SYNTAX ERROR IN FORMATTING STRING]", nullptr, {}}; }
    }
};

} // namespace

TitleFormat::TitleFormat(std::string_view source) : root_(std::make_shared<const Node>(Parser::parse(source))) {}

Value TitleFormat::evaluate(const Track& track, const Extra& extra) const {
    Context c{track, extra, {}};
    return run(*root_, c);
}

} // namespace lv::core
