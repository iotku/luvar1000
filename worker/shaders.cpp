// Shaders of components are compiled in a process of their own, with a limit. For some loops the time that Wine's compiler
// takes doubles with each round, so that it would never be done, and a visualisation would hang with it: MilkDrop compiles
// each of its presets while its windows wait. A shader that takes too long counts as one with a mistake.
#include "host.h"

#include <d3dcompiler.h>

#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace {

constexpr LONGLONG kLimit = 3000, kPatience = 15000;  // ms: of work, and in all
constexpr UINT kTooLong = 2, kStuck = 3;             // what the process then ends with
constexpr uint32_t kMost = 64u << 20;                 // bytes of one part of a message
const wchar_t kArgument[] = L"--shaders";

struct Question { uint32_t source, name, entry, target, flags, effectFlags; }; // the first four are lengths of what follows
struct Answer { int32_t result; uint32_t code, errors; };                       // likewise the last two

bool put(HANDLE to, const void* data, size_t size) {
    auto* p = static_cast<const char*>(data);
    for (DWORD n = 0; size; p += n, size -= n) if (!WriteFile(to, p, DWORD(size), &n, nullptr) || !n) return false;
    return true;
}
bool take(HANDLE from, void* data, size_t size) {
    auto* p = static_cast<char*>(data);
    for (DWORD n = 0; size; p += n, size -= n) if (!ReadFile(from, p, DWORD(size), &n, nullptr) || !n) return false;
    return true;
}
bool take(HANDLE from, std::string& out, uint32_t size) {
    if (size > kMost) return false;
    out.resize(size);
    return take(from, out.data(), size);
}

template <class F> F function(const wchar_t* library, const char* name) {
    const HMODULE m = LoadLibraryW(library);
    return m ? reinterpret_cast<F>(GetProcAddress(m, name)) : nullptr;
}

LONGLONG worked() { // ms, of all threads of this process
    FILETIME start, end, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user)) return 0;
    const auto ms = [](const FILETIME& t) { return LONGLONG(((ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 10000); };
    return ms(kernel) + ms(user);
}

class Compiler {
    std::mutex mutex_;
    HANDLE process_ = nullptr, to_ = nullptr, from_ = nullptr;
    std::set<std::string> tooLong_;
    bool works_ = false; // whether such a process has ever answered

    void close() {
        for (HANDLE* h : {&to_, &from_, &process_}) if (*h) { CloseHandle(*h); *h = nullptr; }
    }
    bool start() {
        if (process_) return true;
        wchar_t file[MAX_PATH] = {};
        if (!GetModuleFileNameW(nullptr, file, MAX_PATH - 1)) return false;
        std::wstring line = L"\"" + std::wstring(file) + L"\" " + kArgument;
        SECURITY_ATTRIBUTES inherited = {sizeof inherited, nullptr, TRUE};
        HANDLE in = nullptr, out = nullptr, errors = nullptr;
        const HANDLE self = GetCurrentProcess();
        bool ok = CreatePipe(&in, &to_, &inherited, 0) && CreatePipe(&from_, &out, &inherited, 0);
        ok = ok && SetHandleInformation(to_, HANDLE_FLAG_INHERIT, 0) && SetHandleInformation(from_, HANDLE_FLAG_INHERIT, 0);
        DuplicateHandle(self, GetStdHandle(STD_ERROR_HANDLE), self, &errors, 0, TRUE, DUPLICATE_SAME_ACCESS);
        // Only these: with the pipe to the player as well, it would not see when this process ends
        HANDLE given[] = {in, out, errors};
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::string room(size, '\0');
        const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.data());
        if (ok && InitializeProcThreadAttributeList(list, 1, 0, &size)) {
            UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, given, (errors ? 3 : 2) * sizeof(HANDLE), nullptr, nullptr);
            STARTUPINFOEXW with = {};
            with.StartupInfo.cb = sizeof with;
            with.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            with.StartupInfo.hStdInput = in;
            with.StartupInfo.hStdOutput = out;
            with.StartupInfo.hStdError = errors;
            with.lpAttributeList = list;
            PROCESS_INFORMATION made = {};
            if (CreateProcessW(file, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &with.StartupInfo, &made)) {
                CloseHandle(made.hThread);
                process_ = made.hProcess;
            }
            DeleteProcThreadAttributeList(list);
        }
        for (HANDLE h : {in, out, errors}) if (h) CloseHandle(h);
        if (!process_) close();
        return process_ != nullptr;
    }

public:
    // False if this has to be done some other way
    bool compile(const Question& q, const std::string& text, HRESULT& result, std::string& code, std::string& errors) {
        std::lock_guard lock(mutex_);
        if (tooLong_.count(text)) { result = E_FAIL; return true; }
        const std::string target = text.substr(text.size() - q.target);
        // Presets have pixel shaders. Those for vertices are a component's own, and without them it may not start at all
        const bool own = !target.compare(0, 3, "vs_");
        DWORD end = 0;
        // Twice, each time in a new process if something was wrong: that may have been by chance
        for (int attempt = 0; attempt < 2; ++attempt) {
            code.clear();
            errors.clear();
            result = E_FAIL;
            if (!start()) return false;
            Answer a = {};
            if (put(to_, &q, sizeof q) && put(to_, text.data(), text.size()) && take(from_, &a, sizeof a) && take(from_, code, a.code) && take(from_, errors, a.errors)) {
                result = a.result;
                works_ = true;
                if (SUCCEEDED(result) || !own) return true;
                fprintf(stderr, "worker: a shader that a component needs (%s) does not compile (0x%08lX, %u characters)%s: %s\n", target.c_str(), result, q.source, attempt ? "" : ", trying again",
                        errors.substr(0, errors.find_first_of(std::string("\r\n\0", 3))).c_str());
                if (attempt) return true;
                close(); // it ends as its pipe does
                continue;
            }
            // It has ended itself, or crashed
            WaitForSingleObject(process_, 1000);
            GetExitCodeProcess(process_, &end);
            close();
            if (end == kTooLong) break; // it would again
            if (!attempt) fprintf(stderr, "worker: the compiler for shaders has ended (0x%08lX) at one for %s, trying again\n", end, target.c_str());
        }
        // These are short. And if none was ever compiled there, it is hardly the shader: without the process, rather than not at all
        if ((own || !works_) && end != kTooLong) {
            fprintf(stderr, "worker: the compiler for shaders has ended again (0x%08lX), so this one is compiled without it\n", end);
            return false;
        }
        if (end == kTooLong || end == kStuck) fprintf(stderr, "worker: a shader of a component takes too long to compile, and is left out%s\n", atPreset().c_str());
        else fprintf(stderr, "worker: a shader of a component ends the compiler (0x%08lX), and is left out%s\n", end, atPreset().c_str());
        tooLong_.insert(text);
        code.clear();
        errors.clear();
        result = E_FAIL;
        return true;
    }
};

