// Reads the ZIP files that components are packed in.
#pragma once
#include <string>

namespace lv::components {

// Into an existing folder; nothing is ever written outside it. Throws std::runtime_error, possibly
// after some files were written.
void unpackZip(const std::string& file, const std::string& folder);

} // namespace lv::components
