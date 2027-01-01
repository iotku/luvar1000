#include "system.h"
#include "luvar_ui.h"
#include "I18n.h"
#include "NavidromeAudioMuse.h"
#include "NavidromeBrowserModel.h"
#include "NavidromeGuids.h"
#include "NavidromeLibraryPlatform.h"
#include <clocale>
#include <cstring>
#include <fstream>
#include <iterator>
#include <langinfo.h>
#include <optional>
#include <wctype.h>

namespace core = navidrome;

namespace lv {
std::string systemVersion() {
    for (const char* path : {"/run/host/os-release", "/etc/os-release"}) { // the first is the real one, seen from a Flatpak
        std::ifstream from(path);
        for (std::string line; std::getline(from, line);) {
            if (!line.starts_with("PRETTY_NAME=")) continue;
            std::string name = line.substr(12);
            if (name.size() >= 2 && (name[0] == '"' || name[0] == '\'')) name = name.substr(1, name.size() - 2);
            if (!name.empty()) return name;
        }
    }
    return "unknown";
}
} // namespace lv

namespace lv::navidrome {
namespace {
std::string environment() { // as this program was started. Unlike getenv(), that is safe in any thread
    std::ifstream from("/proc/self/environ", std::ios::binary);
    return {std::istreambuf_iterator<char>(from), {}};
}
std::string_view variable(std::string_view all, std::string_view name) {
    while (!all.empty()) {
        const std::string_view one = all.substr(0, all.find('\0'));
        if (one.size() > name.size() && one[name.size()] == '=' && one.starts_with(name)) return one.substr(name.size() + 1);
        all.remove_prefix(std::min(one.size() + 1, all.size()));
    }
    return {};
}
std::string_view locale_for(std::string_view all, std::string_view category) {
    for (const std::string_view name : {std::string_view("LC_ALL"), category, std::string_view("LANG")})
        if (const auto value = variable(all, name); !value.empty()) return value;
    return {};
}

// ---- The order of names ----

char32_t next(std::string_view& text) { // the next character of UTF-8. A byte that is not UTF-8 counts by itself
    const auto byte = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char first = byte(0);
    const size_t length = first < 0x80 ? 1 : first >> 5 == 6 ? 2 : first >> 4 == 14 ? 3 : first >> 3 == 30 ? 4 : 1;
    char32_t c = length == 1 ? first : first & (0x7f >> length);
    if (length > text.size()) { text.remove_prefix(1); return first; }
    for (size_t i = 1; i < length; ++i) {
        if ((byte(i) & 0xc0) != 0x80) { text.remove_prefix(1); return first; }
        c = c << 6 | (byte(i) & 0x3f);
    }
    text.remove_prefix(length);
    return c;
}
void append(std::string& to, char32_t c) {
    if (c < 0x80) to += char(c);
    else if (c < 0x800) (to += char(0xc0 | c >> 6)) += char(0x80 | (c & 63));
    else if (c < 0x10000) ((to += char(0xe0 | c >> 12)) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
    else (((to += char(0xf0 | c >> 18)) += char(0x80 | (c >> 12 & 63))) += char(0x80 | (c >> 6 & 63))) += char(0x80 | (c & 63));
}
// The letter without its accent, for small letters from U+00DF to U+017F: all that Latin alphabets need
const char* base_letter(char32_t c) {
    static constexpr const char* first[] = {"ss", "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
        "d", "n", "o", "o", "o", "o", "o", nullptr, "o", "u", "u", "u", "u", "y", "th", "y"};
    static constexpr char second[] = "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkklllllllllln" // U+0100, with ij as i
                                     "nnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    static_assert(sizeof(second) == 0x80 + 1);
    if (c >= 0xdf && c <= 0xff) return first[c - 0xdf];
    if (c == 0x153) return "oe";
    static char letters[26][2];
    static const bool filled = [] { for (int i = 0; i < 26; ++i) letters[i][0] = char('a' + i); return true; }();
    (void)filled;
    if (c >= 0x100 && c <= 0x17f) return letters[second[c - 0x100] - 'a'];
    return nullptr;
}

struct locales {
    locale_t order = nullptr, letters = nullptr;
    explicit locales(const char* name) {
        const std::string_view text = name ? name : "";
        // Without a language, the order would be that of the bytes
        if (!text.empty() && text != "C" && text != "POSIX" && !text.starts_with("C.")) order = newlocale(LC_COLLATE_MASK | LC_CTYPE_MASK, name, nullptr);
        if (order && std::strcmp(nl_langinfo_l(CODESET, order), "UTF-8")) { freelocale(order); order = nullptr; }
        letters = order;
        for (const char* other : {"C.UTF-8", "en_US.UTF-8"})
            if (!letters) letters = newlocale(LC_CTYPE_MASK, other, nullptr);
    }
    ~locales() {
        if (letters && letters != order) freelocale(letters);
        if (order) freelocale(order);
    }
    locales(const locales&) = delete;
    char32_t lower(char32_t c) const {
        if (letters) return char32_t(towlower_l(wint_t(c), letters));
        return c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
};

// Bytes that compare as the names do: small and large letters alike, and numbers by their value
std::string sort_key(std::string_view name, const locales& how) {
    std::string key, text, rest;
    const auto end_text = [&] {
        if (text.empty()) return;
        key += '\3'; // after a number
        if (how.order) {
            std::string sorted(strxfrm_l(nullptr, text.c_str(), 0, how.order) + 1, '\0');
            strxfrm_l(sorted.data(), text.c_str(), sorted.size(), how.order);
            sorted.pop_back();
            key += sorted;
        } else {
            for (std::string_view left = text; !left.empty();) {
                const char32_t c = next(left);
                if (const char* letter = base_letter(c)) key += letter;
                else append(key, c);
            }
            (rest += text) += '\1';
        }
        key += '\1'; // before everything that could follow in a longer name
        text.clear();
    };
    while (!name.empty()) {
        if (name[0] >= '0' && name[0] <= '9') {
            end_text();
            size_t count = 0;
            while (count < name.size() && name[count] >= '0' && name[count] <= '9') ++count;
            size_t zeros = 0;
            while (zeros + 1 < count && name[zeros] == '0') ++zeros;
            key += '\2';
            const size_t digits = std::min<size_t>(count - zeros, 0xffff);
            (key += char(digits >> 8)) += char(digits & 255);
            key += name.substr(zeros, count - zeros);
            name.remove_prefix(count);
        } else if (const char32_t c = next(name)) append(text, how.lower(c));
    }
    end_text();
    return (key += '\0') += rest; // accents decide only between names that are the same without them
}
} // namespace

std::string language_from(std::string_view all) {
    std::string_view name = locale_for(all, "LC_MESSAGES");
    const auto none = [](std::string_view text) { return text.empty() || text == "C" || text == "POSIX" || text.starts_with("C."); };
    if (!none(name)) // a list of languages, which counts unless there are to be no translations
        if (const auto list = variable(all, "LANGUAGE"); !list.empty()) name = list.substr(0, list.find(':'));
    if (none(name)) return {};
    std::string code(name.substr(0, name.find_first_of(".@")));
    for (char& c : code)
        if (c == '_') c = '-';
    return code;
}

std::vector<int> collation_ranks(const std::vector<std::string>& keys, const char* locale) {
    const locales how(locale);
    const auto unique = core::uniqueKeys(keys);
    std::vector<std::string> sorted;
    sorted.reserve(unique.size());
    for (const auto& key : unique) sorted.push_back(sort_key(key, how));
    return core::collationRanksBy(keys, unique, [&](size_t a, size_t b) { return sorted[a].compare(sorted[b]); });
}

// ---- Dialogs ----

namespace {
class small_dialog : public luvar::page_instance {
public:
    small_dialog(luvar::control what, std::string label, std::string value, std::function<void(std::string)> then)
        : what_(what), label_(std::move(label)), value_(std::move(value)), then_(std::move(then)) {}
    void describe(luvar::control_sink& to) override {
        luvar::control c = what_;
        c.id = "value";
        c.label = label_.c_str();
        c.value = value_.c_str();
        to.add(c);
    }
    void changed(const char*, const char* value) override { value_ = value; }
    void pressed(const char*) override {}
    bool has_changes() override { return true; }
    void apply() override {
        // Later, as it may open the next dialog
        if (then_) fb2k::inMainThread([then = std::exchange(then_, nullptr), value = value_] { then(value); });
    }
    void reset() override {}

private:
    const luvar::control what_;
    const std::string label_;
    std::string value_;
    std::function<void(std::string)> then_;
};
void show_small(const std::string& title, luvar::control_kind kind, const std::string& label, const std::string& value, std::function<void(std::string)> then) {
    luvar::control what;
    what.kind = kind;
    luvar::player_windows::ptr windows;
    if (!luvar::player_windows::tryGet(windows)) {
        console::print((title + ": this player cannot show dialogs").c_str());
        return;
    }
    windows->show_dialog(title.c_str(), [&](luvar::window_host::ptr) -> luvar::page_instance::ptr {
        return fb2k::service_new<small_dialog>(what, label, value, std::move(then));
    });
}
} // namespace

void ask_text(const std::string& title, const std::string& label, const std::string& value, std::function<void(std::string)> then) {
    show_small(title, luvar::control_kind::text, label, value, std::move(then));
}
void ask_folder(const std::string& title, const std::string& value, std::function<void(std::string)> then) {
    show_small(title, luvar::control_kind::folder, "", value, std::move(then));
}
void ask_yes(const std::string& title, const std::string& question, std::function<void()> then) {
    show_small(title, luvar::control_kind::note, question, "", [then = std::move(then)](const std::string&) { then(); });
}
void show_text(const std::string& title, const std::string& label, const std::string& text) {
    show_small(title, luvar::control_kind::lines, label, text, nullptr);
}
void show_window(const GUID& which) {
    luvar::player_windows::ptr windows;
    if (luvar::player_windows::tryGet(windows)) windows->show(which);
}

namespace {
// The core wants the answer at once, but dialogs of the player do not stop the component. So the first call shows the dialog
// and says "cancelled", which ends the command. OK runs the command again, and this time there is an answer
std::optional<std::string> g_answer;
} // namespace
} // namespace lv::navidrome

bool navidrome::promptForText(const char* title, const char* label, std::string& text) {
    using namespace lv::navidrome;
    if (g_answer) {
        text = *std::exchange(g_answer, std::nullopt);
        return true;
    }
    const auto again = std::strcmp(title, tr("AudioMuse-AI Instant Playlist")) ? &audioMuseTextSearchPrompt : &audioMuseInstantPlaylistPrompt;
    ask_text(title, label, text, [again](std::string answer) {
        g_answer = std::move(answer);
        again();
        g_answer.reset();
    });
    return false;
}

// For its commands, which CMakeLists.txt puts there
static mainmenu_group_popup_factory g_menu(core::guids::mainmenuNavidrome, mainmenu_groups::library, mainmenu_commands::sort_priority_dontcare, "Navidrome");

void navidrome::showBrowserWindow() {
    fb2k::inMainThread([] { lv::navidrome::show_window(guids::winUiElementBrowser); });
}

std::string navidrome::systemLanguageCode() { return lv::navidrome::language_from(lv::navidrome::environment()); }

std::vector<int> navidrome::systemCollationRanks(const std::vector<std::string>& keys) {
    static const std::string locale(lv::navidrome::locale_for(lv::navidrome::environment(), "LC_COLLATE"));
    return lv::navidrome::collation_ranks(keys, locale.c_str());
}
