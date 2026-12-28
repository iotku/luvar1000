// Precompiled header shared across worker translation units (CMake & MSBuild).
#pragma once
#include <SDK/foobar2000.h>
#include <SDK/advconfig.h>
// SDK/component.h has no include guard, so leave it out of the PCH.
#include <SDK/contextmenu.h>
#include <SDK/filesystem.h>
#include <SDK/input.h>
#include <SDK/library_manager.h>
#include <SDK/menu.h>
#include <SDK/metadb_handle.h>
#include <SDK/play_callback.h>
#include <SDK/preferences_page.h>
#include <SDK/titleformat.h>
#include <SDK/ui_element.h>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
