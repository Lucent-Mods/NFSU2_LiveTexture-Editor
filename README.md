# NFSU2 LiveTexture Editor

An in-game texture browser and live texture replacer for **Need for Speed Underground 2**.

Open an overlay while you drive, see every texture the game is using right now, point at one to find
it on screen, export it as `.dds`, edit it in Photoshop / GIMP / Paint.NET, hit save — and the change
is in the game the same moment. No dumping, no repacking, no restart.

Think of it as the RTX Remix texture panel for the vanilla renderer, plus a workflow that ends in a
regular [TexWizard](https://github.com/R-033/texwizard)-style texture pack you can ship
to people who do not have this plugin.

> The plugin file is called `NFSU2_LiveTextures.asi`; that is the name you will see in the game folder,
> the INI and the log.

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Installation](#installation)
- [Quick start](#quick-start)
- [The overlay](#the-overlay)
- [The replacement folder](#the-replacement-folder)
- [Address names](#address-names)
- [Shipping your work: TexWizard export](#shipping-your-work-texwizard-export)
- [Configuration](#configuration)
- [How it works](#how-it-works)
- [Building](#building)
- [Antivirus false positives](#antivirus-false-positives)
  - ["Keylogger" / keyboard capture](#keylogger--keyboard-capture)
- [Troubleshooting](#troubleshooting)
- [Credits](#credits)

## Features

- **Texture browser** – every texture the game binds, with name, hash, texture pack, size, format,
  mip count and how often it is used. Table or thumbnail grid, filter by name, sort by name / size /
  use / newest.
- **"Bound now"** – narrows the list down to what is on screen in the current scene. **Freeze** holds
  that list still while you look through it.
- **Highlight** – replaces a texture with a loud magenta checkerboard so you can see where in the world
  it is used. Tick it to keep it, or just **hover** over the list and watch the checkerboard jump around
  on screen.
- **Export** – writes the game's texture as `.dds` with all mip levels in its original format. One
  texture, or tick a bunch and export them in one go. Render targets can be exported as well.
- **Live import** – any `.dds` (DXT1/3/5, BC1‑3, 32‑bit, 16‑bit, L8/A8L8/A8) becomes the
  replacement immediately. The replacement may have a different size and format than the original.
- **Hot reload** – files in the replacement folder are watched. Save in your image editor, look at the
  game.
- **Auto apply** – whatever is in the replacement folder is put on as soon as the game loads the matching
  texture, so your work survives restarts, track changes and streaming.
- **TexWizard export** – turns the current set of replacements into a `meta.json` + renamed `.dds` files,
  ready to be imported into a `textures.bin` with Binary.
- **Stays out of the way** – with the overlay closed the plugin costs practically nothing, and it is
  built to coexist with ReShade and other ASI plugins that hook the same device.

## Requirements

- Need for Speed Underground 2, `SPEED2.EXE` v1.2 with a size of **4,800,512 bytes** - the
  executable most mods target. The plugin checks the code it hooks at startup: on a
  different executable textures simply have no names, it does not crash.
- An ASI loader, e.g. [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader)
  (as `dinput8.dll` in the game folder). If you already run widescreen fixes or Extra Options, you have one.

## Installation

1. Download or [build](#building) `NFSU2_LiveTextures.asi`.
2. Copy `NFSU2_LiveTextures.asi` and `NFSU2_LiveTextures.ini` into the game's `scripts\` folder.
3. Start the game and press **F2**.

The replacement folder `scripts\NFSU2_LiveTextures\` is created the first time you export something.

To uninstall, delete the `.asi`, the `.ini`, the `.log` and that folder. Nothing in the game's own files
is ever modified.

## Quick start

1. Drive to the thing you want to retexture and press **F2**.
2. Leave **bound now** ticked and move the mouse over the list. The texture under the mouse turns into a
   magenta checkerboard on screen, so you find the right one in seconds.
3. Click it, then **Export to folder**.
4. Open `scripts\NFSU2_LiveTextures\<NAME>.dds` in your image editor, change it, save.
5. Look at the game. Save again. Look again.

**Restore original** drops a replacement; deleting the file from the folder does the same.

## The overlay

| Control | What it does |
|---|---|
| `open` | Opens the replacement folder in Explorer. |
| `rescan` | Applies every file in the folder that matches a loaded texture, right now. |
| `export TexWizard pack` | See [below](#shipping-your-work-texwizard-export). |
| `clear highlights` | Unticks every highlight. |
| `save INI` | Writes the current settings (hot reload, auto apply, thumbnail size, …) to the INI. |
| `hot reload` / `auto apply` | Same as the INI switches, changeable on the fly. |
| filter box | Matches the texture name (the hash, for textures without one), the pack name and the address name. |
| `bound now` | Only textures used during the last 30 frames. |
| `freeze` | Holds the list as it is. Actions such as rescan or restore still refresh it. |
| `hover highlight` | Checkerboard on whatever list entry the mouse is over. |
| `named only` / `replaced only` | Hide render targets and other unnamed textures / show only your work. |
| `grid` | Thumbnail grid instead of the table; `thumb` sets the cell size. |
| checkbox column, Ctrl+click | Mark textures for the batch export. `mark shown` marks the whole filtered list. |
| `export marked (N)` | Exports all marked textures into the folder. |

The panel on the right shows the selected texture next to its replacement, and has the per-texture
actions: **Highlight**, **Export to folder**, **Export (address)**, **Export as…**, **Import DDS…** and
**Restore original**.

While the overlay is open the game does not receive keyboard or mouse input (`InputBlock`, and
`InputGuardModules` for input plugins that bypass DirectInput), so typing in
the filter box does not also steer the car. The status line at the top shows how much frame time the
plugin's hooks take while the overlay is open.

## The replacement folder

`scripts\NFSU2_LiveTextures\` by default, see `Folder` in the INI. A file in it is matched to a texture
by its file name:

| File name | Matches |
|---|---|
| `SPEED2.EXE_0x1FF7345A.dds` | exactly the texture object at that address – [this session only](#address-names) |
| `0x1A2B3C4D.dds` | the texture with that name hash |
| `HEADLIGHT_GLASS.dds` | the texture with that name (not case-sensitive) |

If a texture has both an address file and a name or hash file, the address file wins.

Supported input: DXT1, DXT3, DXT5 (also written as BC1/BC2/BC3 with a DX10 header), A8R8G8B8, X8R8G8B8,
A8B8G8R8, X8B8G8R8, R8G8B8 (if your GPU takes it, most do not), R5G6B5, A1R5G5B5, X1R5G5B5, A4R4G4B4, L8, A8L8 and A8. DXT textures need a
width and height that are multiples of 4. Include mipmaps when you save – the file is used as it is, the
plugin does not generate any, and a texture without mipmaps shimmers in the distance. Cube maps and
volume textures are not supported. A file that fails to load gets one line in the log that says why, and
is tried again as soon as it is saved again.

## Address names

Some textures have no name: render targets, movie frames, things the game creates on the fly. And
sometimes two different textures share a name. For those cases every texture also has an *address name*,
`SPEED2.EXE_0x` followed by the memory address of the game's texture object. The detail panel shows it
with a copy button, the filter finds it, **Export (address)** writes a file with that name, and such a
file in the folder is put on exactly that texture, hot reload included.

Keep in mind what an address is: it belongs to the running session. After a restart the game puts its
textures somewhere else, and when a texture is unloaded its address can be handed to another one. Address
files are a tool for the session you are working in, not something to ship. Unnamed textures are only
discovered while the overlay is open, so open it once before you rely on an address file for one of them.

## Shipping your work: TexWizard export

This plugin is a workbench, not a distribution format. When you are done:

1. Click **export TexWizard pack**. This writes `<game>\TexturePacks\<PackName>\meta.json` with one
   `["OLD_NAME", "OLD_NAME_LT"]` pair per replaced texture, and copies your files to
   `<game>\TexturePacks\<PackName>\dds\OLD_NAME_LT.dds`.
2. Import the files from `dds\` into a `textures.bin` with [Binary](https://github.com/SpeedReflect/Binary),
   using those new names, and put it next to the `meta.json`.
3. TexWizard loads the pack; this plugin is no longer needed.

Pack name and suffix are set in the `[TexWizard]` section of the INI. Textures without a name and hash
cannot be addressed by TexWizard and are left out.

## Configuration

`NFSU2_LiveTextures.ini`, next to the `.asi`:

| Section | Key | Default | Meaning |
|---|---|---|---|
| `Textures` | `Folder` | `NFSU2_LiveTextures` | Replacement folder, relative to the plugin unless absolute. |
| | `AutoApply` | `1` | Apply matching files when the game loads a texture, and files dropped into the folder later. |
| | `HotReload` | `1` | Watch applied files and reload them when they change. |
| | `HotReloadMs` | `500` | How often to look (minimum 100). |
| `TexWizard` | `PackName` | `LiveTextures` | `TexturePacks\<PackName>\` |
| | `Suffix` | `_LT` | New texture name = old name + suffix. |
| `Overlay` | `Enabled` | `1` | `0` = no overlay and no hotkey; auto apply and hot reload keep working. |
| | `Key` | `113` (F2) | Virtual-key code: 112 = F1, 114 = F3, 45 = Insert, 36 = Home, 35 = End, … |
| | `InputBlock` | `1` | Hide keyboard and mouse from the game while the overlay is open. |
| | `InputGuardModules` | `NFSU_XtendedInput` | Plugins that read the keyboard for the game and have to be held back too. `NFSU_XtendedInput.asi` reads it straight from Windows and never touches DirectInput, so without this the car keeps driving while the overlay is open. A name matches anywhere in the file name; separate several with commas. |
| | `ThumbSize` | `96` | Grid cell size, 32–256. |
| | `HoverHighlight` | `1` | Checkerboard on the list entry under the mouse. |
| `Misc` | `Log` | `1` | Write `NFSU2_LiveTextures.log`. |
| `Debug` | `HookUpload`, `HookBind`, `HookSetTexture`, `HookRelease` | `1` | Switch single hooks off to track down a conflict or a performance problem. Needs a restart. |
| | `StatsEverySec` | `5` | Log a line with per-frame call counts of every hook, `0` = off. |

## How it works

The short version: the plugin never writes to the game's data structures. It watches which D3D texture
belongs to which game texture, and swaps textures at the last possible moment, when they are bound to
the device.

**Naming textures.** The engine uploads every asset texture through one function,
`TextureInfo::Upload` (`0x5CE170`). The hook on it does nothing but note "this thread is uploading
record X". The `IDirect3DDevice9::CreateTexture` call the engine makes inside of it is hooked as well,
and that is where the new `IDirect3DTexture9` gets tied to the engine's record – name at `+0x0C`, name
hash at `+0x24`, owning pack at `+0x68`. Textures that show up without going through `Upload` are listed
as unnamed.

**Showing a replacement.** `IDirect3DDevice9::SetTexture` is hooked, and hands D3D the replacement (or
the checkerboard) in place of the game's texture. The engine keeps its own pointer and never knows. Its
little "same texture as last time, skip the bind" cache at `0x870940` is cleared after every swap so that
the change shows on the very next draw.

**Doing that fast.** The game calls `SetTexture` around 20,000 times per frame and `Release` around
40,000 times, because the D3DX effect framework re-sets every sampler for every pass. A lock and a hash
map lookup in that path cut the frame rate in half. So the hook only reads an immutable, sorted table of
the active swaps and does a binary search in it. When a swap changes, a new table is built, published
with a single atomic pointer exchange and the old one is freed 60 frames later. With nothing replaced
the table pointer is null and the hook is a compare and a jump. Usage statistics are only collected while
the overlay is open.

**Cleaning up.** `IDirect3DTexture9::Release` is hooked; when a game texture reaches a reference count
of zero its record and its replacement go away. Replacements are not released on the spot but a few
frames later, because the overlay may still have them in its draw list.

**The overlay.** [Dear ImGui](https://github.com/ocornut/imgui) on the game's own device. The plugin
redirects `Direct3DCreate9` and `DirectInput8Create` in the *game's import table* rather than patching
the DLL exports, catches `CreateDevice` and hooks `EndScene` / `Reset` with
[MinHook](https://github.com/TsudaKageyu/minhook) the moment the device exists. Exports of system DLLs
are shared between all mods in the process; the game's import table is not, which is what keeps this
compatible with ReShade and other plugins.

**DDS.** A small reader/writer of its own in `dds.cpp`, no D3DX needed. `tests\` has a round-trip test
for it.

### Source layout

| File | |
|---|---|
| `dllmain.cpp` | Entry point, INI, log. |
| `textures.cpp` | The game hooks, the texture registry, replacement, hot reload, TexWizard export. Start here. |
| `overlay.cpp` | Device and input hooks, ImGui setup. |
| `overlay_ui.inc` | The overlay window itself. |
| `dds.cpp`, `dds.h` | DDS load / save. |
| `plugin.h` | The interface between the files above. |
| `docs\` | Reverse-engineering notes: TPK record layout, name hash, texture lifecycle in `SPEED2.EXE`. |
| `third_party\` | Dear ImGui 1.92 and MinHook, unmodified. |

## Building

Visual Studio 2022 or newer with the *Desktop development with C++* workload. The game is 32-bit, so
the plugin has to be as well.

```bash
msbuild NFSU2_LiveTextures.vcxproj -p:Configuration=Release -p:Platform=Win32
```

The result is `Release\NFSU2_LiveTextures.asi`. The project file names the `v145` toolset; if your Visual
Studio is older, change `PlatformToolset` to what you have (`v143` for VS 2022). Everything it needs is in
the repository.

The DDS round-trip test is built with `tests\build_test.bat` (adjust the path to `vcvars32.bat` in it)
and run as `tests\dds_roundtrip.exe`.

## Antivirus false positives

Windows Defender and other scanners sometimes flag the `.asi` as something like
`Trojan:Win32/Wacatac.C!ml` or `Trojan:Win32/Sabsik.FL.A!ml`. It is a false positive, and it is worth
understanding why it happens to this kind of tool in particular.

The `!ml` suffix means the verdict comes from a machine-learning heuristic, not from a signature of a
known malware family. What the heuristic reacts to is the technique, not the intent: a plugin like this
redirects entries in the game's import table, allocates executable memory and writes jump instructions
into loaded code. That is what a function hook *is* — and it is also what a code injector does. Every
ASI plugin, ReShade and most trainers get flagged for it sooner or later. On top of that the file is
unsigned and downloaded by a handful of people, so it has no reputation to balance the score out.

How volatile these verdicts are: two builds of *identical source code with the same compiler* can land
on opposite sides, because the optimiser lays the code out slightly differently each time and the
heuristic works on a fuzzy match of the binary. One build of this plugin was flagged while another one,
byte-different but functionally the same, was not.

What you can check for yourself:

- The full source is in this repository — build it yourself and you get the same tool.
- The plugin imports no networking DLLs at all. Its imports are `KERNEL32`, `USER32`, `COMDLG32`
  (the file dialogs), `SHELL32` (the *open folder* button) and `IMM32` (ImGui's text input). No
  `WININET`, no `WS2_32`, no `ADVAPI32` — it cannot phone home, touch the registry or start processes.
- It writes only to its own folder: the `.dds` files you export, the log and the INI.
- It never injects into any process. Everything it patches is inside the game that loaded it.

### "Keylogger" / keyboard capture

Some VirusTotal engines and sandbox reports go further and tag the plugin as a **keylogger**. That
tag is not pulled out of thin air, and it deserves a straight answer rather than a shrug: the plugin
really does touch the keyboard, and it uses exactly the APIs a keylogger uses.

Here is every one of them and why it is there.

| What it does | Why |
|---|---|
| Calls `GetAsyncKeyState` once per frame | To notice that you pressed the overlay key (F2) when the DirectInput route below is not available. |
| Hooks `IDirectInputDevice8::GetDeviceState` | This is how the game reads the keyboard. The hook receives the full 256-byte key state array, reads **one** byte - the scan code of the overlay key - and leaves the rest untouched. |
| Hooks `IDirectInputDevice8::GetDeviceData` | Same thing for buffered input: it looks for the overlay key's scan code and ignores every other event. |
| Zeroes the game's input buffer | Only while the overlay is open, so typing in the filter box does not also steer the car. That is input *suppression*, and it stops the moment you close the overlay. |
| Subclasses the game window and forwards messages to Dear ImGui | So the overlay's text box, checkboxes and scrolling work at all. |

An automated analyser sees "reads global key state, intercepts keyboard device reads, hooks the window
procedure" and reports a keylogger. The description of the *mechanism* is fair. The conclusion about the
*purpose* is what is wrong, and that part is checkable:

- **Nothing is stored.** There is no keystroke buffer anywhere in the code. The DirectInput hooks keep a
  single `bool` - "is the overlay key down right now".
- **Nothing is written.** The only files the plugin creates are the `.dds` textures you export, the
  `.ini`, the TexWizard `meta.json` and `NFSU2_LiveTextures.log`. Open the log: it contains hook status
  lines and texture statistics, and never a key. Set `Log=0` and it writes nothing at all.
- **Nothing can be sent.** The binary imports no networking library - no `WININET`, no `WS2_32`, no
  `WINHTTP`. A keylogger that cannot store, write or transmit anything is not a keylogger.
- **It only runs inside the game.** The hooks live in the process that loaded the plugin. Nothing is
  installed system-wide: no `SetWindowsHookEx`, no driver, no service, no autostart, no registry entry.
  Close the game and nothing of it remains.

If you want to check rather than trust: build it yourself, or search the sources for the APIs in the
table above - they appear in `overlay.cpp` and nowhere else, in the few lines shown there.

If your scanner removes the file, report it as a false positive at
[Microsoft's submission page](https://www.microsoft.com/en-us/wdsi/filesubmission) — that is the only
thing that fixes it for everyone rather than just for you. Otherwise add the game's `scripts\` folder
to your exclusions, and only do that if you got the file from this repository's releases.

## Troubleshooting

Look at `scripts\NFSU2_LiveTextures.log` first. It lists every hook that was installed, every
replacement that was applied and the reason for every file that was refused.

- **F2 does nothing** – check that the ASI loader works (does the log file exist?) and that no other
  plugin uses the same key. Change `Key` in the INI.
- **Textures have no names, only addresses** – the log says `unexpected bytes - wrong SPEED2.EXE?`. Your
  executable is a different build than the one this was made for.
- **My file is not picked up** – the name has to match the texture's name exactly, without extra
  suffixes; the log tells you why a file failed to load. Most common: DXT with a size that is not a
  multiple of 4, or a format such as BC7 that D3D9 does not know.
- **Frame rate drops while the overlay is open** – that is the usage tracking; it stops when you close
  the overlay. If it drops with the overlay closed, switch the hooks off one by one in `[Debug]` and
  please open an issue with the `stats:` lines from the log.
- **Crash on startup together with another mod** – try `Enabled=0` in `[Overlay]` and the `[Debug]`
  switches to find the hook that collides, and open an issue naming the other mod.

## Credits

- [Dear ImGui](https://github.com/ocornut/imgui) by Omar Cornut (MIT)
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-Clause)
- The NFS modding community, whose tools and notes on the TPK format this builds on – in particular
  Binary, TexWizard, Extra Options and nfsu2-re.

Not affiliated with or endorsed by Electronic Arts. Need for Speed is a trademark of Electronic Arts Inc.
You need your own copy of the game; this repository contains no game files.
