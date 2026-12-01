// =====================================================================
// NFSU2 LiveTextures - texture registry and live replacement
//
// This file is the heart of the plugin. It answers three questions:
//
// 1. Which D3D texture is which game texture?
//    The engine uploads every asset texture through TextureInfo::Upload
//    (0x5CE170, thiscall). We hook it only to remember "this thread is
//    uploading record X right now". The CreateTexture call the engine makes
//    inside of it then tells us which IDirect3DTexture9 belongs to the
//    record (name at +0x0C, hash at +0x24). Engine structs are only ever
//    read, never written.
//
// 2. How does a replacement get on screen?
//    IDirect3DDevice9::SetTexture is hooked and hands D3D the replacement
//    (or the highlight checkerboard) instead of the game's texture. The
//    game itself - and the statically linked D3DX effect layer, which ends
//    up in the same device method - keeps holding its own pointer and never
//    notices. The engine has a small bind cache (0x870940) that skips
//    redundant binds; we clear it after every swap so the next draw really
//    reaches D3D again.
//
//    Careful with that hook: SPEED2 calls SetTexture around 20,000 times
//    per frame (D3DX re-sets every sampler for every pass). Taking a lock
//    in there halved the frame rate. So the hook only reads an immutable,
//    sorted table of the active swaps. Whenever a swap changes, a new table
//    is built and published with one atomic pointer exchange (copy-on-write)
//    and the old one is freed a few frames later, once nobody can still be
//    reading it.
//
// 3. When does a texture go away?
//    IDirect3DTexture9::Release is hooked on the texture vtable. When the
//    game's texture hits refcount 0, its record and its replacement go too.
//
// TextureBind (0x5BCC30) is hooked read-only, just to count how often each
// texture is used per frame while the overlay is open.
// =====================================================================

#include "plugin.h"
#include "dds.h"
#include "MinHook.h"
#include <cstdio>
#include <cstring>
#include <cctype>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <cstdlib>

namespace {

// Addresses are for the SPEED2.EXE this was written against (4,800,512 bytes). The byte arrays are
// the first instructions of each function; they are compared before hooking, so a different build
// of the game ends up with a line in the log instead of a crash.
constexpr DWORD kTextureUpload = 0x005CE170;   // void __thiscall TextureInfo::Upload()
const BYTE kTextureUploadBytes[6] = { 0x83, 0xEC, 0x24, 0x53, 0x55, 0x56 };
constexpr DWORD kTextureBind = 0x005BCC30;     // void __cdecl TextureBind(TextureInfo*): every draw passes here
const BYTE kTextureBindBytes[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0 };
constexpr DWORD kBindCacheInfo = 0x00870940;   // TextureInfo* of the last bind; zeroed after a swap so the next bind reaches D3D
constexpr int kNameOfs = 0x0C, kHashOfs = 0x24, kOwnerPackOfs = 0x68;   // TextureInfo fields
constexpr int kPackNameOfs = 0x08;                                       // LoadedTexturePack: char Name[0x20]

// What we keep per texture. TexRecord is the part the overlay gets to see (it receives copies),
// the rest is bookkeeping that stays in here.
struct Record : TexRecord {
    const void* info = nullptr;   // engine TextureInfo record (null for textures not created by Upload)
    FILETIME replTime = {};       // last write time of replPath, for hot reload
    char     failPath[MAX_PATH] = "";   // last folder file that failed to load for this texture...
    FILETIME failTime = {};             // ...and its write time, so a broken file is not retried on every poll
};

// A free function cannot be declared thiscall, so the Upload hook is fastcall instead: ecx carries
// "this" either way, edx is just along for the ride.

typedef void(__fastcall* Upload_t)(void* self, void* edx);
typedef void(__cdecl* Bind_t)(void* info);
typedef HRESULT(APIENTRY* CreateTexture_t)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
typedef HRESULT(APIENTRY* SetTexture_t)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
typedef ULONG(APIENTRY* Release_t)(IUnknown*);

Upload_t        g_origUpload        = nullptr;
Bind_t          g_origBind          = nullptr;
CreateTexture_t g_origCreateTexture = nullptr;
SetTexture_t    g_origSetTexture    = nullptr;
Release_t       g_origTexRelease    = nullptr;
IDirect3DDevice9* g_device = nullptr;
bool g_uploadHooked = false, g_deviceHooked = false, g_releaseHooked = false;

// Everything below is guarded by g_lock, except the swap table (further down) and the plain
// diagnostic counters, where a lost increment does not matter.
CRITICAL_SECTION g_lock;
std::vector<Record> g_records;                              // live records, sorted by id
std::unordered_map<IDirect3DTexture9*, int> g_byOrig;       // orig texture -> id
std::unordered_map<const void*, int> g_byInfo;               // TextureInfo* -> id
int g_nextId = 1;
unsigned g_frame = 0;
unsigned g_bindsThisFrame = 0, g_bindsLastFrame = 0;
volatile bool g_tracking = false;
unsigned g_cntSetTex = 0, g_cntBind = 0, g_cntRelease = 0, g_cntCreate = 0, g_cntFrames = 0;   // diagnostics, reset when logged
double   g_pollMsMax = 0;
DWORD    g_lastStats = 0;                           // tick of the last "stats:" log line
LONGLONG g_hookTicks = 0, g_hookTicksLast = 0, g_qpcFreq = 1;
// Adds the time spent in a scope to g_hookTicks. The overlay shows the sum as "hooks x ms/frame",
// which is how you notice when the tracking gets too expensive.
struct HookTimer {
    LONGLONG t0;
    HookTimer() { QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(&t0)); }
    ~HookTimer() { LONGLONG t1; QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(&t1)); InterlockedExchangeAdd64(&g_hookTicks, t1 - t0); }
};
IDirect3DTexture9* g_highlightTex = nullptr;
int g_hoverId = 0;                                          // record under the mouse in the overlay list (0 = none)
struct Retired { IDirect3DTexture9* tex; unsigned frame; };
// Replacements we no longer need are not released on the spot: the overlay may still have them in
// this frame's draw list. They wait here for kRetireFrames first.
std::vector<Retired> g_retired;

