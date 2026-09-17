// Overlay UI (included by overlay.cpp): texture browser, preview, replace / export / highlight.
//
// The UI never touches the registry directly. It works on a snapshot - a copy of all records that
// is refreshed twice a second - and goes back to textures.cpp by id for anything that has to be
// current (thumbnails, the detail panel, every action). Textures come and go while the game streams
// the world, so a pointer from a snapshot may be dead by the time it would be drawn.

namespace {

constexpr int kSnapshotMax = 8192;      // far more than the game ever has loaded at once
std::vector<TexRecord> g_snap;
DWORD g_snapTick = 0;                   // when the snapshot was taken; set to 0 to force a refresh next frame
unsigned g_snapFrame = 0;               // frame number at that moment - "bound now" is judged against this, not the live frame
bool  g_snapDirty = true;
std::vector<const TexRecord*> g_view;   // filtered + sorted subset of g_snap, rebuilt only when inputs change
char  g_viewKey[96] = "";              // filter + checkboxes + sort mode the view was built for
int   g_selected = 0;
char  g_filter[64] = "";
bool  g_onlyBound = true, g_onlyNamed = false, g_onlyReplaced = false, g_gridView = false;
bool  g_freeze = false;  // the list keeps the snapshot it has: "bound now" stops churning while you look at it
int   g_hoverNow = 0;    // the row or cell the mouse is over this frame
std::set<int> g_marked;  // textures ticked for the batch export (ids; a texture that goes away simply exports nothing)
int   g_sortMode = 0;   // 0 name, 1 size, 2 binds, 3 newest
char  g_uiStatus[256] = "";

// Keeps the next widget on the current line when it fits, otherwise wraps to a new line.
void FlowNext(float itemWidth)
{
    ImGuiStyle& st = ImGui::GetStyle();
    float lineEnd = ImGui::GetItemRectMax().x + st.ItemSpacing.x + itemWidth;
    if (lineEnd < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) ImGui::SameLine();
}
float ButtonWidth(const char* label) { return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2; }
float CheckWidth(const char* label) { return ImGui::CalcTextSize(label).x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x; }

void Status(const char* fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(g_uiStatus, sizeof(g_uiStatus), fmt, ap); va_end(ap);
}

void RefreshSnapshot()
{
    DWORD now = GetTickCount();
    if (g_freeze && g_snapTick != 0 && !g_snap.empty()) return;   // frozen: only an explicit action (g_snapTick = 0) refreshes
    if (now - g_snapTick < 500 && !g_snap.empty()) return;
    g_snapDirty = true;
    g_snapTick = now;
    g_snapFrame = TexturesFrame();
    g_snap.resize(kSnapshotMax);
    int n = TexturesSnapshot(g_snap.data(), kSnapshotMax);
    g_snap.resize(n);
}

ImTextureRef TexRef(IDirect3DTexture9* t) { return ImTextureRef(reinterpret_cast<ImTextureID>(t)); }

const char* DisplayName(const TexRecord& r, char* buf, int len)
{
    if (r.name[0]) return r.name;
    if (r.hash) { snprintf(buf, len, "0x%08X", r.hash); return buf; }
    snprintf(buf, len, "<unnamed %p>", r.orig);
    return buf;
}

// A name that works as a file name: the texture name, the TPK hash, or - for textures without either -
// the address name (the "<unnamed ...>" display name has characters Windows refuses in file names).
const char* FileStem(const TexRecord& r, char* buf, int len)
{
    if (r.name[0]) return r.name;
    if (r.hash) { snprintf(buf, len, "0x%08X", r.hash); return buf; }
    TexturesAddressName(r, buf, len);
    return buf;
}

// "Bound now" means used within the last 30 frames - a single frame would make the list flicker.
bool PassesFilter(const TexRecord& r, unsigned frame)
{
    if (g_onlyBound && r.lastFrame + 30 < frame) return false;
    if (g_onlyNamed && !r.name[0]) return false;
    if (g_onlyReplaced && !r.repl) return false;
    if (g_filter[0]) {
        char nb[32]; const char* n = DisplayName(r, nb, sizeof(nb));
        char an[MAX_PATH]; TexturesAddressName(r, an, sizeof(an));   // search by address too: "1FF7345A" finds it
        char a[MAX_PATH + 96], b[64]; snprintf(a, sizeof(a), "%s %s %s", n, r.pack, an); strncpy(b, g_filter, 63); b[63] = 0;
        _strupr(a); _strupr(b);
        if (!strstr(a, b)) return false;
    }
    return true;
}

void SortView(std::vector<const TexRecord*>& v)
{
    auto byName = [](const TexRecord* a, const TexRecord* b) { char x[32], y[32]; return _stricmp(DisplayName(*a, x, 32), DisplayName(*b, y, 32)) < 0; };
    switch (g_sortMode) {
    case 1: std::sort(v.begin(), v.end(), [](const TexRecord* a, const TexRecord* b) { return a->width * a->height > b->width * b->height; }); break;
    case 2: std::sort(v.begin(), v.end(), [](const TexRecord* a, const TexRecord* b) { return a->binds > b->binds; }); break;
    case 3: std::sort(v.begin(), v.end(), [](const TexRecord* a, const TexRecord* b) { return a->id > b->id; }); break;
    default: std::sort(v.begin(), v.end(), byName); break;
    }
}

void FolderPath(char* out)
{
    if (g_cfg.texDir[1] == ':' || g_cfg.texDir[0] == '\\') snprintf(out, MAX_PATH, "%s", g_cfg.texDir);
    else snprintf(out, MAX_PATH, "%s\\%s", g_baseDir, g_cfg.texDir);
}

// Standard Windows file dialog, opened in the replacement folder. It blocks the render thread while
// it is open, so the game simply stands still behind it.
bool PickFile(bool save, const char* suggested, char* out)
{
    char folder[MAX_PATH]; FolderPath(folder);
    strncpy(out, suggested ? suggested : "", MAX_PATH - 1); out[MAX_PATH - 1] = 0;
    OPENFILENAMEA ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hWnd;
    ofn.lpstrFilter = "DDS textures (*.dds)\0*.dds\0All files\0*.*\0";
    ofn.lpstrFile = out; ofn.nMaxFile = MAX_PATH;
    ofn.lpstrInitialDir = folder;
    ofn.lpstrDefExt = "dds";
    // NOCHANGEDIR matters: the game opens its files with relative paths.
    ofn.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return save ? GetSaveFileNameA(&ofn) != 0 : GetOpenFileNameA(&ofn) != 0;
}

void ExportToFolder(const TexRecord& r, bool byAddress)
{
    char folder[MAX_PATH]; FolderPath(folder);
    CreateDirectoryA(folder, nullptr);
    char stem[MAX_PATH], path[MAX_PATH];
    const char* s = stem;
    if (byAddress) TexturesAddressName(r, stem, sizeof(stem)); else s = FileStem(r, stem, sizeof(stem));
    snprintf(path, sizeof(path), "%s\\%s.dds", folder, s);
    char err[128] = "";
    if (TexturesExportToFile(r.id, path, err, sizeof(err))) Status("exported %s (edit it in place, hot reload picks it up)", path);
    else Status("export failed: %s", err);
}

void ToggleMark(int id) { if (!g_marked.erase(id)) g_marked.insert(id); }

// Exports every marked texture to the folder under its file name, like the single "Export to folder".
void ExportMarked()
{
    char folder[MAX_PATH]; FolderPath(folder);
    CreateDirectoryA(folder, nullptr);
    int done = 0, failed = 0, gone = 0;
    char lastErr[128] = "";
    for (int id : g_marked) {
        TexRecord r;
        if (!TexturesFind(id, &r)) { ++gone; continue; }
        char stem[MAX_PATH], path[MAX_PATH];
        snprintf(path, sizeof(path), "%s\\%s.dds", folder, FileStem(r, stem, sizeof(stem)));
        char err[128] = "";
        if (TexturesExportToFile(id, path, err, sizeof(err))) ++done;
        else { ++failed; strncpy(lastErr, err, sizeof(lastErr) - 1); }
    }
    if (failed) Status("exported %d of %d marked textures to %s - %d failed (last: %s)", done, static_cast<int>(g_marked.size()), folder, failed, lastErr);
    else if (gone) Status("exported %d marked textures to %s (%d were no longer loaded)", done, folder, gone);
    else Status("exported %d marked textures to %s", done, folder);
}

// Draws tex (or the record's current texture when tex is null) fitted into a size x size cell.
// The texture is looked up live because snapshot pointers may already have been released.
void DrawThumb(const TexRecord& snap, float size, IDirect3DTexture9* tex = nullptr)
{
    TexRecord r = snap;
    if (!tex) { if (!TexturesFind(snap.id, &r)) { ImGui::Dummy(ImVec2(size, size)); return; } tex = r.shown ? r.shown : r.orig; }
    float w = static_cast<float>(r.width), h = static_cast<float>(r.height);
    if (w <= 0 || h <= 0) { ImGui::Dummy(ImVec2(size, size)); return; }
    float s = size / (w > h ? w : h);
    ImVec2 sz(w * s, h * s);
    ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), IM_COL32(40, 40, 40, 255));
    ImGui::SetCursorScreenPos(ImVec2(pos.x + (size - sz.x) * 0.5f, pos.y + (size - sz.y) * 0.5f));
    ImGui::Image(TexRef(tex), sz);
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(size, size));
}

