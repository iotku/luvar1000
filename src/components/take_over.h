// The first start of a native component that somebody has used under Wine before: it goes on with those settings
#pragma once
#include "components.h"

namespace lv::components {

struct TakenOver {
    bool any = false;                  // there were settings
    std::vector<std::string> unclear;  // of them, what has a folder of Windows that is not known here
};
// Copies them, those that the native one has already stay. The version for Windows keeps its own, as each may be used again. Only for components
// that are known to keep the same settings on both. settings: the folder of workerOptions(). Throws std::runtime_error if they cannot be saved
TakenOver takeOver(const std::string& name, const std::string& settings, const std::string& winePrefix);

} // namespace lv::components
