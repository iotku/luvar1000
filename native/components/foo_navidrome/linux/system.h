// What the core asks the system for, and dialogs
#pragma once
#include <SDK/foobar2000.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lv {
std::string systemVersion();
}
namespace lv::navidrome {
std::string language_from(std::string_view environment); // variables as in /proc/self/environ. "pt-BR", or "" for none
std::vector<int> collation_ranks(const std::vector<std::string>& keys, const char* locale);

// Shows a dialog with one text and calls then() in the main thread if the user says OK
void ask_text(const std::string& title, const std::string& label, const std::string& value, std::function<void(std::string)> then);
void ask_folder(const std::string& title, const std::string& value, std::function<void(std::string)> then);
void ask_yes(const std::string& title, const std::string& question, std::function<void()> then);
void show_text(const std::string& title, const std::string& label, const std::string& text); // to read and copy
void show_window(const GUID& which);
void reload_browsers(); // browser.cpp: open ones start again. Any thread
} // namespace lv::navidrome
