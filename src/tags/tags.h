// Readers for the tag formats that audio files share: ID3v2, ID3v1 and APEv2.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lv::tags {

// UTF-8 names and values. Names are lower case ("album artist"); a name with several values repeats.
using Fields = std::vector<std::pair<std::string, std::string>>;

// Each returns nothing if the data is not such a tag. A damaged tag gives the fields before the damage.
std::optional<Fields> parseId3v2(const uint8_t* data, size_t size);
std::optional<Fields> parseId3v1(const uint8_t* data, size_t size); // the last 128 bytes of the file

constexpr size_t kId3v2HeaderSize = 10, kId3v1Size = 128, kApeFooterSize = 32;

size_t id3v2Size(const uint8_t* header); // whole tag, including the header; 0 if there is none

struct ApeFooter { uint32_t size, items; }; // size covers the items and the footer
std::optional<ApeFooter> parseApeFooter(const uint8_t* footer);
Fields parseApeItems(const uint8_t* data, size_t size, uint32_t items);

} // namespace lv::tags
