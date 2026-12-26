#include "text.h"

#include <climits>
#include <clocale>
#include <cstdint>
#include <cwchar>
#include <cwctype>
#ifdef __APPLE__
#include <xlocale.h>
#endif

namespace lv::core {
namespace {

#ifdef _WIN32 // for components
using locale_t = _locale_t;
wint_t towupper_l(wint_t c, locale_t l) { return _towupper_l(c, l); }
wint_t towlower_l(wint_t c, locale_t l) { return _towlower_l(c, l); }
int iswalnum_l(wint_t c, locale_t l) { return _iswalnum_l(c, l); }
locale_t unicode() {
    static const locale_t l = _create_locale(LC_CTYPE, ".UTF-8");
    return l;
}
constexpr char32_t kLast = 0xFFFF; // that these take
#else
constexpr char32_t kLast = 0x10FFFF;
locale_t unicode() {
    static const locale_t l = [] {
        for (const char* name : {"C.UTF-8", "en_US.UTF-8"})
            if (locale_t found = newlocale(LC_CTYPE_MASK, name, nullptr)) return found;
        return newlocale(LC_CTYPE_MASK, "C", nullptr);
    }();
    return l;
}
#endif

// Base letters of U+00C0 to U+017F; a space where there is no single one.
constexpr char kBase[] =
    "AAAAAA CEEEEIIII" "DNOOOOO OUUUUY  " "aaaaaa ceeeeiiii" "dnooooo ouuuuy y"
    "AaAaAaCcCcCcCcDd" "DdEeEeEeEeEeGgGg" "GgGgHhHhIiIiIiIi" "Ii  JjKk LlLlLlL"
    "lLlNnNnNnn  OoOo" "Oo  RrRrRrSsSsSs" "SsTtTtTtUuUuUuUu" "UuUuWwYyYZzZzZzs";

const char* ligature(char32_t c) {
    switch (c) {
    case 0xC6: return "AE"; case 0xE6: return "ae"; case 0xDF: return "ss"; case 0xDE: return "Th"; case 0xFE: return "th";
    case 0x132: return "IJ"; case 0x133: return "ij"; case 0x152: return "OE"; case 0x153: return "oe";
    case 0x2018: case 0x2019: return "'"; case 0x201C: case 0x201D: return "\""; case 0x2010: case 0x2013: case 0x2014: return "-";
    case 0x2026: return "...";
    default: return nullptr;
    }
}

} // namespace

std::u32string decode(std::string_view s) {
    std::u32string out;
    for (size_t i = 0; i < s.size();) {
        const auto c = uint8_t(s[i]);
        const size_t length = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        char32_t v = length == 1 ? c : c & (0x7F >> length);
        bool good = length && i + length <= s.size();
        for (size_t k = 1; good && k < length; ++k) {
            good = (uint8_t(s[i + k]) & 0xC0) == 0x80;
            v = v << 6 | (uint8_t(s[i + k]) & 0x3F);
        }
        good = good && !(length == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) && !(length == 4 && (v < 0x10000 || v > 0x10FFFF));
        out += good ? v : 0xFFFD;
        i += good ? length : 1;
    }
    return out;
}

std::string encode(std::u32string_view text) {
    std::string out;
    for (const char32_t c : text) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 63)); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
    }
    return out;
}

char32_t upper(char32_t c) { return c < 0x80 ? (c >= 'a' && c <= 'z' ? c - 32 : c) : c > kLast ? c : char32_t(towupper_l(wint_t(c), unicode())); }
char32_t lower(char32_t c) { return c < 0x80 ? (c >= 'A' && c <= 'Z' ? c + 32 : c) : c > kLast ? c : char32_t(towlower_l(wint_t(c), unicode())); }
bool isLetterOrDigit(char32_t c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return c <= kLast && iswalnum_l(wint_t(c), unicode()) != 0;
}

int columns(char32_t c) {
    if (c >= 0x300 && c < 0x370) return 0;
    const bool wide = (c >= 0x1100 && c < 0x1160) || (c >= 0x2E80 && c < 0xA4D0 && c != 0x303F) || (c >= 0xAC00 && c < 0xD7A4) ||
                      (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE70) || (c >= 0xFF00 && c < 0xFF61) ||
                      (c >= 0xFFE0 && c < 0xFFE7) || (c >= 0x1F300 && c < 0x1F650) || (c >= 0x20000 && c < 0x40000);
    return wide ? 2 : 1;
}

std::string lower(std::string_view s) {
    std::u32string t = decode(s);
    for (char32_t& c : t) c = lower(c);
    return encode(t);
}

std::string withoutAccents(std::string_view s) {
    std::string out;
    for (const char32_t c : decode(s)) {
        if (const char* text = ligature(c)) out += text;
        else if (c >= 0xC0 && c < 0x180 && kBase[c - 0xC0] != ' ') out += kBase[c - 0xC0];
        else if (c < 0x300 || c >= 0x370) out += encode(std::u32string_view(&c, 1)); // not combining marks
    }
    return out;
}

std::string fold(std::string_view s) {
    std::string out(s);
    bool plain = true;
    for (char& c : out) {
        plain &= uint8_t(c) < 0x80;
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return plain ? out : lower(withoutAccents(s)); // which takes ten times as long
}

std::string normalAddress(std::string s) {
    const size_t end = s.find("://");
    if (end < 2 || end == s.npos || s.find('/') < end) return s;
    const std::string scheme = lower(std::string_view(s).substr(0, end));
    return s.replace(0, end, scheme == "icy" || scheme == "shout" ? "http" : scheme);
}

long long toInteger(std::string_view s) {
    size_t i = s.find_first_not_of(" \t");
    if (i == std::string_view::npos) return 0;
    const bool negative = s[i] == '-';
    if (negative || s[i] == '+') ++i;
    long long v = 0;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i) {
        const int digit = s[i] - '0';
        if (v > (LLONG_MAX - digit) / 10) return negative ? LLONG_MIN : LLONG_MAX;
        v = v * 10 + digit;
    }
    return negative ? -v : v;
}

} // namespace lv::core