// Table view. The clipper only submits the rows that are on screen, so a few thousand textures cost
// the same as thirty.
void DrawListView(const std::vector<const TexRecord*>& v, unsigned frame)
{
    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("textures", 8, flags)) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 22);    // mark for the batch export
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 36);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Pack", ImGuiTableColumnFlags_WidthFixed, 110);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableSetupColumn("Format", ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableSetupColumn("Binds", ImGuiTableColumnFlags_WidthFixed, 50);
    ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 70);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(v.size()), 36.f);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const TexRecord& r = *v[i];
            ImGui::TableNextRow();
            ImGui::PushID(r.id);
            // The row selectable spans every column and is submitted first, so the mark checkbox that
            // follows it wins the click on its own cell (AllowOverlap lets later items sit on top of it).
            ImGui::TableSetColumnIndex(2);
            char nb[32];
            bool sel = r.id == g_selected;
            if (ImGui::Selectable(DisplayName(r, nb, sizeof(nb)), sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) {
                if (ImGui::GetIO().KeyCtrl) ToggleMark(r.id); else g_selected = r.id;
            }
            if (ImGui::IsItemHovered()) g_hoverNow = r.id;
            ImGui::TableSetColumnIndex(0);
            bool marked = g_marked.count(r.id) != 0;
            if (ImGui::Checkbox("##mark", &marked)) ToggleMark(r.id);
            ImGui::TableSetColumnIndex(1);
            DrawThumb(r, 32);
            ImGui::TableSetColumnIndex(3); ImGui::TextDisabled("%s", r.pack);
            ImGui::TableSetColumnIndex(4); ImGui::Text("%dx%d", r.width, r.height);
            ImGui::TableSetColumnIndex(5); ImGui::TextUnformatted(FormatName(r.format));
            ImGui::TableSetColumnIndex(6); ImGui::Text("%u", r.binds);
            ImGui::TableSetColumnIndex(7);
            if (r.highlighted) ImGui::TextColored(ImVec4(1, 0.3f, 1, 1), "highlight");
            else if (r.repl) ImGui::TextColored(ImVec4(0.4f, 1, 0.4f, 1), "replaced");
            else if (r.lastFrame + 30 >= frame) ImGui::TextDisabled("bound");
            else ImGui::TextDisabled("idle");
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

// Thumbnail grid, clipped by rows of cells in the same way.
void DrawGridView(const std::vector<const TexRecord*>& v)
{
    float cell = static_cast<float>(g_cfg.thumbSize);
    float avail = ImGui::GetContentRegionAvail().x;
    int cols = static_cast<int>(avail / (cell + 12)); if (cols < 1) cols = 1;
    ImGui::BeginChild("grid", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGuiListClipper clipper;
    int rows = (static_cast<int>(v.size()) + cols - 1) / cols;
    clipper.Begin(rows, cell + 24);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int c = 0; c < cols; ++c) {
                int i = row * cols + c;
                if (i >= static_cast<int>(v.size())) break;
                const TexRecord& r = *v[i];
                if (c) ImGui::SameLine();
                ImGui::PushID(r.id);
                ImGui::BeginGroup();
                ImVec2 pos = ImGui::GetCursorScreenPos();
                DrawThumb(r, cell);
                char nb[32]; const char* n = DisplayName(r, nb, sizeof(nb));
                ImGui::PushClipRect(pos, ImVec2(pos.x + cell, pos.y + cell + 20), true);
                if (r.repl) ImGui::TextColored(ImVec4(0.4f, 1, 0.4f, 1), "%s", n); else ImGui::TextUnformatted(n);
                ImGui::PopClipRect();
                ImGui::EndGroup();
                if (ImGui::IsItemHovered()) { g_hoverNow = r.id; ImGui::SetTooltip("%s\n%dx%d %s, %d mips", n, r.width, r.height, FormatName(r.format), r.mips); }
                if (ImGui::IsItemClicked()) { if (ImGui::GetIO().KeyCtrl) ToggleMark(r.id); else g_selected = r.id; }
                if (r.id == g_selected) ImGui::GetWindowDrawList()->AddRect(pos, ImVec2(pos.x + cell, pos.y + cell), IM_COL32(255, 200, 0, 255), 0, 0, 2.f);
                if (g_marked.count(r.id)) {   // marked for the batch export: a cyan corner tick
                    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(pos.x + cell - 18, pos.y), ImVec2(pos.x + cell, pos.y + 18), IM_COL32(0, 200, 255, 230));
                    ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + cell - 14, pos.y + 1), IM_COL32(0, 0, 0, 255), "v");
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
}

