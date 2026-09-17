# Format research (2026-09-05, from Nikki / TexWizard / nfsu2-re sources)

## TPK texture record (Underground 2, 0x7C bytes, chunk 0x33310004)

| offset | size | field |
|---|---|---|
| 0x00 | 12 | padding on disk; at runtime used by the engine (0x00 = platform-info pointer, see findings) |
| 0x0C | 24 | name, NUL-terminated |
| 0x24 | 4 | name hash (BinKey) |
| 0x28 | 4 | class key (default 0x001A93CF) |
| 0x30 | 4 | data offset |
| 0x34 | 4 | palette offset (-1 = none) |
| 0x38 | 4 | data size |
| 0x3C | 4 | palette size |
| 0x40 | 4 | area / mip0 size |
| 0x44 | 2 | width |
| 0x46 | 2 | height |
| 0x48/0x49 | 1 | log2 width / height |
| 0x4A | 1 | compression (see enum) |
| 0x4B | 1 | palette compression |
| 0x4C | 2 | palette count |
| 0x4E | 1 | mip levels |
| 0x4F | 1 | tileable UV |
| 0x50 | 1 | bias level |
| 0x51 | 1 | rendering order |
| 0x52 | 1 | scroll type |
| 0x53 | 1 | used flag |
| 0x54 | 1 | apply alpha sort |
| 0x55 | 1 | alpha usage (0 none, 1 punch-through, 2 modulated) |
| 0x56 | 1 | alpha blend type |
| 0x57 | 1 | flags |
| 0x58 | 1 | mipmap bias type |
| 0x5A.. | | scroll timestep / speed S,T / offset S,T / scale S,T (shorts) |
| 0x68..0x78 | | runtime fields (0x70 pixel data pointer, 0x74 palette pointer per kb.h) |

Compression byte (0x4A): 0x22 DXT1, 0x24 DXT3, 0x26 DXT5, 0x20 32-bit, 0x18 24-bit, 0x08 8-bit palette,
0x04 4-bit palette, 0x10/0x11/0x12 16-bit, 0x28 L8. Palette data precedes the pixel data; textures are
128-byte aligned in the data block; mips are concatenated largest first.

## Hash

Texture names use the game's case-sensitive string hash (SPEED2.EXE 0x43DB50), identical to Nikki BinHash:

```c
unsigned h = 0xFFFFFFFF; for each byte c: h = h * 33 + c;
```

Names are conventionally upper case, the hash does not fold case.

## Game functions (SPEED2.EXE v1.2, 4,800,512 bytes)

- `0x4901D0  TextureInfo* __cdecl GetTextureInfo(unsigned hash, int returnDefault, int includeUnloaded)`
- `0x43DB50  unsigned __cdecl bStringHash(const char*)`
- `0x48B1F0  CreateTexturePackSlotPool()`

## Other tools

- Binary (SpeedReflect, library "Nikki") edits TPK chunks offline; imports standard DXT1/3/5 and 24/32-bit DDS as-is.
- TexWizard is a hash remapper: it loads an extra `textures.bin` chunk file via the game's own resource loader and
  detours every GetTextureInfo call site to substitute name hashes from a JSON map. No live editing, no D3D hooks.