// Lock-free view of the active swaps for the SetTexture hook, sorted by orig so the hook can do a
// binary search. A table is never modified once it is published; PublishSwaps() builds a new one.
// With nothing swapped the pointer is simply null and the hook costs next to nothing.
struct SwapEntry { IDirect3DTexture9* orig; IDirect3DTexture9* shown; };
struct SwapTable { int count; SwapEntry e[1]; };
SwapTable* volatile g_swaps = nullptr;
struct RetiredTable { SwapTable* table; unsigned frame; };
std::vector<RetiredTable> g_retiredTables;
constexpr unsigned kRetireFrames = 60;

IDirect3DTexture9* SwapLookup(const SwapTable* t, IDirect3DTexture9* orig)
{
    int lo = 0, hi = t->count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (t->e[mid].orig == orig) return t->e[mid].shown;
        if (t->e[mid].orig < orig) lo = mid + 1; else hi = mid - 1;
    }
    return nullptr;
}
DWORD g_lastPoll = 0;

// Thread-local, because the game streams textures in on a loader thread while the render thread
// creates textures of its own.
__declspec(thread) void* t_uploadingInfo = nullptr;   // TextureInfo being uploaded on this thread
__declspec(thread) int   t_bypass = 0;                // SetTexture passes through unchanged (overlay rendering)

// CRITICAL_SECTION is recursive, and we rely on that: releasing a texture while holding the lock
// lands in our own Release hook, which takes the lock again.
struct Lock { Lock() { EnterCriticalSection(&g_lock); } ~Lock() { LeaveCriticalSection(&g_lock); } };

// Ids are handed out in ascending order and records are only ever appended, so g_records is always
// sorted by id and a binary search will do. The pointer is only good while the lock is held and
// nothing gets registered or unregistered.
Record* FindById(int id)
{
    auto it = std::lower_bound(g_records.begin(), g_records.end(), id, [](const Record& r, int v) { return r.id < v; });
    return (it != g_records.end() && it->id == id) ? &*it : nullptr;
}
Record* FindByOrig(IDirect3DTexture9* t)
{
    auto it = g_byOrig.find(t);
    return it == g_byOrig.end() ? nullptr : FindById(it->second);
}

void DescribeTexture(IDirect3DTexture9* t, Record& r)
{
    D3DSURFACE_DESC d;
    if (SUCCEEDED(t->GetLevelDesc(0, &d))) { r.width = d.Width; r.height = d.Height; r.format = d.Format; }
    r.mips = t->GetLevelCount();
}

// Rebuilds the swap table from the records and publishes it. Lock must be held.
void PublishSwaps()
{
    int n = 0;
    for (const Record& r : g_records) if (r.shown && r.shown != r.orig) ++n;
    SwapTable* t = nullptr;
    if (n) {
        t = static_cast<SwapTable*>(malloc(sizeof(SwapTable) + sizeof(SwapEntry) * n));
        t->count = 0;
        for (const Record& r : g_records) if (r.shown && r.shown != r.orig) t->e[t->count++] = { r.orig, r.shown };
        std::sort(t->e, t->e + n, [](const SwapEntry& a, const SwapEntry& b) { return a.orig < b.orig; });
    }
    SwapTable* old = static_cast<SwapTable*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&g_swaps), t));
    if (old) g_retiredTables.push_back({ old, g_frame });
}

// Changes what the game gets to see for this texture. Lock must be held.
void SetShown(Record& r, IDirect3DTexture9* shown)
{
    r.shown = shown;
    PublishSwaps();
    // The engine skips a bind when the same TextureInfo is bound twice in a row. Make it forget its
    // "last bound" so the very next draw goes through SetTexture and picks up the change.
    *reinterpret_cast<void**>(kBindCacheInfo) = nullptr;
}

// What a record should show right now: the checkerboard if it is ticked as highlight or is the one
// under the mouse, otherwise the replacement, otherwise the game's own texture.
IDirect3DTexture9* Wanted(const Record& r)
{
    if ((r.highlighted || r.id == g_hoverId) && g_highlightTex) return g_highlightTex;
    return r.repl ? r.repl : r.orig;
}

void Retire(IDirect3DTexture9* tex) { g_retired.push_back({ tex, g_frame }); }

