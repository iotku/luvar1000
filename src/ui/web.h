// What components ask servers for, such as lyrics
#pragma once
#include "bridge/protocol.h"

#include <functional>

namespace lv::ui {

// Fills in the answer to a question of the kind Web, also if the server refuses. With the proxy and the check of certificates
// that are set in the preferences. Throws audio::Error if there is no answer. In any thread, which waits
void askServer(const bridge::SourceQuestion& question, bridge::SourceAnswer& answer, const std::function<bool()>& unwanted);

} // namespace lv::ui
