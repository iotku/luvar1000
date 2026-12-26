#include "native.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace lv::native {

static std::string written(double v) { // the shortest that reads back the same, in any locale
    char b[40];
    return {b, std::to_chars(b, b + sizeof b, v == 0 ? 0 : v).ptr};
}
static bool readNumber(const std::string& s, double& v) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc() && r.ptr == s.data() + s.size() && std::isfinite(v);
}

Setting Setting::number(std::string id, std::string label, double usual, double least, double most, double step, std::string unit) {
    Setting s;
    s.id = std::move(id); s.label = std::move(label); s.usual = written(usual);
    s.least = least; s.most = most; s.step = step; s.unit = std::move(unit);
    return s;
}
Setting Setting::choice(std::string id, std::string label, std::vector<std::string> choices, size_t usual) {
    Setting s;
    s.kind = Kind::Choice;
    s.id = std::move(id); s.label = std::move(label); s.usual = choices.at(usual); s.choices = std::move(choices);
    return s;
}
Setting Setting::onOff(std::string id, std::string label, bool usual) {
    Setting s;
    s.kind = Kind::Switch;
    s.id = std::move(id); s.label = std::move(label); s.usual = usual ? "1" : "0";
    return s;
}
Setting Setting::text(std::string id, std::string label, std::string files, std::string hint) {
    Setting s;
    s.kind = Kind::Text;
    s.id = std::move(id); s.label = std::move(label); s.files = std::move(files); s.hint = std::move(hint);
    return s;
}

Settings::Settings(const std::vector<Setting>& all) { for (auto& s : all) values_[s.id] = s.usual; }
void Settings::set(const Setting& s, const std::string& value) {
    double v;
    switch (s.kind) {
    case Setting::Kind::Number: if (readNumber(value, v)) set(s, v); return;
    case Setting::Kind::Choice: if (std::find(s.choices.begin(), s.choices.end(), value) == s.choices.end()) return; break;
    case Setting::Kind::Switch: if (value != "0" && value != "1") return; break;
    case Setting::Kind::Text: if (value.size() > 1 << 20) return; break;
    }
    values_[s.id] = value;
}
void Settings::set(const Setting& s, double value) { if (std::isfinite(value)) values_[s.id] = written(std::clamp(value, s.least, s.most)); }
const std::string& Settings::text(const std::string& id) const { return values_.at(id); }
double Settings::number(const std::string& id) const {
    double v = 0;
    readNumber(text(id), v);
    return v;
}

// A line for each: its name, "=" and the value, in which \ and line breaks are escaped
bridge::Bytes Settings::preset() const {
    std::string out;
    for (auto& [id, value] : values_) {
        out += id + "=";
        for (char c : value) if (c == '\n') out += "\\n"; else if (c == '\\') out += "\\\\"; else out += c;
        out += '\n';
    }
    return {out.begin(), out.end()};
}
Settings Settings::from(const bridge::Bytes& preset, const std::vector<Setting>& all) {
    Settings out(all);
    const std::string s(preset.begin(), preset.end());
    for (size_t at = 0; at < s.size();) {
        const size_t end = std::min(s.find('\n', at), s.size()), equals = s.find('=', at);
        if (equals < end) {
            const auto known = std::find_if(all.begin(), all.end(), [&](auto& x) { return s.compare(at, equals - at, x.id) == 0; });
            std::string value;
            for (size_t i = equals + 1; i < end; ++i) {
                if (s[i] == '\\' && i + 1 < end) value += s[++i] == 'n' ? '\n' : s[i];
                else value += s[i];
            }
            if (known != all.end()) out.set(*known, value);
        }
        at = end + 1;
    }
    return out;
}

} // namespace lv::native
