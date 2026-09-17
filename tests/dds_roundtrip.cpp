// Standalone round-trip test for dds.cpp: save -> load -> compare, for several formats.
// Build: see tests\build_test.bat. Needs a D3D9 device (NULLREF is enough).
#include <Windows.h>
#include <d3d9.h>
#include <cstdio>
#include <vector>
#include "../dds.h"

static bool ReadAll(const char* p, std::vector<unsigned char>& out)
{
    FILE* f = fopen(p, "rb"); if (!f) return false;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(n); fread(out.data(), 1, n, f); fclose(f); return true;
}

static unsigned RowBytes(D3DFORMAT f, unsigned w)
{
    if (f == D3DFMT_DXT1) return ((w + 3) / 4) * 8;
    if (f == D3DFMT_DXT3 || f == D3DFMT_DXT5) return ((w + 3) / 4) * 16;
    if (f == D3DFMT_L8 || f == D3DFMT_A8) return w;
    if (f == D3DFMT_R5G6B5 || f == D3DFMT_A1R5G5B5) return w * 2;
    return w * 4;
}

static int TestFormat(IDirect3DDevice9* dev, D3DFORMAT fmt, const char* name, unsigned w, unsigned h, unsigned mips)
{
    IDirect3DTexture9* t = nullptr;
    if (FAILED(dev->CreateTexture(w, h, mips, 0, fmt, D3DPOOL_MANAGED, &t, nullptr))) { printf("%-9s create failed\n", name); return 1; }
    unsigned levels = t->GetLevelCount();
    for (unsigned l = 0; l < levels; ++l) {
        D3DLOCKED_RECT lr; D3DSURFACE_DESC d; t->GetLevelDesc(l, &d);
        t->LockRect(l, &lr, nullptr, 0);
        unsigned rows = (fmt == D3DFMT_DXT1 || fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT5) ? (d.Height + 3) / 4 : d.Height;
        for (unsigned r = 0; r < rows; ++r) {
            unsigned char* row = static_cast<unsigned char*>(lr.pBits) + r * lr.Pitch;
            for (int x = 0; x < lr.Pitch; ++x) row[x] = static_cast<unsigned char>((x * 7 + r * 13 + l * 31) & 0xFF);
        }
        t->UnlockRect(l);
    }
    char path[MAX_PATH]; snprintf(path, sizeof(path), "rt_%s.dds", name);
    char err[128] = "";
    if (!DdsSave(t, path, err, sizeof(err))) { printf("%-9s save failed: %s\n", name, err); return 1; }
    IDirect3DTexture9* back = DdsLoad(dev, path, err, sizeof(err));
    if (!back) { printf("%-9s load failed: %s\n", name, err); return 1; }
    D3DSURFACE_DESC a, b; t->GetLevelDesc(0, &a); back->GetLevelDesc(0, &b);
    if (a.Format != b.Format || a.Width != b.Width || a.Height != b.Height || t->GetLevelCount() != back->GetLevelCount()) { printf("%-9s desc mismatch\n", name); return 1; }
    int bad = 0;
    for (unsigned l = 0; l < levels; ++l) {
        D3DLOCKED_RECT la, lb; D3DSURFACE_DESC d; t->GetLevelDesc(l, &d);
        t->LockRect(l, &la, nullptr, D3DLOCK_READONLY); back->LockRect(l, &lb, nullptr, D3DLOCK_READONLY);
        unsigned rows = (fmt == D3DFMT_DXT1 || fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT5) ? (d.Height + 3) / 4 : d.Height;
        for (unsigned r = 0; r < rows; ++r)
            if (memcmp(static_cast<unsigned char*>(la.pBits) + r * la.Pitch, static_cast<unsigned char*>(lb.pBits) + r * lb.Pitch, RowBytes(fmt, d.Width))) ++bad;
        t->UnlockRect(l); back->UnlockRect(l);
    }
    std::vector<unsigned char> file; ReadAll(path, file);
    printf("%-9s %ux%u %u mips  file %u bytes  %s\n", name, w, h, levels, static_cast<unsigned>(file.size()), bad ? "MISMATCH" : "ok");
    t->Release(); back->Release();
    DeleteFileA(path);
    return bad ? 1 : 0;
}

int main()
{
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { printf("no d3d9\n"); return 2; }
    D3DPRESENT_PARAMETERS pp = {}; pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.BackBufferFormat = D3DFMT_UNKNOWN;
    HWND hwnd = CreateWindowA("STATIC", "dds", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr)) { printf("CreateDevice failed 0x%08X\n", static_cast<unsigned>(hr)); return 2; }
    int fails = 0;
    fails += TestFormat(dev, D3DFMT_DXT1, "DXT1", 256, 128, 0);
    fails += TestFormat(dev, D3DFMT_DXT5, "DXT5", 64, 64, 3);
    fails += TestFormat(dev, D3DFMT_DXT3, "DXT3", 32, 8, 1);
    fails += TestFormat(dev, D3DFMT_A8R8G8B8, "A8R8G8B8", 128, 64, 0);
    fails += TestFormat(dev, D3DFMT_X8R8G8B8, "X8R8G8B8", 16, 16, 1);
    fails += TestFormat(dev, D3DFMT_R5G6B5, "R5G6B5", 64, 32, 2);
    fails += TestFormat(dev, D3DFMT_A1R5G5B5, "A1R5G5B5", 8, 8, 1);
    fails += TestFormat(dev, D3DFMT_L8, "L8", 32, 32, 0);
    fails += TestFormat(dev, D3DFMT_A8, "A8", 16, 16, 1);
    char err[128] = "";
    if (DdsLoad(dev, "does_not_exist.dds", err, sizeof(err))) { printf("missing file should fail\n"); ++fails; } else printf("missing   -> %s\n", err);
    printf(fails ? "FAILED (%d)\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
