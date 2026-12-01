// =====================================================================
// NFSU2 LiveTextures - Need for Speed Underground 2 (SPEED2.EXE, 4.800.512 B)
//
// In-game texture browser and live replacement: every texture the game
// binds is listed with name, size and format; a selected texture can be
// exported as .dds, highlighted on screen, or swapped for a .dds file
// without restarting the game. A replacement folder is watched so that
// saving a file in an image editor updates the texture immediately.
//
// Loads as .asi through an ASI loader. Configuration: NFSU2_LiveTextures.ini
// next to the DLL.
//
// This file: INI, log and DllMain. The interesting parts are in textures.cpp
// (hooks, registry, replacement) and overlay.cpp (device hooks, UI).
// =====================================================================

#include <Windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include "plugin.h"

Config g_cfg;
char   g_baseDir[MAX_PATH];

namespace {

CRITICAL_SECTION g_logLock;

void IniPath(char* out)
{
    snprintf(out, MAX_PATH, "%s\\NFSU2_LiveTextures.ini", g_baseDir);
}

// The defaults are the initialisers in plugin.h; a missing INI or a missing key simply keeps them.
void LoadConfig()
{
    char ini[MAX_PATH]; IniPath(ini);
    GetPrivateProfileStringA("Textures", "Folder", g_cfg.texDir, g_cfg.texDir, sizeof(g_cfg.texDir), ini);
    g_cfg.autoApply   = GetPrivateProfileIntA("Textures", "AutoApply",   g_cfg.autoApply,   ini);
    g_cfg.hotReload   = GetPrivateProfileIntA("Textures", "HotReload",   g_cfg.hotReload,   ini);
    g_cfg.hotReloadMs = GetPrivateProfileIntA("Textures", "HotReloadMs", g_cfg.hotReloadMs, ini);
    GetPrivateProfileStringA("TexWizard", "PackName", g_cfg.twPack, g_cfg.twPack, sizeof(g_cfg.twPack), ini);
    GetPrivateProfileStringA("TexWizard", "Suffix", g_cfg.twSuffix, g_cfg.twSuffix, sizeof(g_cfg.twSuffix), ini);
    g_cfg.overlay     = GetPrivateProfileIntA("Overlay",  "Enabled",     g_cfg.overlay,     ini);
    g_cfg.overlayKey  = GetPrivateProfileIntA("Overlay",  "Key",         g_cfg.overlayKey,  ini);
    g_cfg.inputBlock  = GetPrivateProfileIntA("Overlay",  "InputBlock",  g_cfg.inputBlock,  ini);
    GetPrivateProfileStringA("Overlay", "InputGuardModules", g_cfg.inputGuardModules, g_cfg.inputGuardModules,
                             sizeof(g_cfg.inputGuardModules), ini);
    g_cfg.thumbSize   = GetPrivateProfileIntA("Overlay",  "ThumbSize",   g_cfg.thumbSize,   ini);
    g_cfg.hoverHighlight = GetPrivateProfileIntA("Overlay", "HoverHighlight", g_cfg.hoverHighlight, ini);
    g_cfg.log         = GetPrivateProfileIntA("Misc",     "Log",         g_cfg.log,         ini);
    g_cfg.hookUpload  = GetPrivateProfileIntA("Debug", "HookUpload",  g_cfg.hookUpload,  ini);
    g_cfg.hookBind    = GetPrivateProfileIntA("Debug", "HookBind",    g_cfg.hookBind,    ini);
    g_cfg.hookSetTex  = GetPrivateProfileIntA("Debug", "HookSetTexture", g_cfg.hookSetTex, ini);
    g_cfg.hookRelease = GetPrivateProfileIntA("Debug", "HookRelease", g_cfg.hookRelease, ini);
    g_cfg.statsEverySec = GetPrivateProfileIntA("Debug", "StatsEverySec", g_cfg.statsEverySec, ini);
    if (g_cfg.hotReloadMs < 100) g_cfg.hotReloadMs = 100;
    if (g_cfg.thumbSize < 32) g_cfg.thumbSize = 32;
    if (g_cfg.thumbSize > 256) g_cfg.thumbSize = 256;
}

void WriteInt(const char* sec, const char* key, int v, const char* ini)
{
    char b[16]; snprintf(b, sizeof(b), "%d", v);
    WritePrivateProfileStringA(sec, key, b, ini);
}

} // namespace

// The "save INI" button. Writes key by key, which leaves the comments in the file alone. The [Debug]
// section is left out on purpose: those switches are for editing by hand.
void SaveConfig()
{
    char ini[MAX_PATH]; IniPath(ini);
    WritePrivateProfileStringA("Textures", "Folder", g_cfg.texDir, ini);
    WriteInt("Textures", "AutoApply",   g_cfg.autoApply,   ini);
    WriteInt("Textures", "HotReload",   g_cfg.hotReload,   ini);
    WriteInt("Textures", "HotReloadMs", g_cfg.hotReloadMs, ini);
    WritePrivateProfileStringA("TexWizard", "PackName", g_cfg.twPack, ini);
    WritePrivateProfileStringA("TexWizard", "Suffix", g_cfg.twSuffix, ini);
    WriteInt("Overlay",  "Enabled",     g_cfg.overlay,     ini);
    WriteInt("Overlay",  "Key",         g_cfg.overlayKey,  ini);
    WriteInt("Overlay",  "InputBlock",  g_cfg.inputBlock,  ini);
    WritePrivateProfileStringA("Overlay", "InputGuardModules", g_cfg.inputGuardModules, ini);
    WriteInt("Overlay",  "ThumbSize",   g_cfg.thumbSize,   ini);
    WriteInt("Overlay",  "HoverHighlight", g_cfg.hoverHighlight, ini);
    WriteInt("Misc",     "Log",         g_cfg.log,         ini);
}

// NFSU2_LiveTextures.log next to the DLL, started fresh on every launch. The file is opened and closed
// per line - slow, but nothing is lost if the game crashes, and nothing in here logs per frame.
void PluginLog(const char* fmt, ...)
{
    if (!g_cfg.log) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%s\\NFSU2_LiveTextures.log", g_baseDir);
    EnterCriticalSection(&g_logLock);
    if (FILE* f = fopen(path, "a")) {
        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(f, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    LeaveCriticalSection(&g_logLock);
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(hModule);
    InitializeCriticalSection(&g_logLock);
    GetModuleFileNameA(hModule, g_baseDir, MAX_PATH);
    if (char* slash = strrchr(g_baseDir, '\\')) *slash = 0;
    LoadConfig();
    char path[MAX_PATH]; snprintf(path, sizeof(path), "%s\\NFSU2_LiveTextures.log", g_baseDir);
    DeleteFileA(path);
    PluginLog("NFSU2_LiveTextures loaded (%s)", g_baseDir);
    // Only patching here, no threads and no waiting - we are inside the loader lock. The ASI loader
    // runs us before the game's WinMain, so the hooks are in place before the first texture exists.
    TexturesInit();
    OverlayInit();
    // DirectInput is not the whole story: NFSU_XtendedInput.asi reads the keyboard through Windows
    // and hands it to the game, so blanking DirectInput alone leaves the car driving.
    if (g_cfg.overlay && g_cfg.inputBlock) {
        InputGuard::Install(hModule, g_cfg.inputGuardModules);
        PluginLog("input: %s", InputGuard::Status());
    }
    return TRUE;
}
