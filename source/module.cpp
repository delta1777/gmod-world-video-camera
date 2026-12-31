// gmcl_vcam_win64.dll / gmcl_vcam_win32.dll: connects the recorder to Garry's Mod.
// Uses the plain Lua C API exported by the game's own lua_shared.dll.
#include "recorder.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <map>
using namespace vcam;
struct lua_State; typedef int (*CFn)(lua_State*);
#define GLOBALS (-10002)
#define API(X) \
 X(void, lua_createtable, (lua_State*, int, int)) X(void, lua_setfield, (lua_State*, int, const char*)) X(void, lua_getfield, (lua_State*, int, const char*)) \
 X(void, lua_pushcclosure, (lua_State*, CFn, int)) X(void, lua_pushnumber, (lua_State*, double)) X(void, lua_pushboolean, (lua_State*, int)) X(void, lua_pushnil, (lua_State*)) \
 X(void, lua_pushlstring, (lua_State*, const char*, size_t)) X(const char*, lua_tolstring, (lua_State*, int, size_t*)) X(double, lua_tonumber, (lua_State*, int)) \
 X(int, lua_toboolean, (lua_State*, int)) X(int, lua_type, (lua_State*, int)) X(void, lua_settop, (lua_State*, int))
#define DECL(r, n, a) static r (*n) a;
API(DECL)

static std::map<int, std::unique_ptr<Recorder>> recs; static int nextId = 1;
static std::mutex pickM; static std::string pickRes; static std::atomic<int> pickState{ 0 };   // 0 none, 1 open, 2 done

static std::wstring W(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0); std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w; }
static std::string U(const std::wstring& s) { int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0, 0, 0); std::string w(n, 0); WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n, 0, 0); return w; }
static std::string Str(lua_State* L, int i) { size_t n = 0; const char* p = lua_type(L, i) == 4 ? lua_tolstring(L, i, &n) : nullptr; return p ? std::string(p, n) : std::string(); }
static void Push(lua_State* L, const std::string& s) { lua_pushlstring(L, s.data(), s.size()); }
static int Err(lua_State* L, const char* e) { lua_pushnil(L); Push(L, e); return 2; }
static float Field(lua_State* L, int t, const char* k, float d) { lua_getfield(L, t, k); int ty = lua_type(L, -1); float v = ty == 3 ? (float)lua_tonumber(L, -1) : ty == 1 ? (float)lua_toboolean(L, -1) : d; lua_settop(L, -2); return v == v ? v : d; }

static std::wstring GameDir() { wchar_t b[MAX_PATH * 2]{}; GetCurrentDirectoryW(MAX_PATH * 2, b); return std::wstring(b) + L"\\garrysmod"; }
static std::wstring DefaultFolder() { return GameDir() + L"\\videos\\camera"; }

// Servers run Lua on the client too, so Lua alone must not decide where files appear. Besides the default
// folder only those are accepted that the player confirmed in a Windows dialog. The list is kept in cfg/,
// which Lua cannot write to.
static std::mutex okM; static std::vector<std::wstring> okDirs; static bool okLoaded = false;
static std::wstring ListFile() { return GameDir() + L"\\cfg\\vcam_folders.txt"; }
static bool Under(const std::wstring& p, const std::wstring& dir) { return !dir.empty() && p.size() >= dir.size() && !_wcsnicmp(p.c_str(), dir.c_str(), dir.size()) && (p.size() == dir.size() || dir.back() == L'\\' || p[dir.size()] == L'\\'); }
static bool Allowed(const std::wstring& p) {
    if (Under(p, DefaultFolder())) return true;
    std::lock_guard<std::mutex> l(okM);
    if (!okLoaded) { okLoaded = true; FILE* f = nullptr; if (!_wfopen_s(&f, ListFile().c_str(), L"rb") && f) { std::string s; char b[512]; size_t n; while (s.size() < 65536 && (n = fread(b, 1, sizeof b, f)) > 0) s.append(b, n); fclose(f);
        for (size_t i = 0; i < s.size();) { size_t e = s.find('\n', i); if (e == s.npos) e = s.size(); if (e - i > 2) okDirs.push_back(W(s.substr(i, e - i))); i = e + 1; } } }
    for (auto& d : okDirs) if (Under(p, d)) return true;
    return false;
}
static void Allow(const std::wstring& p) {
    if (Allowed(p)) return; std::lock_guard<std::mutex> l(okM); okDirs.push_back(p);
    FILE* f = nullptr; if (!_wfopen_s(&f, ListFile().c_str(), L"ab") && f) { std::string u = U(p) + "\n"; fwrite(u.data(), 1, u.size(), f); fclose(f); }
}