void DropReplacement(Record& r)
{
    if (r.repl) { Retire(r.repl); r.repl = nullptr; }
    r.replPath[0] = 0; r.hotFile = false;
    SetShown(r, Wanted(r));
}

// Upper-case file name of the game executable ("SPEED2.EXE"): the prefix of address names.
const char* ExeName()
{
    static char name[MAX_PATH] = "";
    if (!name[0]) {
        char full[MAX_PATH]; GetModuleFileNameA(nullptr, full, MAX_PATH);
        const char* base = strrchr(full, '\\'); base = base ? base + 1 : full;
        strncpy(name, base, MAX_PATH - 1); name[MAX_PATH - 1] = 0;
        for (char* s = name; *s; ++s) *s = static_cast<char>(toupper(static_cast<unsigned char>(*s)));
    }
    return name;
}

// "<EXE>_0x<address of the texture object>" - how a texture is named by where it lives in memory.
void AddressName(IDirect3DTexture9* t, char* out, int len)
{
    snprintf(out, len, "%s_0x%08X", ExeName(), static_cast<unsigned>(reinterpret_cast<UINT_PTR>(t)));
}

// <replacement folder>\<name>.dds. The folder from the INI is relative to the plugin's directory
// unless it is an absolute path ("D:\..." or "\\server\...").
void ReplacementPath(const char* name, char* out)
{
    if (g_cfg.texDir[1] == ':' || g_cfg.texDir[0] == '\\') snprintf(out, MAX_PATH, "%s\\%s.dds", g_cfg.texDir, name);
    else snprintf(out, MAX_PATH, "%s\\%s\\%s.dds", g_baseDir, g_cfg.texDir, name);
}

bool FileTime(const char* path, FILETIME* out)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return false;
    *out = a.ftLastWriteTime;
    return true;
}

// Loads ddsPath into a new texture and makes it the record's replacement. Lock must be held.
bool ApplyFile(Record& r, const char* ddsPath, char* err, int errLen)
{
    if (!g_device) { if (err) strncpy(err, "no device", errLen); return false; }
    IDirect3DTexture9* t = DdsLoad(g_device, ddsPath, err, errLen);
    if (!t) return false;
    if (r.repl) Retire(r.repl);
    r.repl = t;
    strncpy(r.replPath, ddsPath, MAX_PATH - 1); r.replPath[MAX_PATH - 1] = 0;
    FileTime(ddsPath, &r.replTime);
    r.hotFile = true;
    r.failPath[0] = 0;
    SetShown(r, Wanted(r));   // a highlighted texture keeps its checkerboard; the new file shows once that is gone
    D3DSURFACE_DESC d = {}; t->GetLevelDesc(0, &d);
    char label[MAX_PATH];
    if (r.name[0]) snprintf(label, sizeof(label), "%s", r.name); else AddressName(r.orig, label, sizeof(label));
    PluginLog("replace: %s <- %s (%ux%u %s, %u mips)", label, ddsPath, d.Width, d.Height, FormatName(d.Format), t->GetLevelCount());
    return true;
}

// Called right after the game created a texture: if the folder has a file for it, put it on
// straight away. A file named after this texture's address wins over one named after the texture:
// it was made for exactly this texture object.
void TryAutoApply(Record& r)
{
    if (!g_cfg.autoApply) return;
    char path[MAX_PATH], stem[MAX_PATH];
    AddressName(r.orig, stem, sizeof(stem));
    ReplacementPath(stem, path);
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) {
        if (!r.name[0]) return;
        ReplacementPath(r.name, path);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return;
    }
    char err[128] = "";
    if (!ApplyFile(r, path, err, sizeof(err))) PluginLog("replace: %s failed: %s", path, err);
}

// Name of the LoadedTexturePack that owns a TextureInfo; guarded because the owner
// pointer is a runtime field that may not be set yet for every upload.
void ReadPackName(const BYTE* info, char* out, int len)
{
    out[0] = 0;
    __try {
        const BYTE* pack = *reinterpret_cast<const BYTE* const*>(info + kOwnerPackOfs);
        if (!pack) return;
        strncpy(out, reinterpret_cast<const char*>(pack + kPackNameOfs), len - 1);
        out[len - 1] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; }
}

// Adds a record for tex. info is the engine's TextureInfo when we know it (the texture came through
// Upload), null for everything else - render targets, movie frames and so on. Lock must be held.
Record& Register(IDirect3DTexture9* tex, const void* info)
{
    Record r = {};
    r.id = g_nextId++;
    r.orig = tex; r.shown = tex;
    r.firstFrame = r.lastFrame = g_frame;
    DescribeTexture(tex, r);
    if (info) {
        const BYTE* p = static_cast<const BYTE*>(info);
        memcpy(r.name, p + kNameOfs, 24); r.name[24] = 0;   // fixed 24-byte field, not necessarily terminated
        r.hash = *reinterpret_cast<const unsigned*>(p + kHashOfs);
        ReadPackName(p, r.pack, sizeof(r.pack));
        r.source = kSrcGame;
        r.info = info;
        g_byInfo[info] = r.id;
    } else {
        r.name[0] = 0;
        r.source = kSrcUnknown;
    }
    g_records.push_back(r);
    g_byOrig[tex] = r.id;
    return g_records.back();
}

