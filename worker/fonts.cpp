// Letters that the usual fonts of Windows lack: Japanese, Chinese and Korean ones. Windows takes them from fonts of its own,
// by name, and so does Wine. Where these are not installed it shows boxes, even if the system has others that would do.
// So Wine is told which of the system's to use in their place. It reads that as a process starts.
#include "host.h"

#include <windows.h>

#include <cwchar>
#include <set>
#include <string>
#include <vector>

namespace {

const wchar_t kKey[] = L"Software\\Wine\\Fonts\\Replacements";

struct Script {
    const wchar_t* name; // what Wine looks for
    BYTE charset;
    wchar_t sample;                    // which others may lack
    std::vector<const wchar_t*> marks; // in names of fonts that are made for it
} const kScripts[] = {
    {L"MS UI Gothic", SHIFTJIS_CHARSET, 0x3042, {L" JP", L"IPA", L"Takao", L"VL ", L"Gothic"}},
    {L"PMingLiU", CHINESEBIG5_CHARSET, 0x8AAA, {L" TC", L" TW", L" HK"}},
    {L"SimSun", GB2312_CHARSET, 0x8BF4, {L" SC", L" CN", L"WenQuanYi"}},
    {L"Gulim", HANGUL_CHARSET, 0xD55C, {L" KR", L"Nanum", L"Baekmuk"}},
};
// Wine would take the above for these as a whole, which makes dialogs larger, so they stay as they are
const wchar_t* const kOthers[] = {L"Microsoft Sans Serif", L"Lucida Sans Unicode"};

struct Font {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font;
    HGDIOBJ before;
    Font(const wchar_t* name, BYTE charset) : font(CreateFontW(-16, 0, 0, 0, FW_NORMAL, 0, 0, 0, charset, 0, 0, 0, 0, name)), before(SelectObject(dc, font)) {}
    ~Font() { SelectObject(dc, before); DeleteObject(font); DeleteDC(dc); }
    std::wstring face() const { wchar_t name[LF_FACESIZE] = {}; GetTextFaceW(dc, LF_FACESIZE, name); return name; }
    bool has(wchar_t c) const { WORD glyph = 0xFFFF; return GetGlyphIndicesW(dc, &c, 1, &glyph, GGI_MARK_NONEXISTING_GLYPHS) == 1 && glyph != 0xFFFF; }
};

std::set<std::wstring> families(const wchar_t* name, BYTE charset) { // all if name is empty
    std::set<std::wstring> found;
    LOGFONTW wanted = {};
    wanted.lfCharSet = charset;
    wcsncpy_s(wanted.lfFaceName, name, _TRUNCATE);
    const HDC dc = CreateCompatibleDC(nullptr);
    EnumFontFamiliesExW(dc, &wanted, [](const LOGFONTW* f, const TEXTMETRICW*, DWORD type, LPARAM to) {
        if (type != RASTER_FONTTYPE && f->lfFaceName[0] != L'@') reinterpret_cast<std::set<std::wstring>*>(to)->insert(f->lfFaceName);
        return 1;
    }, LPARAM(&found), 0);
    DeleteDC(dc);
    return found;
}

std::wstring best(const Script& script) { // empty if there is none
    std::wstring chosen;
    int most = -1;
    for (auto& name : families(L"", script.charset)) {
        const auto any = [&](const std::vector<const wchar_t*>& parts) {
            for (auto* p : parts) if (name.find(p) != name.npos) return true;
            return false;
        };
        int points = 0;
        if (any(script.marks)) points += 8;
        if (!any({L"Mono", L"Serif", L"Mincho", L"Ming", L"Song", L"Myungjo", L"Batang"})) points += 4;
        if (!any({L"Thin", L"Light", L"Medium", L"Bold", L"Black"})) points += 2;
        if (any({L"Sans", L"Gothic"})) points += 1;
        if (points > most && Font(name.c_str(), script.charset).has(script.sample)) { most = points; chosen = name; }
    }
    return chosen;
}

bool set(HKEY key, const wchar_t* name, const std::wstring& to) {
    return !to.empty() && !RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(to.c_str()), DWORD((to.size() + 1) * sizeof(wchar_t)));
}

} // namespace

bool chooseFonts() {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr)) return false;
    const auto chosen = [&](const wchar_t* name) { // now or by the user, and still installed
        wchar_t to[LF_FACESIZE] = {};
        DWORD size = sizeof to - sizeof(wchar_t);
        return !RegGetValueW(key, nullptr, name, RRF_RT_REG_SZ, nullptr, to, &size) && !families(to, DEFAULT_CHARSET).empty();
    };
    std::vector<std::pair<const wchar_t*, std::wstring>> fresh;
    for (auto& s : kScripts)
        if (!chosen(s.name) && families(s.name, DEFAULT_CHARSET).empty())
            if (auto to = best(s); !to.empty()) fresh.emplace_back(s.name, std::move(to));
    if (!fresh.empty())
        for (auto* name : kOthers)
            if (!chosen(name))
                if (const auto now = Font(name, DEFAULT_CHARSET).face(); now != name) fresh.emplace_back(name, now);
    bool any = false;
    for (auto& [name, to] : fresh) any |= set(key, name, to);
    RegCloseKey(key);
    return any;
}
