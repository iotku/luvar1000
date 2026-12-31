// Tracks that a component has dragged, and what it copies. Windows programs under Wine take part in that among themselves
// only. So when tracks are let go where nobody here takes them, the player is told, which looks whether that was above it.
#include "host.h"

#include <SDK/ole_interaction.h>
#include <SDK/playlist.h>

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

#include <atomic>

namespace {

using Data = pfc::com_ptr_t<IDataObject>;

// {6f2b7c1e-93d4-4e0a-8b55-2d1c90a7e3f6}: finds out whether a data object is one of these
const IID kTracks = {0x6f2b7c1e, 0x93d4, 0x4e0a, {0x8b, 0x55, 0x2d, 0x1c, 0x90, 0xa7, 0xe3, 0xf6}};

UINT formatOf(uint32_t which) {
    static const UINT all[] = {RegisterClipboardFormatW(L"luvar tracks"), RegisterClipboardFormatW(L"luvar playlist"), RegisterClipboardFormatW(L"luvar playlists")};
    return which < std::size(all) ? all[which] : 0;
}

// The tracks are only there for this process. Others get the paths of those that are files.
class Tracks : public IDataObject {
    std::atomic<ULONG> count_{1};
    std::vector<std::wstring> files_;

    HRESULT holds(const FORMATETC* f) const {
        if (!f) return E_INVALIDARG;
        if (f->dwAspect != DVASPECT_CONTENT || !(f->tymed & TYMED_HGLOBAL)) return DV_E_FORMATETC;
        if (f->cfFormat == CF_HDROP) return files_.empty() ? DV_E_FORMATETC : S_OK;
        return f->cfFormat == formatOf(playlists ? ole_interaction::KClipboardFormatMultiFPL : ole_interaction::KClipboardFormatSimpleLocations) ? S_OK : DV_E_FORMATETC;
    }

public:
    playlist_dataobject_desc_impl content;
    const bool playlists; // rather than tracks of none in particular