// Forgets tex (does nothing if we never knew it). Lock must be held.
void Unregister(IDirect3DTexture9* tex)
{
    auto it = g_byOrig.find(tex);
    if (it == g_byOrig.end()) return;
    Record* r = FindById(it->second);
    if (r) {
        if (r->repl) Retire(r->repl);
        bool swapped = r->shown && r->shown != r->orig;
        if (r->info) g_byInfo.erase(r->info);
        if (r->id == g_hoverId) g_hoverId = 0;         // the hovered texture is gone: nothing to restore later
        g_records.erase(g_records.begin() + (r - g_records.data()));
        if (swapped) PublishSwaps();
    }
    g_byOrig.erase(it);
}

void HookTextureRelease(IDirect3DTexture9* tex);

// --- hooks --------------------------------------------------------------
// Does nothing but mark the thread for the duration of the upload; CreateTextureHook does the rest.
void __fastcall UploadHook(void* self, void* edx)
{
    if (!g_deviceHooked) OverlayCatchGameDevice();   // a D3D9Ex device: created past the import
    t_uploadingInfo = self;
    g_origUpload(self, edx);
    t_uploadingInfo = nullptr;
}

// Every draw call of the engine binds its textures through here. We only count, and only while the
// overlay is open - with the overlay closed this is a single branch.
void __cdecl BindHook(void* info)
{
    ++g_cntBind;
    if (!g_tracking) { g_origBind(info); return; }
    {
        HookTimer timer;
        Lock lock;
        auto it = g_byInfo.find(info);
        if (it != g_byInfo.end()) if (Record* r = FindById(it->second)) { r->lastFrame = g_frame; ++r->binds; ++g_bindsThisFrame; }
    }
    g_origBind(info);
}

HRESULT APIENTRY CreateTextureHook(IDirect3DDevice9* dev, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture9** out, HANDLE* shared)
{
    HRESULT hr = g_origCreateTexture(dev, w, h, levels, usage, fmt, pool, out, shared);
    ++g_cntCreate;
    if (FAILED(hr) || !out || !*out || !t_uploadingInfo) return hr;
    // The auto-apply below creates a texture of its own, which lands right back in this hook. Clear
    // the flag while we work, so that our replacement is not mistaken for another game texture.
    void* info = t_uploadingInfo;
    t_uploadingInfo = nullptr;
    HookTextureRelease(*out);
    {
        Lock lock;
        Unregister(*out);                   // D3D reuses addresses: a stale record for this pointer has to go first
        int id = Register(*out, info).id;
        if (Record* r = FindById(id)) TryAutoApply(*r);
    }
    t_uploadingInfo = info;
    return hr;
}

// The hot path - see the notes at the top of the file. No locks, no allocations, no logging in here.
HRESULT APIENTRY SetTextureHook(IDirect3DDevice9* dev, DWORD stage, IDirect3DBaseTexture9* tex)
{
    ++g_cntSetTex;
    if (!tex || t_bypass) return g_origSetTexture(dev, stage, tex);
    // Cube and volume textures come through here too. The cast is only used to compare pointers;
    // anything that is not a 2D texture never gets registered (GetType check below).
    IDirect3DTexture9* t = static_cast<IDirect3DTexture9*>(tex);
    IDirect3DBaseTexture9* shown = tex;
    if (const SwapTable* swaps = g_swaps) if (IDirect3DTexture9* s = SwapLookup(swaps, t)) shown = s;
    // Unnamed textures (render targets etc.) are only discovered here; sampling every 16th frame
    // keeps the overlay's usage statistics without paying the lock on every call.
    if (g_tracking && (g_frame & 15) == 0) {
        HookTimer timer;
        Lock lock;
        Record* r = FindByOrig(t);
        if (!r && tex->GetType() == D3DRTYPE_TEXTURE) { HookTextureRelease(t); r = &Register(t, nullptr); }
        if (r && r->source == kSrcUnknown) { r->lastFrame = g_frame; r->binds += 16; }
    }
    return g_origSetTexture(dev, stage, shown);
}

// Called a good 40,000 times per frame, so the lock is only taken when a texture actually dies.
ULONG APIENTRY TextureReleaseHook(IUnknown* self)
{
    ++g_cntRelease;
    ULONG n = g_origTexRelease(self);
    if (n == 0) { Lock lock; Unregister(static_cast<IDirect3DTexture9*>(self)); }
    return n;
}

// All 2D textures share one vtable, so hooking Release through the first texture we get hold of
// covers every one of them. Only the first caller gets past the guard, even with two threads racing.
void HookTextureRelease(IDirect3DTexture9* tex)
{
    static volatile LONG once = 0;
    if (g_releaseHooked || InterlockedCompareExchange(&once, 1, 0) != 0) return;
    if (!g_cfg.hookRelease) { g_releaseHooked = true; PluginLog("textures: Release hook disabled by INI"); return; }
    void** vt = *reinterpret_cast<void***>(tex);
    if (MH_CreateHook(vt[2], &TextureReleaseHook, reinterpret_cast<void**>(&g_origTexRelease)) == MH_OK && MH_EnableHook(vt[2]) == MH_OK) {
        g_releaseHooked = true;
        PluginLog("textures: IDirect3DTexture9::Release hooked");
    } else {
        PluginLog("textures: hooking IDirect3DTexture9::Release failed - records of unloaded textures will linger");
        g_releaseHooked = true;
    }
}