ID3DBlob* blob(const wchar_t* library, const std::string& data) {
    static const auto create = function<HRESULT(WINAPI*)(SIZE_T, ID3DBlob**)>(library, "D3DCreateBlob");
    ID3DBlob* out = nullptr;
    if (data.empty() || !create || FAILED(create(data.size(), &out))) return nullptr;
    memcpy(out->GetBufferPointer(), data.data(), data.size());
    return out;
}

HRESULT compile(const wchar_t* library, LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* macros, ID3DInclude* include, LPCSTR entry, LPCSTR target,
                UINT flags, UINT effectFlags, ID3DBlob** code, ID3DBlob** errors) {
    if (source && size && size < kMost && !macros && !include && target && code) {
        static auto& compiler = *new Compiler; // never destroyed: threads of components may still draw as the process ends
        const std::string parts[] = {{static_cast<const char*>(source), size}, name ? name : "", entry ? entry : "", target};
        const Question q = {uint32_t(parts[0].size()), uint32_t(parts[1].size()), uint32_t(parts[2].size()), uint32_t(parts[3].size()), flags, effectFlags};
        std::string text, made, wrong;
        for (auto& p : parts) text += p;
        HRESULT result = E_FAIL;
        if (compiler.compile(q, text, result, made, wrong)) {
            *code = blob(library, made);
            if (errors) *errors = blob(library, wrong);
            return SUCCEEDED(result) && !*code ? E_OUTOFMEMORY : result;
        }
    }
    const auto theirs = function<pD3DCompile>(library, "D3DCompile");
    return theirs ? theirs(source, size, name, macros, include, entry, target, flags, effectFlags, code, errors) : E_FAIL;
}

} // namespace

HRESULT WINAPI compileShader(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* macros, ID3DInclude* include, LPCSTR entry, LPCSTR target, UINT flags,
                             UINT effectFlags, ID3DBlob** code, ID3DBlob** errors) {
    return compile(L"d3dcompiler_47.dll", source, size, name, macros, include, entry, target, flags, effectFlags, code, errors);
}
HRESULT WINAPI compileShaderOld(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* macros, ID3DInclude* include, LPCSTR entry, LPCSTR target, UINT flags,
                                UINT effectFlags, ID3DBlob** code, ID3DBlob** errors) {
    return compile(L"d3dcompiler_43.dll", source, size, name, macros, include, entry, target, flags, effectFlags, code, errors);
}

bool compilesShaders() {
    const std::wstring line = GetCommandLineW();
    const size_t n = wcslen(kArgument);
    return line.size() > n && !line.compare(line.size() - n, n, kArgument);
}

int compileShaders() {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    const auto theirs = function<pD3DCompile>(L"d3dcompiler_47.dll", "D3DCompile");
    if (!theirs) return 1;
    std::mutex mutex;
    bool busy = false;
    LONGLONG began = 0, before = 0; // of the shader at work
    std::thread([&] {
        for (;; Sleep(100)) {
            std::lock_guard lock(mutex);
            // The compiler cannot be stopped in any other way
            if (busy && worked() - before > kLimit) TerminateProcess(GetCurrentProcess(), kTooLong);
            if (busy && LONGLONG(GetTickCount64()) - began > kPatience) TerminateProcess(GetCurrentProcess(), kStuck); // the computer may have been busy with something else
        }
    }).detach();
    Question q;
    std::string source, name, entry, target;
    while (take(in, &q, sizeof q) && take(in, source, q.source) && take(in, name, q.name) && take(in, entry, q.entry) && take(in, target, q.target)) {
        { std::lock_guard lock(mutex); before = worked(); began = LONGLONG(GetTickCount64()); busy = true; }
        ID3DBlob *code = nullptr, *errors = nullptr;
        const HRESULT result = theirs(source.data(), source.size(), name.empty() ? nullptr : name.c_str(), nullptr, nullptr, entry.empty() ? nullptr : entry.c_str(), target.c_str(),
                                      q.flags, q.effectFlags, &code, &errors);
        { std::lock_guard lock(mutex); busy = false; }
        const Answer a = {result, code ? uint32_t(code->GetBufferSize()) : 0, errors ? uint32_t(errors->GetBufferSize()) : 0};
        const bool ok = put(out, &a, sizeof a) && (!code || put(out, code->GetBufferPointer(), a.code)) && (!errors || put(out, errors->GetBufferPointer(), a.errors));
        if (code) code->Release();
        if (errors) errors->Release();
        if (!ok) break;
    }
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