    Tracks(const playlist_dataobject_desc_v2& from, bool named) : content(from), playlists(named) {
        const auto tracks = all();
        for (size_t i = 0; i < tracks.get_count(); ++i) {
            const char* path = tracks[i]->get_path();
            if (strncmp(path, "file://", 7)) { files_.clear(); break; } // all or none
            files_.push_back(pfc::stringcvt::string_wide_from_utf8(path + 7).get_ptr());
        }
    }
    metadb_handle_list all() const {
        metadb_handle_list out, part;
        for (size_t i = 0; i < content.get_entry_count(); ++i) { content.get_entry_content(i, part); out += part; }
        return out;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown && id != IID_IDataObject && id != kTracks) return E_NOINTERFACE;
        *out = static_cast<IDataObject*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++count_; }
    ULONG STDMETHODCALLTYPE Release() override { const ULONG left = --count_; if (!left) delete this; return left; }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* f, STGMEDIUM* out) override {
        if (!out) return E_INVALIDARG;
        *out = {};
        if (const HRESULT r = holds(f); r != S_OK) return r;
        std::wstring names;
        for (auto& file : files_) { names += file; names += L'\0'; }
        names += L'\0';
        const size_t head = sizeof(DROPFILES), size = f->cfFormat == CF_HDROP ? head + names.size() * sizeof(wchar_t) : 1;
        const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, size);
        if (!memory) return E_OUTOFMEMORY;
        if (f->cfFormat == CF_HDROP) {
            auto* to = static_cast<uint8_t*>(GlobalLock(memory));
            DROPFILES d = {};
            d.pFiles = DWORD(head);
            d.fWide = TRUE;
            memcpy(to, &d, head);
            memcpy(to + head, names.data(), names.size() * sizeof(wchar_t));
            GlobalUnlock(memory);
        }
        out->tymed = TYMED_HGLOBAL;
        out->hGlobal = memory;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* f) override { return holds(f); }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override { if (out) out->ptd = nullptr; return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD way, IEnumFORMATETC** out) override {
        if (way != DATADIR_GET) return E_NOTIMPL;
        std::vector<FORMATETC> there;
        for (const UINT id : {formatOf(ole_interaction::KClipboardFormatSimpleLocations), formatOf(ole_interaction::KClipboardFormatMultiFPL), UINT(CF_HDROP)}) {
            const FORMATETC f = {CLIPFORMAT(id), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
            if (holds(&f) == S_OK) there.push_back(f);
        }
        return SHCreateStdEnumFmtEtc(UINT(there.size()), there.data(), out);
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
};

Data make(const playlist_dataobject_desc_v2& from, bool playlists) {
    auto* const made = new Tracks(from, playlists);
    Data out(made);
    made->Release(); // out has it now
    return out;
}

// Whatever a data object has. False if that is nothing for us
bool read(IDataObject* from, metadb_handle_list& tracks, pfc::string_list_impl& files) {
    if (!from) return false;
    if (void* ours = nullptr; SUCCEEDED(from->QueryInterface(kTracks, &ours))) {
        auto* const t = static_cast<Tracks*>(static_cast<IDataObject*>(ours));
        tracks = t->all();
        t->Release();
        return true;
    }
    FORMATETC f = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM got = {};
    if (FAILED(from->GetData(&f, &got))) return false;
    const HDROP drop = HDROP(got.hGlobal);
    const UINT count = DragQueryFileW(drop, UINT(-1), nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        std::wstring name(DragQueryFileW(drop, i, nullptr, 0) + 1, L'\0');
        name.resize(DragQueryFileW(drop, i, name.data(), UINT(name.size())));
        files.add_item(pfc::stringcvt::string_utf8_from_wide(name.c_str()).get_ptr());
    }
    ReleaseStgMedium(&got);
    return count != 0;
}

class Interaction : public ole_interaction_v2 {
    static HRESULT playlists(const Data& from, playlist_dataobject_desc_impl* out) {
        void* ours = nullptr;
        if (!from.is_valid() || FAILED(from->QueryInterface(kTracks, &ours))) return DV_E_FORMATETC;
        auto* const t = static_cast<Tracks*>(static_cast<IDataObject*>(ours));
        const bool good = t->playlists;
        if (good && out) out->copy(t->content);
        t->Release();
        return good ? S_OK : DV_E_FORMATETC;
    }

public:
    t_uint32 get_clipboard_format(t_uint32 which) override { return formatOf(which); }
    Data create_dataobject(metadb_handle_list_cref tracks) override {
        playlist_dataobject_desc_impl one;
        one.set_entry_count(1);
        one.set_entry_content(0, tracks);
        return make(one, false);
    }
    Data create_dataobject(const playlist_dataobject_desc& from) override {
        playlist_dataobject_desc_impl all;
        static_cast<playlist_dataobject_desc&>(all).copy(from);
        return make(all, true);
    }
    Data create_dataobject(const playlist_dataobject_desc_v2& from) override { return make(from, true); }
    HRESULT parse_dataobject_playlists(Data from, playlist_dataobject_desc& out) override {
        playlist_dataobject_desc_impl all;
        const HRESULT r = playlists(from, &all);
        if (r == S_OK) out.copy(all);
        return r;
    }
    HRESULT parse_dataobject_playlists(Data from, playlist_dataobject_desc_v2& out) override {
        playlist_dataobject_desc_impl all;
        const HRESULT r = playlists(from, &all);
        if (r == S_OK) out.copy(all);
        return r;
    }
    HRESULT parse_dataobject_immediate(Data from, metadb_handle_list_ref out) override {
        metadb_handle_list tracks;
        pfc::string_list_impl files;
        if (!read(from.get_ptr(), tracks, files) || files.get_count()) return DV_E_FORMATETC;
        out = tracks;
        return S_OK;
    }
    HRESULT parse_dataobject(Data from, dropped_files_data& out) override {
        metadb_handle_list tracks;
        pfc::string_list_impl files;
        if (!read(from.get_ptr(), tracks, files)) return DV_E_FORMATETC;
        if (files.get_count()) out.set_paths(files); else out.set_handles(tracks);
        return S_OK;
    }
    HRESULT check_dataobject(Data from, DWORD& effect, bool& native) override {
        metadb_handle_list tracks;
        pfc::string_list_impl files;
        native = false;
        if (!read(from.get_ptr(), tracks, files)) return DV_E_FORMATETC;
        native = !files.get_count();
        effect = DROPEFFECT_COPY;
        return S_OK;
    }
    HRESULT check_dataobject_playlists(Data from) override { return playlists(from, nullptr); }
};
service_factory_single_t<Interaction> g_interaction;

// Goes between the component and Windows, to know whether something was let go rather than given up
class Source : public IDropSource {
    IDropSource* const theirs_;

public:
    bool dropped = false;
    explicit Source(IDropSource* theirs) : theirs_(theirs) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id != IID_IUnknown && id != IID_IDropSource) return theirs_->QueryInterface(id, out);
        *out = static_cast<IDropSource*>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; } // it is there for as long as DoDragDrop() runs
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escape, DWORD keys) override {
        const HRESULT r = theirs_->QueryContinueDrag(escape, keys);
        dropped = r == DRAGDROP_S_DROP;
        return r;
    }
    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD effect) override {
        // Windows would say that it cannot be dropped there, as it does not know of the player
        if (effect != DROPEFFECT_NONE) return theirs_->GiveFeedback(effect);
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return S_OK;
    }
};

} // namespace

HRESULT WINAPI dragDrop(IDataObject* data, IDropSource* source, DWORD allowed, DWORD* effect) {
    metadb_handle_list tracks;
    pfc::string_list_impl files;
    if (!source || !effect || !core_api::is_main_thread() || !read(data, tracks, files)) return DoDragDrop(data, source, allowed, effect);
    Source ours(source);
    const HRESULT r = DoDragDrop(data, &ours, allowed, effect);
    if (FAILED(r) || !ours.dropped || (r == DRAGDROP_S_DROP && *effect != DROPEFFECT_NONE)) return r; // taken here
    for (size_t i = 0; i < files.get_count(); ++i) {
        pfc::string8 path;
        filesystem::g_get_canonical_path(files[i], path);
        tracks.add_item(metadb::get()->handle_create(path, 0));
    }
    if (!tracks.get_count()) return r;
    dropOnPlayer(tracks);
    *effect = DROPEFFECT_COPY; // never a move, after which some take away what they had
    return DRAGDROP_S_DROP;
}