// 64x64 magenta/black checkerboard - ugly on purpose, you can spot it from the other end of the map.
IDirect3DTexture9* MakeHighlightTexture()
{
    IDirect3DTexture9* t = nullptr;
    if (!g_device || FAILED(g_device->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr))) return nullptr;
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(t->LockRect(0, &lr, nullptr, 0))) {
        for (int y = 0; y < 64; ++y) {
            DWORD* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(lr.pBits) + y * lr.Pitch);
            for (int x = 0; x < 64; ++x) row[x] = ((x / 8 + y / 8) & 1) ? 0xFFFF00FF : 0xFF000000;
        }
        t->UnlockRect(0);
    }
    return t;
}

void ToUpper(char* s) { for (; *s; ++s) *s = static_cast<char>(toupper(static_cast<unsigned char>(*s))); }

struct FolderFile { std::string stem, path; };   // stem = upper-case file name without ".dds"

// Every .dds in the replacement folder.
void ListFolder(std::vector<FolderFile>& files)
{
    char dir[MAX_PATH]; ReplacementPath("*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(dir, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char stem[MAX_PATH]; strncpy(stem, fd.cFileName, MAX_PATH - 1); stem[MAX_PATH - 1] = 0;
        if (char* dot = strrchr(stem, '.')) *dot = 0;
        ToUpper(stem);
        char full[MAX_PATH]; ReplacementPath(stem, full);
        files.push_back({ stem, full });
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

// A file stem names a texture three ways: "<EXE>_0X<address>" (the texture object at that address in
// this session), "0X<hash>" (the TPK name hash) or the texture name itself. rank tells the caller how
// specific the match is: an address file (2) beats a name or hash file (1). Lock must be held.
Record* FindByName(const char* upperStem, int* rank)
{
    const char* exe = ExeName();
    size_t exeLen = strlen(exe), len = strlen(upperStem);
    if (len == exeLen + 11 && strncmp(upperStem, exe, exeLen) == 0 && strncmp(upperStem + exeLen, "_0X", 3) == 0 &&
        strspn(upperStem + exeLen + 3, "0123456789ABCDEF") == 8) {
        *rank = 2;
        unsigned addr = static_cast<unsigned>(strtoul(upperStem + exeLen + 3, nullptr, 16));
        auto it = g_byOrig.find(reinterpret_cast<IDirect3DTexture9*>(static_cast<UINT_PTR>(addr)));
        return it == g_byOrig.end() ? nullptr : FindById(it->second);
    }
    *rank = 1;
    unsigned hexHash = 0;   // a hash of 0 means "no hash", so "0x00000000.dds" matches nothing
    bool isHex = len == 10 && upperStem[0] == '0' && upperStem[1] == 'X' && sscanf(upperStem + 2, "%x", &hexHash) == 1 && hexHash;
    for (Record& r : g_records) {
        if (isHex && r.hash == hexHash) return &r;
        char n[32]; strncpy(n, r.name, sizeof(n)); n[31] = 0; ToUpper(n);
        if (n[0] && strcmp(n, upperStem) == 0) return &r;
    }
    return nullptr;
}

// Works out which file goes onto which texture: pairs of (record id, index into files). A texture
// can have more than one file in the folder (NAME.dds next to SPEED2.EXE_0x....dds). Only the most
// specific one is returned - otherwise the two would replace each other on every single poll.
// Lock must be held.
std::vector<std::pair<int, size_t>> MatchFolder(const std::vector<FolderFile>& files)
{
    struct Best { int rank; size_t file; };
    std::unordered_map<int, Best> best;
    for (size_t i = 0; i < files.size(); ++i) {
        int rank = 0;
        Record* r = FindByName(files[i].stem.c_str(), &rank);
        if (!r) continue;
        auto it = best.find(r->id);
        if (it == best.end()) best[r->id] = { rank, i };
        else if (rank > it->second.rank) it->second = { rank, i };
    }
    std::vector<std::pair<int, size_t>> out;
    for (const auto& b : best) out.push_back({ b.first, b.second.file });
    return out;
}

// The hot reload. Runs every HotReloadMs on the render thread.
void PollFolder()
{
    std::vector<FolderFile> files;
    ListFolder(files);
    Lock lock;
    // Pass 1: files in the folder that are not on their texture yet - dropped in while the game
    // runs, or a more specific file showed up.
    for (const auto& m : MatchFolder(files)) {
        Record* r = FindById(m.first);
        const char* path = files[m.second].path.c_str();
        if (!r || (r->hotFile && _stricmp(r->replPath, path) == 0)) continue;   // already on, pass 2 watches it
        if (!g_cfg.autoApply) continue;
        FILETIME ft;
        if (!FileTime(path, &ft)) continue;
        // A file that failed to load stays failed until it is saved again. No point in retrying
        // (and logging) the same broken file twice a second.
        if (_stricmp(r->failPath, path) == 0 && CompareFileTime(&ft, &r->failTime) == 0) continue;
        char err[128] = "";
        if (!ApplyFile(*r, path, err, sizeof(err))) {
            PluginLog("hot reload: %s failed: %s", path, err);
            strncpy(r->failPath, path, MAX_PATH - 1); r->failPath[MAX_PATH - 1] = 0;
            r->failTime = ft;
        }
    }
    // Pass 2: every file that is on a texture, wherever it lives - "Import DDS..." takes files from
    // outside the folder too. Saved again -> reload it. Deleted -> back to the game's texture.
    for (Record& r : g_records) {
        if (!r.hotFile) continue;
        FILETIME ft;
        if (!FileTime(r.replPath, &ft)) { PluginLog("hot reload: %s removed, showing the game texture again", r.replPath); DropReplacement(r); continue; }
        if (CompareFileTime(&ft, &r.replTime) == 0) continue;
        char path[MAX_PATH]; strncpy(path, r.replPath, MAX_PATH - 1); path[MAX_PATH - 1] = 0;
        char err[128] = "";
        // Image editors like to write in several steps, so we may catch a half-written file here.
        // Remember the time anyway: the final write changes it again and triggers the next attempt.
        if (!ApplyFile(r, path, err, sizeof(err))) { PluginLog("hot reload: %s failed: %s", path, err); r.replTime = ft; }
    }
}

} // namespace

// --- public interface ---------------------------------------------------
// Called from DllMain, long before there is a device: installs the two hooks inside SPEED2.EXE.
// If they fail the plugin still works, textures just have no names or less exact usage numbers.
void TexturesInit()
{
    InitializeCriticalSection(&g_lock);
    QueryPerformanceFrequency(reinterpret_cast<LARGE_INTEGER*>(&g_qpcFreq));
    MH_STATUS st = MH_Initialize();
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) { PluginLog("textures: MH_Initialize failed"); return; }
    if (!g_cfg.hookUpload) { PluginLog("textures: Upload/Bind hooks disabled by INI"); return; }
    if (memcmp(reinterpret_cast<void*>(kTextureUpload), kTextureUploadBytes, sizeof(kTextureUploadBytes)) != 0) {
        PluginLog("textures: TextureInfo::Upload @0x%X has unexpected bytes - wrong SPEED2.EXE? names will be unavailable", kTextureUpload);
        return;
    }
    if (MH_CreateHook(reinterpret_cast<void*>(kTextureUpload), &UploadHook, reinterpret_cast<void**>(&g_origUpload)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kTextureUpload)) != MH_OK) {
        PluginLog("textures: hooking TextureInfo::Upload failed");
        return;
    }
    g_uploadHooked = true;
    PluginLog("textures: TextureInfo::Upload hooked");
    if (!g_cfg.hookBind) { PluginLog("textures: Bind hook disabled by INI"); return; }
    if (memcmp(reinterpret_cast<void*>(kTextureBind), kTextureBindBytes, sizeof(kTextureBindBytes)) != 0 ||
        MH_CreateHook(reinterpret_cast<void*>(kTextureBind), &BindHook, reinterpret_cast<void**>(&g_origBind)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kTextureBind)) != MH_OK) {
        PluginLog("textures: hooking TextureBind @0x%X failed - per-frame usage will be approximate", kTextureBind);
        return;
    }
    PluginLog("textures: TextureBind hooked");
}