// Right-hand panel: everything about the selected texture, looked up fresh every frame.
void DrawDetail()
{
    TexRecord r;
    if (!g_selected || !TexturesFind(g_selected, &r)) { ImGui::TextDisabled("Select a texture."); return; }
    char nb[32]; const char* n = DisplayName(r, nb, sizeof(nb));
    ImGui::TextWrapped("%s", n);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("hash 0x%08X  %dx%d  %s  %d mips  %s", r.hash, r.width, r.height, FormatName(r.format), r.mips, r.source == kSrcGame ? "asset" : "unnamed (not from a texture pack)");
    ImGui::TextWrapped("pack: %s", r.pack[0] ? r.pack : "-");
    char an[MAX_PATH]; TexturesAddressName(r, an, sizeof(an));
    ImGui::TextWrapped("address: %s", an);
    ImGui::PopStyleColor();
    FlowNext(ButtonWidth("copy"));
    if (ImGui::SmallButton("copy")) { ImGui::SetClipboardText(an); Status("copied %s", an); }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("binds %u, first frame %u, last frame %u", r.binds, r.firstFrame, r.lastFrame);
    ImGui::PopStyleColor();
    if (r.repl) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f, 1, 0.4f, 1)); ImGui::TextWrapped("replaced by %s%s", r.replPath, r.hotFile ? "  (watched)" : ""); ImGui::PopStyleColor(); }
    ImGui::Separator();

    float avail = ImGui::GetContentRegionAvail().x;
    float pv = r.repl ? (avail - 8) * 0.5f : avail;
    if (pv > 320) pv = 320;
    if (pv < 32) pv = 32;
    ImGui::BeginGroup(); ImGui::TextDisabled("game"); DrawThumb(r, pv, r.orig); ImGui::EndGroup();
    if (r.repl) {
        ImGui::SameLine();
        D3DSURFACE_DESC d = {}; r.repl->GetLevelDesc(0, &d);
        TexRecord rr = r; rr.width = d.Width; rr.height = d.Height;
        ImGui::BeginGroup(); ImGui::TextDisabled("replacement %ux%u %s", d.Width, d.Height, FormatName(d.Format)); DrawThumb(rr, pv, r.repl); ImGui::EndGroup();
    }
    ImGui::Separator();

    bool hl = r.highlighted;
    if (ImGui::Checkbox("Highlight on screen (magenta checkerboard)", &hl)) TexturesSetHighlight(r.id, hl);
    char stem[MAX_PATH]; const char* fs = FileStem(r, stem, sizeof(stem));
    if (ImGui::Button("Export to folder")) ExportToFolder(r, false);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes <folder>\\%s.dds. Edit that file; every save shows up in the game.", fs);
    FlowNext(ButtonWidth("Export (address)"));
    if (ImGui::Button("Export (address)")) ExportToFolder(r, true);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes <folder>\\%s.dds.\nA file with this name replaces exactly this texture object -\nonly while the game runs: addresses change after a restart.", an);
    FlowNext(ButtonWidth("Export as..."));
    if (ImGui::Button("Export as...")) {
        char path[MAX_PATH]; char sug[MAX_PATH]; snprintf(sug, sizeof(sug), "%s.dds", fs);
        if (PickFile(true, sug, path)) { char err[128] = ""; if (TexturesExportToFile(r.id, path, err, sizeof(err))) Status("exported %s", path); else Status("export failed: %s", err); }
    }
    FlowNext(ButtonWidth("Import DDS..."));
    if (ImGui::Button("Import DDS...")) {
        char path[MAX_PATH];
        if (PickFile(false, nullptr, path)) { char err[128] = ""; if (TexturesReplaceFromFile(r.id, path, err, sizeof(err))) Status("replaced %s with %s", n, path); else Status("import failed: %s", err); }
    }
    if (r.repl) { FlowNext(ButtonWidth("Restore original")); if (ImGui::Button("Restore original")) { TexturesRestore(r.id); g_snapTick = 0; Status("restored %s", n); } }
}

