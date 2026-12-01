// NFSU2 LiveTextures - shared interface between the core (dllmain.cpp),
// the texture registry (textures.cpp) and the ImGui overlay (overlay.cpp).
#pragma once
#include "inputguard.h"
#include <Windows.h>
#include <d3d9.h>

struct Config {
    // [Textures]
    char  texDir[MAX_PATH] = "NFSU2_LiveTextures";  // replacement folder, relative to the plugin directory
    int   autoApply   = 1;    // apply <texDir>\<NAME>.dds automatically when the game uploads a texture
    int   hotReload   = 1;    // poll the folder and re-import files that changed on disk
    int   hotReloadMs = 500;
    // [TexWizard]
    char  twPack[64]   = "LiveTextures";  // TexturePacks\<twPack>\meta.json
    char  twSuffix[32] = "_LT";           // new texture name = old name + suffix
    // [Overlay]
    int   overlay     = 1;    // 0 = no overlay and no toggle key; auto apply and hot reload keep working
    int   overlayKey  = VK_F2;   // virtual-key code
    int   inputBlock  = 1;    // game ignores keyboard/mouse while the overlay is open
    char  inputGuardModules[256] = "NFSU_XtendedInput";  // input plugins that read the keyboard for the game (inputguard.cpp)
    int   thumbSize   = 96;   // grid view cell size in pixels
    int   hoverHighlight = 1;  // the texture under the mouse in the list shows the checkerboard while it is hovered
    // [Misc]
    int   log         = 1;    // write NFSU2_LiveTextures.log next to the DLL
    // [Debug] every hook can be disabled to isolate a performance problem (restart)
    int   hookUpload  = 1;
    int   hookBind    = 1;
    int   hookSetTex  = 1;
    int   hookRelease = 1;
    int   statsEverySec = 5;   // per-frame hook counters to the log (0 = off)
};
extern Config g_cfg;
extern char   g_baseDir[MAX_PATH];   // directory the .asi was loaded from (the game's scripts folder)

void PluginLog(const char* fmt, ...);   // printf-style, one line per call, thread-safe
void SaveConfig();

// --- texture registry (textures.cpp) --------------------------------
// kSrcGame: an asset texture that came through the engine's upload, so it has a name and a hash.
// kSrcUnknown: anything else that got bound - render targets, movie frames and so on.
enum TexSource { kSrcGame = 0, kSrcUnknown = 1 };

// One texture as the overlay sees it. The overlay only ever gets copies; the pointers in a copy can
// be stale by the time it is used, so it looks a texture up again by id (TexturesFind) before drawing.
struct TexRecord {
    int      id;               // stable handle for the overlay
    IDirect3DTexture9* orig;   // texture object the game created
    IDirect3DTexture9* repl;   // replacement currently substituted (or null)
    IDirect3DTexture9* shown;  // what the game sees right now (orig, repl or highlight)
    unsigned hash;             // name hash from the TextureInfo record (0 if unknown)
    char     name[32];
    char     pack[40];         // texture pack / file it came from (if known)
    int      width, height, mips;
    D3DFORMAT format;
    int      source;
    unsigned firstFrame, lastFrame, binds;  // frame numbers (see TexturesFrame()) and total SetTexture calls
    bool     highlighted;
    bool     hotFile;          // a file in the replacement folder is being watched for this texture
    char     replPath[MAX_PATH];
};

void TexturesInit();                          // install the game-side hooks (TextureUpload / release)
void TexturesOnDevice(IDirect3DDevice9* dev); // install the SetTexture hook on the freshly created device
void TexturesEndFrame();                      // once per EndScene: frame counter, hot-reload poll
unsigned TexturesFrame();
int  TexturesSnapshot(TexRecord* out, int max);   // copy of the registry, sorted by id
bool TexturesFind(int id, TexRecord* out);
bool TexturesReplaceFromFile(int id, const char* ddsPath, char* err, int errLen);
bool TexturesExportToFile(int id, const char* ddsPath, char* err, int errLen);
// "<EXE>_0x<address>" (e.g. SPEED2.EXE_0x1FF7345A): the game's texture object in memory. A .dds with this
// name in the replacement folder replaces exactly that texture - valid for the running session only.
void TexturesAddressName(const TexRecord& r, char* out, int len);
void TexturesRestore(int id);                 // drop the replacement, show the game's own texture again
void TexturesSetHighlight(int id, bool on);   // magenta checkerboard instead of the texture (find it on screen)
void TexturesClearHighlights();
void TexturesSetHover(int id);                // the checkerboard on one texture only while the mouse is over it (0 = none);
                                              // separate from the highlights, so hovering never changes what was ticked
void TexturesRescanFolder();                  // apply every <texDir>\<NAME>.dds that matches a known texture
int  TexturesStats(int* total, int* replaced, int* boundThisFrame);
int  TexturesExportTexWizard(const char* packName, const char* suffix, char* outDir, int outLen, char* err, int errLen);
void TexturesSetTracking(bool on);            // per-frame usage statistics (only needed while the overlay is open)
double TexturesHookMs();                      // time spent inside the bind/SetTexture hooks last frame
void TexturesBypassBegin();                   // SetTexture passes through unchanged on this thread (overlay drawing)
void TexturesBypassEnd();
const char* FormatName(D3DFORMAT f);

void OverlayInit();   // device hooks (always needed) plus the overlay itself
void OverlayCatchGameDevice();   // the game's device when its creation went past the import (a D3D9Ex device)