// Called once, right after the game created its device. Device vtable slots: 23 = CreateTexture,
// 65 = SetTexture. MinHook patches the functions behind them, not the vtable itself.
void TexturesOnDevice(IDirect3DDevice9* dev)
{
    if (g_deviceHooked || !dev) return;
    g_device = dev;
    void** vt = *reinterpret_cast<void***>(dev);
    if (MH_CreateHook(vt[23], &CreateTextureHook, reinterpret_cast<void**>(&g_origCreateTexture)) != MH_OK || MH_EnableHook(vt[23]) != MH_OK) {
        PluginLog("textures: hooking CreateTexture failed");
        return;
    }
    // Without SetTexture the browser and the export still work, replacements just never show.
    const char* setTex = "hooked";
    if (!g_cfg.hookSetTex) setTex = "NOT hooked (INI) - no replacements will show";
    else if (MH_CreateHook(vt[65], &SetTextureHook, reinterpret_cast<void**>(&g_origSetTexture)) != MH_OK || MH_EnableHook(vt[65]) != MH_OK)
        setTex = "hook FAILED - no replacements will show";
    g_deviceHooked = true;
    g_highlightTex = MakeHighlightTexture();
    PluginLog("textures: CreateTexture hooked, SetTexture %s (device %p)", setTex, dev);
}