void DrawUI()
{
    RefreshSnapshot();
    unsigned frame = g_snapFrame;
    int total = 0, replaced = 0, bound = 0;
    TexturesStats(&total, &replaced, &bound);

    ImGui::SetNextWindowSize(ImVec2(1000, 680), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(30, 30), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("NFSU2 LiveTextures", &g_visible)) { ImGui::End(); TexturesSetHover(0); return; }
    g_hoverNow = 0;
    ImGui::TextWrapped("%.0f fps | %d textures known, %d binds last frame, %d replaced | hooks %.2f ms/frame", g_fps, total, bound, replaced, TexturesHookMs());
    char folder[MAX_PATH]; FolderPath(folder);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("folder: %s", folder);
    ImGui::PopStyleColor();
    if (ImGui::SmallButton("open")) { CreateDirectoryA(folder, nullptr); ShellExecuteA(nullptr, "open", folder, nullptr, nullptr, SW_SHOWNORMAL); }
    FlowNext(ButtonWidth("rescan"));
    if (ImGui::SmallButton("rescan")) { TexturesRescanFolder(); g_snapTick = 0; Status("folder rescanned"); }
    FlowNext(ButtonWidth("export TexWizard pack"));
    if (ImGui::SmallButton("export TexWizard pack")) {
        char dir[MAX_PATH], err[128] = "";
        int n = TexturesExportTexWizard(g_cfg.twPack, g_cfg.twSuffix, dir, sizeof(dir), err, sizeof(err));
        if (n < 0) Status("TexWizard export failed: %s", err);
        else Status("TexWizard: %d entries -> %s\\meta.json + dds\\*%s.dds (import those into textures.bin with Binary)", n, dir, g_cfg.twSuffix);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes TexturePacks\\%s\\meta.json for all replaced textures.\nNew names = old name + \"%s\" (INI [TexWizard]).", g_cfg.twPack, g_cfg.twSuffix);
    FlowNext(ButtonWidth("clear highlights"));
    if (ImGui::SmallButton("clear highlights")) TexturesClearHighlights();
    FlowNext(ButtonWidth("save INI"));
    if (ImGui::SmallButton("save INI")) { SaveConfig(); Status("INI saved"); }
    FlowNext(CheckWidth("hot reload"));
    bool hot = g_cfg.hotReload != 0; if (ImGui::Checkbox("hot reload", &hot)) g_cfg.hotReload = hot;
    FlowNext(CheckWidth("auto apply"));
    bool autoA = g_cfg.autoApply != 0; if (ImGui::Checkbox("auto apply", &autoA)) g_cfg.autoApply = autoA;
    if (g_uiStatus[0]) { ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.9f, 0.5f, 1)); ImGui::TextWrapped("%s", g_uiStatus); ImGui::PopStyleColor(); }
    ImGui::Separator();

    ImGui::SetNextItemWidth(200);
    ImGui::InputTextWithHint("##filter", "filter by name", g_filter, sizeof(g_filter));
    FlowNext(CheckWidth("bound now")); ImGui::Checkbox("bound now", &g_onlyBound);
    FlowNext(CheckWidth("freeze"));
    if (ImGui::Checkbox("freeze", &g_freeze)) { if (!g_freeze) g_snapTick = 0; }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keeps the list as it is: no texture joins or leaves it while frozen.\nRescan, restore and the like still refresh it.");
    FlowNext(CheckWidth("hover highlight"));
    bool hover = g_cfg.hoverHighlight != 0; if (ImGui::Checkbox("hover highlight", &hover)) { g_cfg.hoverHighlight = hover; if (!hover) TexturesSetHover(0); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The texture under the mouse shows the magenta checkerboard on screen while you hover it.\nThe ticked highlights stay as they are.");
    FlowNext(CheckWidth("named only")); ImGui::Checkbox("named only", &g_onlyNamed);
    FlowNext(CheckWidth("replaced only")); ImGui::Checkbox("replaced only", &g_onlyReplaced);
    FlowNext(90); ImGui::SetNextItemWidth(90); ImGui::Combo("##sort", &g_sortMode, "name\0size\0binds\0newest\0");
    FlowNext(CheckWidth("grid")); ImGui::Checkbox("grid", &g_gridView);
    if (g_gridView) { FlowNext(100 + CheckWidth("thumb")); ImGui::SetNextItemWidth(100); ImGui::SliderInt("thumb", &g_cfg.thumbSize, 48, 256); }

    char key[96];
    snprintf(key, sizeof(key), "%s|%d%d%d|%d", g_filter, g_onlyBound, g_onlyNamed, g_onlyReplaced, g_sortMode);
    // Filtering and sorting a few thousand records every frame would show up in the frame time, so
    // the view is only rebuilt when the snapshot or one of its inputs changed.
    if (g_snapDirty || strcmp(key, g_viewKey) != 0) {
        strcpy(g_viewKey, key); g_snapDirty = false;
        g_view.clear(); g_view.reserve(g_snap.size());
        for (const TexRecord& r : g_snap) if (PassesFilter(r, frame)) g_view.push_back(&r);
        SortView(g_view);
    }
    const std::vector<const TexRecord*>& view = g_view;

    float total_w = ImGui::GetContentRegionAvail().x;
    float detailW = total_w > 720 ? 360 : total_w * 0.45f;
    ImGui::BeginChild("list", ImVec2(total_w - detailW - 8, 0), ImGuiChildFlags_Borders);
    ImGui::TextDisabled("%d shown, %d marked", static_cast<int>(view.size()), static_cast<int>(g_marked.size()));
    FlowNext(ButtonWidth("mark shown"));
    if (ImGui::SmallButton("mark shown")) for (const TexRecord* r : view) g_marked.insert(r->id);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Marks every texture in the list as filtered right now.\nCtrl+click a row or a grid cell to mark one by hand.");
    FlowNext(ButtonWidth("unmark all"));
    if (ImGui::SmallButton("unmark all")) g_marked.clear();
    char expLabel[48]; snprintf(expLabel, sizeof(expLabel), "export marked (%d)", static_cast<int>(g_marked.size()));
    FlowNext(ButtonWidth(expLabel));
    if (ImGui::SmallButton(expLabel) && !g_marked.empty()) ExportMarked();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes every marked texture as <folder>\\<name>.dds - the same files the single \"Export to folder\" makes.");
    if (g_gridView) DrawGridView(view); else DrawListView(view, frame);
    ImGui::EndChild();
    TexturesSetHover(g_cfg.hoverHighlight ? g_hoverNow : 0);   // 0 when the mouse is on nothing: the checkerboard goes away
    ImGui::SameLine();
    ImGui::BeginChild("detail", ImVec2(0, 0), ImGuiChildFlags_Borders);
    DrawDetail();
    ImGui::EndChild();
    ImGui::End();
}

} // namespace
