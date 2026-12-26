// What a DSP or decoder of our own is made of. This is all that a plugin sees of the player: no Qt, no FFmpeg, no
// other plugin. docs/native-plugins.md explains how to write one.
#pragma once
#include "audio/source.h"
#include "bridge/processor.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace lv::native {

// One thing that the user can set. The player makes the window from these.
struct Setting {
    enum class Kind { Number, Choice, Switch, Text };
    Kind kind = Kind::Number;
    std::string id;           // in saved settings, so it must never change
    std::string label;
    std::string usual;        // what it is at first
    double least = 0, most = 0, step = 1; // Number
    std::string unit{};                   // Number, such as " dB"
    std::vector<std::string> choices{};   // Choice; the value is one of them
    std::string files{};                  // Text: patterns of files that it can be loaded from, such as "*.txt"; none if empty
    std::string hint{};                   // Text: shown while it is empty

    static Setting number(std::string id, std::string label, double usual, double least, double most, double step = 1, std::string unit = "");
    static Setting choice(std::string id, std::string label, std::vector<std::string> choices, size_t usual = 0);
    static Setting onOff(std::string id, std::string label, bool usual = false);
    static Setting text(std::string id, std::string label, std::string files = "", std::string hint = "");
};

// The values of all settings of a plugin. Whatever they came from, each is one that its Setting allows.
class Settings {
public:
    Settings() = default;
    explicit Settings(const std::vector<Setting>& all); // the usual ones
    static Settings from(const bridge::Bytes& preset, const std::vector<Setting>& all); // the usual ones for what is missing or makes no sense
    bridge::Bytes preset() const;

    double number(const std::string& id) const;
    bool on(const std::string& id) const { return text(id) == "1"; }
    const std::string& text(const std::string& id) const; // of any kind. Throws std::out_of_range if there is none
    void set(const Setting& setting, const std::string& value); // ignored if it makes no sense
    void set(const Setting& setting, double value);
    bool operator==(const Settings&) const = default;

private:
    std::map<std::string, std::string> values_;
};

class Dsp : public bridge::Processor {
public:
    virtual void set(const Settings&) {} // from any thread, while process() runs in another
};

struct DspPlugin {
    std::string name;  // for the user
    std::string about; // what it does, whose work it uses and under which license
    std::vector<Setting> settings{}; // in the order in which they are shown; none: it has no window
    std::function<std::unique_ptr<Dsp>(const Settings&)> make;
    std::function<std::string(const Settings&)> problem{}; // why these cannot be used, or empty. Only for texts
    bool keepsLength = true; // as much audio comes out as goes in
    std::string id{}; // its folder's name; filled in for it
};

struct DecoderPlugin {
    std::string name;
    std::string about;
    std::vector<std::string> extensions; // lower case, without the dot
    // Throws audio::Error if it cannot be played. info() is complete from the start
    std::function<std::unique_ptr<audio::Source>(const audio::Track&)> open;
    std::string id{};
};

} // namespace lv::native

// The one thing that plugin.cpp has to define, with the folder's name but _ for -:
//   LUVAR_DSP(parametric_eq) { return {.name = "...", ...}; }
#define LUVAR_DSP(id) namespace lv::native { DspPlugin dsp_##id(); } lv::native::DspPlugin lv::native::dsp_##id()
#define LUVAR_DECODER(id) namespace lv::native { DecoderPlugin decoder_##id(); } lv::native::DecoderPlugin lv::native::decoder_##id()