// Turns a path into X:\... form. Network and device paths are refused.
static bool Clean(const std::string& s, std::wstring& w) {
    w = W(s); for (auto& c : w) if (c == L'/') c = L'\\';
    while (w.size() > 3 && (w.back() == L'\\' || w.back() == L' ' || w.back() == L'.')) w.pop_back();
    if (w.size() < 3 || w.size() > 200 || !iswalpha(w[0]) || w[1] != L':' || w[2] != L'\\') return false;
    if (w.find_first_of(L"<>\"|?*", 0) != w.npos || w.find(L':', 2) != w.npos || w.find(L"..") != w.npos) return false;
    for (wchar_t c : w) if (c < 32) return false;
    return true;
}
static bool Folder(std::string s, std::wstring& out, bool create) {
    std::wstring w; if (!Clean(s, w) || !Allowed(w)) return false;
    if (create) for (size_t i = 3; i <= w.size(); i++) if (i == w.size() || w[i] == L'\\') CreateDirectoryW(w.substr(0, i).c_str(), 0);
    DWORD a = GetFileAttributesW(w.c_str()); if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return false;
    if (w.back() != L'\\') w += L'\\'; out = w; return true;
}

// Start(folder, name, {w,h,fps,kbps,audio}) -> id, path | nil, err
static int Start(lua_State* L) {
    if (recs.size() >= 8) return Err(L, "too many recordings");
    if (lua_type(L, 3) != 5) return Err(L, "bad arguments");
    std::wstring dir; if (!Folder(Str(L, 1), dir, true)) return Err(L, "folder");
    std::wstring name; for (wchar_t c : W(Str(L, 2))) if (c >= 32 && !wcschr(L"<>:\"/\\|?*.", c) && name.size() < 80) name += c;
    while (!name.empty() && name.back() == L' ') name.pop_back(); if (name.empty()) name = L"camera";
    int w = (int)Field(L, 3, "w", 1280) & ~1, h = (int)Field(L, 3, "h", 720) & ~1, f = (int)Field(L, 3, "fps", 30), k = (int)Field(L, 3, "kbps", 8000);
    if (w < 160 || w > 3840 || h < 120 || h > 2160 || f < 5 || f > 60) return Err(L, "bad size"); k = std::clamp(k, 300, 60000);
    std::wstring p; HANDLE hf = INVALID_HANDLE_VALUE;                                   // CREATE_NEW: an existing file is never overwritten
    for (int i = 0; i < 100 && hf == INVALID_HANDLE_VALUE; i++) { p = dir + name + (i ? L"_" + std::to_wstring(i + 1) : L"") + L".mp4"; hf = CreateFileW(p.c_str(), GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0); if (hf == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS) break; }
    if (hf == INVALID_HANDLE_VALUE) return Err(L, "write"); CloseHandle(hf);
    int id = nextId++; recs[id] = std::make_unique<Recorder>(p, w, h, f, k, Field(L, 3, "audio", 1) > 0, true);
    lua_pushnumber(L, id); Push(L, U(p)); return 2;
}
static Recorder* Get(lua_State* L) { auto i = recs.find((int)lua_tonumber(L, 1)); return i == recs.end() ? nullptr : i->second.get(); }
static int Frame(lua_State* L) {   // Frame(id, data, "nv12"|"rgb"|"rgba"|"bgra", effect, frame number, first row of the strip)
    Recorder* r = Get(L); size_t n = 0; if (!r || lua_type(L, 2) != 4) { lua_pushboolean(L, 0); return 1; }
    const char* d = lua_tolstring(L, 2, &n); std::string f = Str(L, 3); Effect e;
    if (lua_type(L, 4) == 5) { auto c = [&](const char* k, float v) { return std::clamp(Field(L, 4, k, v), 0.f, 1.f); };
        e.noise = c("noise", 0); e.lines = c("lines", 0); e.chroma = c("chroma", 0); e.vignette = c("vignette", 0); e.fade = c("fade", 0); e.jitter = c("jitter", 0); e.soft = c("soft", 0); e.glitch = c("glitch", 0); e.bright = c("bright", .5f); e.contrast = c("contrast", .5f); e.sat = c("sat", .5f);
        e.mode = (int)Field(L, 4, "mode", 0); e.exposure = Field(L, 4, "exposure", 1) > 0; e.mic = Field(L, 4, "mic", 1) > 0; e.gain = std::clamp(Field(L, 4, "gain", 1), 0.f, 100.f); }
    lua_pushboolean(L, r->Push(d, n, f == "nv12" ? Fmt::NV12 : f == "rgb" ? Fmt::RGB : f == "bgra" ? Fmt::BGRA : Fmt::RGBA, e, (long long)lua_tonumber(L, 5), (int)lua_tonumber(L, 6))); return 1;
}
static int Stop(lua_State* L) { if (auto r = Get(L)) r->Stop(lua_type(L, 2) == 3 ? (long long)lua_tonumber(L, 2) : 0); return 0; }
static int Status(lua_State* L) {  // a table; a finished recording is forgotten after this call
    Recorder* r = Get(L); if (!r) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 12); auto num = [&](const char* k, double v) { lua_pushnumber(L, v); lua_setfield(L, -2, k); }; auto bo = [&](const char* k, bool v) { lua_pushboolean(L, v); lua_setfield(L, -2, k); };
    bool dn = r->done; num("frames", (double)r->frames); num("dup", (double)r->dup); num("dropped", (double)r->dropped); num("effect_ms", r->effMs); num("seconds", double(r->frames) / r->fps);
    bo("done", dn); bo("failed", r->failed); bo("hardware", r->hardware); bo("night", r->night); num("remux_error", (double)(unsigned)(HRESULT)r->remuxErr); num("audio_error", (double)(unsigned)(HRESULT)r->audioErr);
    Push(L, r->Error()); lua_setfield(L, -2, "error"); Push(L, U(r->path)); lua_setfield(L, -2, "path");
    if (dn) recs.erase((int)lua_tonumber(L, 1)); return 1;
}
static int DefaultDir(lua_State* L) { Push(L, U(DefaultFolder())); return 1; }
static int Check(lua_State* L) {   // CheckFolder(path) -> full path, free MB | nil (not allowed or not available)
    std::wstring d; if (!Folder(Str(L, 1), d, true)) { lua_pushnil(L); return 1; } ULARGE_INTEGER f{}; GetDiskFreeSpaceExW(d.c_str(), &f, 0, 0); Push(L, U(d)); lua_pushnumber(L, double(f.QuadPart >> 20)); return 2;
}
static int Open(lua_State* L) { std::wstring d; bool ok = Folder(Str(L, 1), d, true); if (ok) std::thread([d] { CoInitializeEx(0, COINIT_APARTMENTTHREADED); ShellExecuteW(0, L"explore", d.c_str(), 0, 0, SW_SHOWNORMAL); CoUninitialize(); }).detach(); lua_pushboolean(L, ok); return 1; }
static DWORD WINAPI PickThread(void* self) {
    CoInitializeEx(0, COINIT_APARTMENTTHREADED);
    { ComPtr<IFileOpenDialog> d; std::string res; ComPtr<IShellItem> it; PWSTR p;
      if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_ALL, IID_PPV_ARGS(&d)))) { d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR); if (d->Show(GetForegroundWindow()) == S_OK && SUCCEEDED(d->GetResult(&it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { std::wstring w; if (Clean(U(p), w)) { Allow(w); res = U(w); } CoTaskMemFree(p); } }
      std::lock_guard<std::mutex> l(pickM); pickRes = res; pickState = 2; }
    CoUninitialize(); FreeLibraryAndExitThread((HMODULE)self, 0);
}
static int Pick(lua_State* L) { bool ok = pickState != 1; if (ok) { pickState = 1; HMODULE m; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&PickThread, &m); CloseHandle(CreateThread(0, 0, PickThread, m, 0, 0)); } lua_pushboolean(L, ok); return 1; }
struct Ask { std::wstring path; bool ru; HMODULE self; };
static DWORD WINAPI AskThread(void* arg) {
    Ask* a = (Ask*)arg; HMODULE self = a->self;
    { std::wstring t = (a->ru ? L"Разрешить Garry's Mod сохранять видео с камеры в эту папку?\n\n" : L"Allow Garry's Mod to save camera videos in this folder?\n\n") + a->path; std::string res;
      if (MessageBoxW(0, t.c_str(), L"World Video Camera", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_TOPMOST | MB_SETFOREGROUND) == IDYES) { Allow(a->path); std::wstring d; if (Folder(U(a->path), d, true)) res = U(a->path); }
      std::lock_guard<std::mutex> l(pickM); pickRes = res; pickState = 2; }
    delete a; FreeLibraryAndExitThread(self, 0);
}
static int Approve(lua_State* L) {   // ApproveFolder(path, language) -> was the question shown; the answer comes from PickResult
    std::wstring w; bool ok = pickState != 1 && Clean(Str(L, 1), w) && GetDriveTypeW(w.substr(0, 3).c_str()) > DRIVE_NO_ROOT_DIR;
    if (ok) { pickState = 1; auto* a = new Ask{ w, Str(L, 2) == "ru", nullptr }; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&AskThread, &a->self); CloseHandle(CreateThread(0, 0, AskThread, a, 0, 0)); }
    lua_pushboolean(L, ok); return 1;
}
static int PickResult(lua_State* L) { if (pickState != 2) { lua_pushnil(L); return 1; } std::lock_guard<std::mutex> l(pickM); Push(L, pickRes); pickState = 0; return 1; }   // nil: still open, "": cancelled

extern "C" __declspec(dllexport) int gmod13_open(lua_State* L) {
    HMODULE m = GetModuleHandleW(L"lua_shared.dll"); if (!m) return 0;
#define LOAD(r, n, a) if (!(n = (r(*)a)GetProcAddress(m, #n))) return 0;
    API(LOAD)
    lua_createtable(L, 0, 12);
    struct { const char* n; CFn f; } fn[] = { {"Start", Start}, {"Frame", Frame}, {"Stop", Stop}, {"Status", Status}, {"DefaultDir", DefaultDir}, {"CheckFolder", Check}, {"OpenFolder", Open}, {"PickFolder", Pick}, {"ApproveFolder", Approve}, {"PickResult", PickResult} };
    for (auto& f : fn) { lua_pushcclosure(L, f.f, 0); lua_setfield(L, -2, f.n); }
    lua_pushnumber(L, 4); lua_setfield(L, -2, "Version"); lua_setfield(L, GLOBALS, "vcam_module"); return 0;
}
extern "C" __declspec(dllexport) int gmod13_close(lua_State*) { for (auto& r : recs) r.second->Stop(); recs.clear(); return 0; }   // leaving the map: files are completed