// Once per frame, from the EndScene hook: frame counter, the periodic stats line, delayed frees
// and the hot-reload poll.
void TexturesEndFrame()
{
    ++g_frame;
    g_bindsLastFrame = g_bindsThisFrame; g_bindsThisFrame = 0;
    g_hookTicksLast = InterlockedExchange64(&g_hookTicks, 0);
    ++g_cntFrames;
    if (g_cfg.statsEverySec > 0) {
        DWORD now = GetTickCount();
        if (!g_lastStats) g_lastStats = now;
        if (now - g_lastStats >= static_cast<DWORD>(g_cfg.statsEverySec) * 1000) {
            float f = g_cntFrames ? static_cast<float>(g_cntFrames) : 1.f;
            int total = 0, replaced = 0;
            { Lock lock; total = static_cast<int>(g_records.size()); for (const Record& r : g_records) if (r.repl) ++replaced; }
            PluginLog("stats: %.1f fps | per frame: SetTexture %.0f, Bind %.0f, Release %.0f, CreateTexture %.2f | records %d, replaced %d, retired %d | poll max %.2f ms",
                      f * 1000.f / (now - g_lastStats), g_cntSetTex / f, g_cntBind / f, g_cntRelease / f, g_cntCreate / f, total, replaced, static_cast<int>(g_retired.size()), g_pollMsMax);
            g_cntSetTex = g_cntBind = g_cntRelease = g_cntCreate = g_cntFrames = 0; g_pollMsMax = 0;
            g_lastStats = now;
        }
    }
    // Free what was retired long enough ago (swap-remove, the order does not matter).
    {
        Lock lock;
        for (size_t i = 0; i < g_retired.size();) {
            if (g_frame - g_retired[i].frame < kRetireFrames) { ++i; continue; }
            g_retired[i].tex->Release();
            g_retired[i] = g_retired.back(); g_retired.pop_back();
        }
        for (size_t i = 0; i < g_retiredTables.size();) {
            if (g_frame - g_retiredTables[i].frame < kRetireFrames) { ++i; continue; }
            free(g_retiredTables[i].table);
            g_retiredTables[i] = g_retiredTables.back(); g_retiredTables.pop_back();
        }
    }
    if (!g_cfg.hotReload || !g_device) return;
    DWORD now = GetTickCount();
    if (now - g_lastPoll < static_cast<DWORD>(g_cfg.hotReloadMs)) return;
    g_lastPoll = now;
    LONGLONG t0, t1; QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(&t0));
    PollFolder();
    QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(&t1));
    double ms = 1000.0 * (t1 - t0) / g_qpcFreq; if (ms > g_pollMsMax) g_pollMsMax = ms;
}

unsigned TexturesFrame() { return g_frame; }

int TexturesSnapshot(TexRecord* out, int max)
{
    Lock lock;
    int n = 0;
    for (const Record& r : g_records) { if (n >= max) break; out[n++] = r; }
    return n;
}

bool TexturesFind(int id, TexRecord* out)
{
    Lock lock;
    Record* r = FindById(id);
    if (!r) return false;
    *out = *r;
    return true;
}

void TexturesAddressName(const TexRecord& r, char* out, int len) { AddressName(r.orig, out, len); }

bool TexturesReplaceFromFile(int id, const char* ddsPath, char* err, int errLen)
{
    Lock lock;
    Record* r = FindById(id);
    if (!r) { if (err) strncpy(err, "texture gone", errLen); return false; }
    return ApplyFile(*r, ddsPath, err, errLen);
}

// Always exports the game's texture, never the replacement. The texture is AddRef'd so that the
// slow part (reading it back and writing the file) can run without the lock.
bool TexturesExportToFile(int id, const char* ddsPath, char* err, int errLen)
{
    IDirect3DTexture9* tex = nullptr;
    {
        Lock lock;
        Record* r = FindById(id);
        if (!r) { if (err) strncpy(err, "texture gone", errLen); return false; }
        tex = r->orig; tex->AddRef();
    }
    bool ok = DdsSave(tex, ddsPath, err, errLen);
    tex->Release();
    if (ok) PluginLog("export: %s", ddsPath);
    return ok;
}

void TexturesRestore(int id)
{
    Lock lock;
    if (Record* r = FindById(id)) { PluginLog("restore: %s", r->name); DropReplacement(*r); }
}

void TexturesSetHighlight(int id, bool on)
{
    Lock lock;
    Record* r = FindById(id);
    if (!r) return;
    r->highlighted = on && g_highlightTex;
    SetShown(*r, Wanted(*r));
}

void TexturesClearHighlights()
{
    Lock lock;
    for (Record& r : g_records) if (r.highlighted) { r.highlighted = false; SetShown(r, Wanted(r)); }
}

// The hover checkerboard follows the mouse through the list. A change touches at most two records -
// the one the mouse left and the one it is on - and nothing happens while the mouse stays put, so
// the swap table is only republished when the hovered texture actually changes.
void TexturesSetHover(int id)
{
    Lock lock;
    if (id == g_hoverId) return;
    int prev = g_hoverId;
    g_hoverId = id;
    if (Record* r = FindById(prev)) SetShown(*r, Wanted(*r));
    if (Record* r = FindById(id))   SetShown(*r, Wanted(*r));
}

// The "rescan" button: (re)applies every file in the folder that matches a known texture, whether
// auto apply is on or not.
void TexturesRescanFolder()
{
    std::vector<FolderFile> files;
    ListFolder(files);
    Lock lock;
    int applied = 0;
    for (const auto& m : MatchFolder(files)) {
        Record* r = FindById(m.first);
        if (!r) continue;
        const char* path = files[m.second].path.c_str();
        char err[128] = "";
        if (ApplyFile(*r, path, err, sizeof(err))) ++applied; else PluginLog("rescan: %s failed: %s", path, err);
    }
    PluginLog("rescan: %d files, %d applied", static_cast<int>(files.size()), applied);
}

