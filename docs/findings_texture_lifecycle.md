# SPEED2.EXE D3D texture lifecycle (static analysis, 2026-09-05)

## Structures

`TextureInfo` (0x7C) owns a 0x20-byte `D3DTexturePlatInfo` at `+0x00`:

| platinfo | field |
|---|---|
| +0x00 | next (live-texture list) |
| +0x04 | prev |
| +0x14 | D3DFORMAT (0x15 A8R8G8B8 default; 0x29 P8 is CPU-expanded to A8R8G8B8 at upload) |
| +0x18 | IDirect3DTexture9* (the only game-owned copy) |

Live list sentinel: 0x872B4C (next) / 0x872B50 (prev). Count of created textures: 0x864F50.
Allocation: `malloc(0x7C)` @0x5CE569 (TextureInfo), `malloc(0x20)` @0x5CE575 (platinfo).

## Functions

| address | function |
|---|---|
| 0x5CE170 | `TextureInfo::Upload()` thiscall, no stack args. Queues the old texture for release, CreateTexture MANAGED at 0x5CE2FB (out = &platinfo+0x18), mip loop LockRect/memcpy/UnlockRect ignoring pitch, level size = mip0size >> (2*level) |
| 0x5CE2D7 | reduced CreateTexture variant when g_TextureMipSkip (0x870794) != 0 |
| 0x5CAAA0 | `TextureInfo::Destroy()` thiscall: pushes platinfo+0x18 onto the deferred release queue 0x8763B0 (push = thiscall 0x479130), zeroes the field, unlinks |
| 0x5CE4C0 | `TextureFlushPending()` releases up to 3 queued interfaces per call (`while (Release() != 0)`) |
| 0x5CE400 | `TextureReleaseAll()` drains the live list and the queue |
| 0x5BCC30 | `TextureBind(TextureInfo*)` cdecl. Early-out cache: 0x870940 (TextureInfo*) and 0x870944 (shader). Shader path: `ID3DXEffect::SetTexture` (vtbl +0xD0) at 0x5BCC8E; fixed-function path: device SetTexture(0, tex) at 0x5BCCA1. Callers: 0x5BB40A, 0x5C0E46, 0x5C530B, 0x5C5698, 0x5C576F, 0x5C73CE, 0x5CF4C6 |
| 0x5B9D90 | `ClearAllTextureStages()` SetTexture(0..7, NULL) |
| 0x5B96A0 | `TextureLock(TextureInfo*)` LockRect level 0 |
| 0x5D1C40 | device reset handler; no texture recreation loop (MANAGED pool) |
| 0x43DB50 | string hash (h = h*33 + c, init 0xFFFFFFFF) |
| 0x4901D0 | `GetTextureInfo(hash, returnDefault, includeUnloaded)` |

Device SetTexture (vtbl +0x104) call sites: 0x5B9D9E, 0x5BCCA1, 0x5C73E2, 0x5C7783. Only 0x5BCCA1 passes a real
texture; the shader path goes through statically linked D3DX9, which calls the same device method internally.
`ID3DXBaseEffect::SetTexture` (+0xD0) sites: 29, e.g. 0x5BC72A .. 0x65EAF2.

## Consequences for the plugin

- Attribution texture -> TextureInfo: hook Upload (TLS flag) + device CreateTexture (done).
- Substitution at device SetTexture level works for both bind paths; zero 0x870940 after a swap so the very next
  bind of the same TextureInfo reaches D3D again (done in SetShown).
- Records die when the game's texture reaches refcount 0 in the flush (Release hook, done).
- MANAGED replacements survive device reset without extra work.
- Alternative swap recipe (not used, struct write): write new pointer to platinfo+0x18, push old pointer via
  0x479130(0x8763B0, old), zero 0x870940.

## TexturePack runtime (second analysis, kb.h section "EA Black Box TexturePack (TPK) runtime")

- TextureInfo runtime fields: +0x2C class name hash, +0x53 UsedFlag, +0x55 AlphaUsageType,
  **+0x68 owner LoadedTexturePack\***, +0x6C ClassTexture*, +0x70/+0x74 pixel/palette data.
- LoadedTexturePack (slot pool 0x82DB0C): +0x00/+0x04 list links, **+0x08 char Name[0x20]**, +0x28 char Filename[0x40],
  +0x68 name hash, +0x70 header*, +0x74 texture count. Global list sentinel 0x830AF0 / 0x830AF4 (MRU order).
- Pack header (chunk 0x33310001): +0x04 Name[0x1C], +0x20 Filename[0x40], +0x74 sorted {hash, TextureInfo*} table.
- GetTextureInfo 0x4901D0 (cdecl: hash, assertIfMissing, skipValidation) walks the pack list, per-pack lookup
  0x48FE00 (thiscall), bsearch 0x488BC0, bloom byte array 0x833784[hash & 0x1FFF]; default texture 0x82DB08 (hash 0x66994F4A).
- Pack parser 0x494380, unloader 0x494DD0, data region load/unload 0x494A50 / 0x494B10 (calls Destroy 0x5CAAA0 at 0x494B87).
- Plugin uses only +0x68 -> +0x08 (read, SEH-guarded) for the "pack" column.
