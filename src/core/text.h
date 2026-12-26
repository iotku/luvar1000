// Text handling that does not depend on the user's locale. All strings are UTF-8.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace lv::core {

std::u32string decode(std::string_view utf8); // bad bytes become U+FFFD
std::string encode(std::u32string_view text);

char32_t upper(char32_t c);
char32_t lower(char32_t c);
bool isLetterOrDigit(char32_t c);
int columns(char32_t c); // on screen: 2 for East Asian wide characters, 0 for combining marks

std::string lower(std::string_view s);
std::string withoutAccents(std::string_view s); // "Café" -> "Cafe"; other characters stay
std::string fold(std::string_view s);           // for searching: no case, no accents

// The scheme of an address in lower case; icy:// and shout:// are http://. The rest, and what is no address, stays as it is
std::string normalAddress(std::string s);

long long toInteger(std::string_view s); // leading number, 0 if none; saturates

} // namespace lv::core