// Writes <gameDir>\TexturePacks\<pack>\meta.json ({"textures": [[old, new], ...]}) for every replaced
// texture and copies the replacement .dds files as dds\<new>.dds next to it, ready for a Binary import
// into textures.bin. Returns the number of entries, -1 on error.
int TexturesExportTexWizard(const char* packName, const char* suffix, char* outDir, int outLen, char* err, int errLen)
{
    char game[MAX_PATH]; GetModuleFileNameA(nullptr, game, MAX_PATH);
    if (char* s = strrchr(game, '\\')) *s = 0;
    char dir[MAX_PATH]; snprintf(dir, sizeof(dir), "%s\\TexturePacks", game); CreateDirectoryA(dir, nullptr);
    snprintf(dir, sizeof(dir), "%s\\TexturePacks\\%s", game, packName); CreateDirectoryA(dir, nullptr);
    char ddsDir[MAX_PATH]; snprintf(ddsDir, sizeof(ddsDir), "%s\\dds", dir); CreateDirectoryA(ddsDir, nullptr);
    if (outDir) { strncpy(outDir, dir, outLen - 1); outDir[outLen - 1] = 0; }
    char metaPath[MAX_PATH]; snprintf(metaPath, sizeof(metaPath), "%s\\meta.json", dir);
    FILE* f = fopen(metaPath, "w");
    if (!f) { if (err) strncpy(err, "cannot write meta.json", errLen); return -1; }
    fprintf(f, "{\n  \"textures\": [\n");
    int n = 0;
    Lock lock;
    for (const Record& r : g_records) {
        if (!r.repl || !r.replPath[0]) continue;
        if (!r.name[0] && !r.hash) continue;   // render targets and the like are in no texture pack, TexWizard cannot address them
        char oldName[40], newName[64];
        if (r.name[0]) snprintf(oldName, sizeof(oldName), "%s", r.name); else snprintf(oldName, sizeof(oldName), "0x%08X", r.hash);
        if (r.name[0]) snprintf(newName, sizeof(newName), "%s%s", r.name, suffix); else snprintf(newName, sizeof(newName), "T%08X%s", r.hash, suffix);
        fprintf(f, "%s    [\"%s\", \"%s\"]", n ? ",\n" : "", oldName, newName);
        char dst[MAX_PATH]; snprintf(dst, sizeof(dst), "%s\\%s.dds", ddsDir, newName);
        CopyFileA(r.replPath, dst, FALSE);
        ++n;
    }
    fprintf(f, "\n  ]\n}\n");
    fclose(f);
    PluginLog("texwizard: %d entries -> %s", n, metaPath);
    return n;
}

int TexturesStats(int* total, int* replaced, int* boundThisFrame)
{
    Lock lock;
    int rep = 0;
    for (const Record& r : g_records) if (r.repl) ++rep;
    if (total) *total = static_cast<int>(g_records.size());
    if (replaced) *replaced = rep;
    if (boundThisFrame) *boundThisFrame = static_cast<int>(g_bindsLastFrame);
    return static_cast<int>(g_records.size());
}

void TexturesSetTracking(bool on) { g_tracking = on; }
double TexturesHookMs() { return g_qpcFreq ? 1000.0 * g_hookTicksLast / g_qpcFreq : 0.0; }
void TexturesBypassBegin() { ++t_bypass; }
void TexturesBypassEnd()   { --t_bypass; }

const char* FormatName(D3DFORMAT f)
{
    switch (f) {
    case D3DFMT_DXT1: return "DXT1"; case D3DFMT_DXT2: return "DXT2"; case D3DFMT_DXT3: return "DXT3";
    case D3DFMT_DXT4: return "DXT4"; case D3DFMT_DXT5: return "DXT5";
    case D3DFMT_A8R8G8B8: return "A8R8G8B8"; case D3DFMT_X8R8G8B8: return "X8R8G8B8";
    case D3DFMT_A8B8G8R8: return "A8B8G8R8"; case D3DFMT_X8B8G8R8: return "X8B8G8R8";
    case D3DFMT_R8G8B8: return "R8G8B8"; case D3DFMT_R5G6B5: return "R5G6B5"; case D3DFMT_A1R5G5B5: return "A1R5G5B5";
    case D3DFMT_X1R5G5B5: return "X1R5G5B5"; case D3DFMT_A4R4G4B4: return "A4R4G4B4"; case D3DFMT_L8: return "L8";
    case D3DFMT_A8L8: return "A8L8"; case D3DFMT_A8: return "A8"; case D3DFMT_P8: return "P8";
    case D3DFMT_D24S8: return "D24S8"; case D3DFMT_D16: return "D16"; case D3DFMT_R32F: return "R32F"; case D3DFMT_A16B16G16R16F: return "A16B16G16R16F";
    default: { static char b[16]; snprintf(b, sizeof(b), "fmt %d", f); return b; }
    }
}
