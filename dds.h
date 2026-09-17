// Minimal DDS reader/writer for D3D9 textures. No D3DX dependency.
#pragma once
#include <d3d9.h>

// Creates a MANAGED texture from a .dds file (DXT1/3/5, BC1-3 via DX10 header,
// A8R8G8B8/X8R8G8B8/R8G8B8/R5G6B5/A1R5G5B5/A4R4G4B4/L8/A8L8). Returns null on failure and fills err.
IDirect3DTexture9* DdsLoad(IDirect3DDevice9* dev, const char* path, char* err, int errLen);
// Writes every mip level of a texture as .dds, in the texture's own format. Render targets are read
// back through system memory. Returns false and fills err on failure.
bool DdsSave(IDirect3DTexture9* tex, const char* path, char* err, int errLen);
