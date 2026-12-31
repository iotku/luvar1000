// Stands in for third_party/panels_ui/src/update/updater.h, which NavidromeMenus.cpp includes to describe the component to an
// updater. There is none here, so nobody asks for it
#pragma once
#include <SDK/foobar2000.h>
#include <string>

namespace pui::update {
struct Host { // in the order that NavidromeMenus.cpp fills it in
    const char* component;
    GUID menu, check, automatic;
    const char* (*translate)(const char*);
    void (*log)(bool warning, const std::string& text);
};
const Host& host();
} // namespace pui::update
