#include "gui/app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <windows.h>

#include "tools/install.hpp"

namespace fs = std::filesystem;

namespace gui {

static constexpr float kTooltipSize = 26.0f;
static constexpr float kTooltipWidth = 540.0f;
static constexpr float kPageScale = 1080.0f / 720.0f;
static constexpr float kMenuY = 505.0f;
static constexpr float kItemStep = 75.0f;
static constexpr float kCenterX = 960.0f;

static ImU32 rgba(float r, float g, float b, float a) { return ImGui::ColorConvertFloat4ToU32({r, g, b, a}); }

static const Look* g_look = nullptr;
static ImFont* sized(ImFont* f, float px) {
    if (!g_look) return f;
    const std::vector<ImFont*>* v = f == g_look->menu ? &g_look->menuSizes : nullptr;
    if (!v || v->empty()) return f;
    ImFont* best = nullptr;
    for (ImFont* c : *v)
        if (c->FontSize >= px * 0.98f && (!best || c->FontSize < best->FontSize)) best = c;
    return best ? best : v->back();
}

static constexpr float kCinzelBoost = 1.42f;
static constexpr float kNoteSmallCaps = 0.80f;
static constexpr float kNoteTrack = 0.06f;
static constexpr float kNoteLift = 0.14f;
static constexpr float kNoteWeight = 1.0f;
static constexpr float kNoteWeightAlpha = 0.45f;
static float menu_px(float px) { return px * kCinzelBoost; }

App::App(void* hwnd, const Look& look) : hwnd_(hwnd), look_(look), saved_(load_saved()) {
    g_look = &look_;
    if (saved_.game.empty()) saved_.game = find_steam_game();
}

App::~App() {
    if (job_.joinable()) job_.join();
    store_saved(saved_);
}

static const char* const kStageLabels[] = {"", "Reading the PC game", "Reading the Epilogue DLC", "Matching the audio",
                                           "Converting the audio", "Building the sound banks", "Writing the DLC files",
                                           "Building the shaders", "Installing"};

void App::preview_progress(int st) {
    std::lock_guard lock(logMutex_);
    state_ = st > stages() ? State::Done : State::Running;
    stage_ = std::clamp(st, 1, stages());
    stageLabel_ = dllsOnly_ ? kDllLabel : kStageLabels[stage_];
}

void App::add_line(std::string line) {
    int st = 0;
    if (line.size() > 4 && line[0] == '[' && line[2] == '/' && line[3] == '6' && line[4] == ']') st = line[1] - '0';
    else if (line.rfind("[+] shader bank", 0) == 0) st = 7;
    else if (line.rfind("installing into", 0) == 0) st = 8;
    // a quick update counts the DLLs: install_dlls prints each one as it goes in
    if (dllsOnly_) st = line.size() > 6 && line.rfind("  ", 0) == 0 && line.compare(line.size() - 4, 4, ".dll") == 0
                        ? std::min(stage_.load() + 1, stages()) : 0;
    std::lock_guard lock(logMutex_);
    if (st > 0) {
        stage_ = st;
        if (!dllsOnly_) stageLabel_ = kStageLabels[st];
    }
    log_.push_back(std::move(line));
}

void App::refresh_checks() {
    const std::string key = saved_.ps3_dlc + "|" + saved_.game;
    if (key == checkedKey_) return;
    checkedKey_ = key;
    pop::sb::Inputs in;
    in.ps3_dlc_dir = saved_.ps3_dlc;
    in.x360 = pop::sb::is_x360_dir(in.ps3_dlc_dir);   // Xbox 360 files are told apart from PS3 ones by name
    in.retail_dir = saved_.game;
    const bool picked = !saved_.ps3_dlc.empty() && !saved_.game.empty();
    // each folder reports only its own missing files
    missingEpilogue_.clear();
    missingGame_.clear();
    for (const std::string& m : pop::install::missing_inputs(in)) {
        const bool fromEpilogue = !saved_.ps3_dlc.empty() && fs::path(m).parent_path() == fs::path(saved_.ps3_dlc);
        if (fromEpilogue) missingEpilogue_.push_back(m);
        else if (!saved_.game.empty() && fs::path(m).parent_path() == fs::path(saved_.game)) missingGame_.push_back(m);
    }
    std::error_code ec;
    gameLooksRight_ = !saved_.game.empty() && fs::exists(fs::path(saved_.game) / "PrinceOfPersia_Launcher.exe", ec);
    ready_ = picked && gameLooksRight_ && missingEpilogue_.empty() && missingGame_.empty();
    dllsEmbedded_ = pop::install::dlls_embedded();
    dlcInstalled_ = gameLooksRight_ && pop::install::dlc_installed(saved_.game);
    dllsReady_ = dllsEmbedded_ && dlcInstalled_;
}

void App::start() {
    pop::sb::Inputs in;
    in.ps3_dlc_dir = saved_.ps3_dlc;
    in.x360 = pop::sb::is_x360_dir(in.ps3_dlc_dir);   // Xbox 360 files are told apart from PS3 ones by name
    in.retail_dir = saved_.game;
    in.out_dir = pop::install::staging_dir(in.retail_dir).string();
    store_saved(saved_);
    {
        std::lock_guard lock(logMutex_);
        log_.clear();
        stageLabel_ = "Starting";
    }
    dllsOnly_ = false;
    checkedKey_.clear();   // the game folder changes: check it again afterwards
    stage_ = 0;
    selected_ = 0;
    state_ = State::Running;
    if (job_.joinable()) job_.join();
    job_ = std::thread(&App::run_job, this, std::move(in));
}

void App::start_dlls() {
    store_saved(saved_);
    {
        std::lock_guard lock(logMutex_);
        log_.clear();
        stageLabel_ = kDllLabel;
    }
    dllsOnly_ = true;
    checkedKey_.clear();
    stage_ = 1;
    selected_ = 0;
    state_ = State::Running;
    if (job_.joinable()) job_.join();
    job_ = std::thread(&App::run_dlls_job, this, saved_.game);
}

void App::run_job(pop::sb::Inputs in) {
    const fs::path staging = in.out_dir;
    bool ok = false;
    try {
        std::error_code ec;
        fs::remove_all(staging, ec);
        ok = pop::sb::build_all(in) == 0 && pop::install::install(staging, in.retail_dir);
        if (ok) std::printf("\ndone -- the Epilogue DLC is installed\n");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
        std::fprintf(stderr, "nothing in the game folder was changed\n");
    }
    Sleep(200);
    state_ = ok ? State::Done : State::Failed;
}

void App::run_dlls_job(std::string game) {
    bool ok = false;
    try {
        ok = pop::install::install_dlls(game, [] { Sleep(150); });   // paced so each step shows on the ring
        if (ok) std::printf("\ndone -- reEnergized is updated\n");
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "error: %s\n", ex.what());
    }
    Sleep(600);   // let the ring fill before it reads Installed
    state_ = ok ? State::Done : State::Failed;
}

std::vector<App::Entry> App::entries() const {
    switch (state_.load()) {
    case State::Running: return {};
    case State::Done: return {{Item::Quit, "Quit"}};
    case State::Failed: return {{Item::CopyLog, "Copy Log"}, {Item::Back, "Back"}, {Item::Quit, "Quit"}};
    default: break;
    }
    return {
        {Item::Convert, "Convert & Install", ready_},
        {Item::InstallDlls, "Quick Update", dllsReady_},
        {Item::EpilogueFolder, "Console Epilogue Folder"},
        {Item::GameFolder, "PC Game Folder"},
        {Item::Quit, "Quit"}
    };
}

void App::activate(Item item) {
    switch (item) {
    case Item::Convert: if (ready_) start(); break;
    case Item::InstallDlls: if (dllsReady_) start_dlls(); break;
    case Item::EpilogueFolder: {
        const std::string p = pick_folder(hwnd_, L"Select the folder with the PS3 or Xbox 360 Epilogue files", saved_.ps3_dlc);
        if (!p.empty()) saved_.ps3_dlc = p;
        break;
    }
    case Item::GameFolder: {
        const std::string p = pick_folder(hwnd_, L"Select the Prince of Persia game folder",
                                          saved_.game.empty() ? find_steam_game() : saved_.game);
        if (!p.empty()) saved_.game = p;
        break;
    }
    case Item::CopyLog: {
        std::lock_guard lock(logMutex_);
        std::string all;
        for (const std::string& l : log_) { all += l; all += '\n'; }
        ImGui::SetClipboardText(all.c_str());
        break;
    }
    case Item::Back:
        state_ = State::Idle;
        selected_ = 0;
        break;
    case Item::Quit: quit_ = true; break;
    }
    store_saved(saved_);
}

void App::draw_backdrop(ImDrawList* dl) {
    const ImVec2 win = ImGui::GetIO().DisplaySize;
    scale_ = std::max(win.x / 1920.0f, win.y / 1080.0f);
    origin_ = {(win.x - 1920.0f * scale_) * 0.5f, (win.y - 1080.0f * scale_) * 0.5f};
    if (look_.background) dl->AddImage(look_.background, origin_, to_screen(1920, 1080));
}

static void draw_purple_highlight(ImDrawList* dl, float cx, float cy, float halfW, float halfH, float a, float s) {
    auto band = [&](float hw, float hh, ImVec4 c) {
        const ImU32 on = ImGui::ColorConvertFloat4ToU32(c), off = ImGui::ColorConvertFloat4ToU32({c.x, c.y, c.z, 0});
        dl->AddRectFilledMultiColor({cx - hw, cy - hh}, {cx, cy + hh}, off, on, on, off);
        dl->AddRectFilledMultiColor({cx, cy - hh}, {cx + hw, cy + hh}, on, off, off, on);
    };
    band(halfW * 1.10f, halfH * 1.00f, {0.55f, 0.25f, 0.80f, 0.10f * a});
    band(halfW * 0.95f, halfH * 0.72f, {0.62f, 0.30f, 0.88f, 0.14f * a});
    band(halfW * 0.75f, halfH * 0.45f, {0.75f, 0.42f, 0.95f, 0.16f * a});
    const float th = 0.7f * s;
    const ImU32 lineOn = rgba(0.78f, 0.36f, 0.92f, 0.85f * a), lineOff = rgba(0.78f, 0.36f, 0.92f, 0);
    for (float ly : {cy - halfH, cy + halfH}) {
        dl->AddRectFilledMultiColor({cx - halfW, ly - th}, {cx, ly + th}, lineOff, lineOn, lineOn, lineOff);
        dl->AddRectFilledMultiColor({cx, ly - th}, {cx + halfW, ly + th}, lineOn, lineOff, lineOff, lineOn);
    }
    const float d = 3.5f * s;
    for (float ly : {cy - halfH, cy + halfH})
        dl->AddQuadFilled({cx, ly - d}, {cx + d, ly}, {cx, ly + d}, {cx - d, ly}, rgba(0.86f, 0.55f, 1.0f, 0.95f * a));
}

static constexpr float kRowCap = 17.0f;
static constexpr float kCinzelCapRatio = 0.62f;
static constexpr float kCinzelSmallCaps = 0.89f;
static constexpr float kCinzelWeight = 0.9f;
static constexpr float kCinzelTrack = 5.0f;
static constexpr int kCinzelInk = 0;

static float row_cap(float sc) {
    return kRowCap * sc;
}

struct CinzelGlyph { char ch; float size; };

static CinzelGlyph cinzel_glyph(char c, float size) {
    if (c >= 'a' && c <= 'z') return {static_cast<char>(c - 'a' + 'A'), size * kCinzelSmallCaps};
    return {c, size};
}

static float row_width(const std::string& s, float sc, float track) {
    const float size = kRowCap / kCinzelCapRatio * sc;
    ImFont* f = sized(g_look->menu, size);
    float w = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const CinzelGlyph g = cinzel_glyph(s[i], size);
        w += f->CalcTextSizeA(g.size, FLT_MAX, 0, &g.ch, &g.ch + 1).x;
        if (i + 1 < s.size()) w += track + kCinzelTrack * sc;
    }
    return w;
}

static void row_draw(ImDrawList* dl, const std::string& s, float x, float baseline, float sc, ImU32 col, float track) {
    const float size = kRowCap / kCinzelCapRatio * sc;
    ImFont* f = sized(g_look->menu, size);
    const ImU32 ink = (col & IM_COL32_A_MASK) | IM_COL32(kCinzelInk, kCinzelInk, kCinzelInk, 0);
    for (size_t i = 0; i < s.size(); ++i) {
        const CinzelGlyph g = cinzel_glyph(s[i], size);
        const float y = baseline - f->Ascent * g.size / f->FontSize;
        dl->AddText(f, g.size, {x, y}, ink, &g.ch, &g.ch + 1);
        dl->AddText(f, g.size, {x + kCinzelWeight * sc, y}, ink, &g.ch, &g.ch + 1);
        x += f->CalcTextSizeA(g.size, FLT_MAX, 0, &g.ch, &g.ch + 1).x + track + kCinzelTrack * sc;
    }
}

static constexpr float kRowTightTrack = -2.0f;
static constexpr float kRowSettleOpen = 0.45f;
static constexpr float kRowBreathPeriod = 1.2f;

void App::draw_row_game(ImDrawList* dl, const Entry& e, bool sel, float tsel, float top) {
    const float page = kPageScale * scale_;
    const float sN = page;
    const float capN = row_cap(sN);
    const float baseline = top + capN;
    const float c0 = to_screen(kCenterX, 0).x;
    const float tight = kRowTightTrack * page;
    if (!sel) {
        const float w = row_width(e.label, sN, tight);
        row_draw(dl, e.label, c0 - w * 0.5f, baseline, sN,
                 e.enabled ? IM_COL32(0, 0, 0, 0xFF) : IM_COL32(0, 0, 0, 0x4D), tight);
        return;
    }
    const float cy = baseline - capN * 0.5f;
    const float u = std::min(tsel / 0.3f, 1.0f);
    const float ease = std::sqrt(std::max(0.0f, 1.0f - (u - 1.0f) * (u - 1.0f)));
    const float p = std::fmod(tsel + 0.5f, 1.0f);
    const float pulse = p < 0.5f ? 0.5f + 0.5f * std::sin(p / 0.5f * 1.5707963f)
                                 : 1.0f - 0.5f * std::sqrt((p - 0.5f) / 0.5f);
    float open = ease;
    if (tsel > 0.3f) {
        const float b = 0.5f + 0.5f * std::cos((tsel - 0.3f) / kRowBreathPeriod * 6.2831853f);
        open = kRowSettleOpen + (1.0f - kRowSettleOpen) * b;
    }
    const float track = tight * (1.0f - open);
    const float w = row_width(e.label, sN, track);

    draw_purple_highlight(dl, c0, cy, (w * 0.5f + 60.0f * scale_) * (0.85f + 0.15f * ease), 24.0f * scale_, ease, scale_);
    row_draw(dl, e.label, c0 - w * 0.5f, baseline, sN, IM_COL32(0, 0, 0, static_cast<int>(0xFF * pulse)), track);
}

void App::draw_menu(ImDrawList* dl, const std::vector<Entry>& list, float firstY) {
    ImGuiIO& io = ImGui::GetIO();
    if (glow_.size() != list.size()) glow_.assign(list.size(), -1.0f);
    selected_ = std::clamp(selected_, 0, static_cast<int>(list.size()) - 1);
    if (!forceSelect_) {
        for (size_t n = 0; n < list.size() && !list[selected_].enabled; ++n)
            selected_ = (selected_ + 1) % static_cast<int>(list.size());
    }

    auto step = [&](int dir) {
        for (size_t n = 0; n < list.size(); ++n) {
            selected_ = (selected_ + dir + static_cast<int>(list.size())) % static_cast<int>(list.size());
            if (list[selected_].enabled) break;
        }
    };
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) step(+1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) step(-1);
    bool activateSelected = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                            ImGui::IsKeyPressed(ImGuiKey_Space, false);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        for (size_t i = 0; i < list.size(); ++i)
            if (list[i].item == Item::Back) { selected_ = static_cast<int>(i); activateSelected = true; }
    }

    const bool mouseMoved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    for (size_t i = 0; i < list.size(); ++i) {
        const Entry& e = list[i];
        const float w = row_width(e.label, kPageScale * scale_, 0);
        const ImVec2 pos = {to_screen(kCenterX, 0).x - w * 0.5f, to_screen(0, firstY + kItemStep * i).y};
        const float rowMid = pos.y + row_cap(kPageScale * scale_) * 0.5f, half = kItemStep * scale_ * 0.5f;
        const ImVec2 hitMin = {pos.x - 40 * scale_, rowMid - half}, hitMax = {pos.x + w + 40 * scale_, rowMid + half};
        if (e.enabled && ImGui::IsMouseHoveringRect(hitMin, hitMax, false)) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (mouseMoved) selected_ = static_cast<int>(i);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) { selected_ = static_cast<int>(i); activateSelected = true; }
        }

        const bool sel = static_cast<int>(i) == selected_ && e.enabled;
        if (!sel) glow_[i] = -1.0f;
        else glow_[i] = glow_[i] < 0 ? 0.0f : glow_[i] + io.DeltaTime;

        draw_row_game(dl, e, sel, glow_[i], pos.y);
    }
    if (activateSelected && list[selected_].enabled) {
        activate(list[selected_].item);
        io.ClearEventsQueue();
        io.ClearInputKeys();
        io.ClearInputMouse();
    }
}

static float note_width(ImFont* f, float size, const std::string& s) {
    float w = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const bool lower = c >= 'a' && c <= 'z';
        const char ch = lower ? static_cast<char>(c - 'a' + 'A') : c;
        w += f->CalcTextSizeA(lower ? size * kNoteSmallCaps : size, FLT_MAX, 0, &ch, &ch + 1).x;
        if (i + 1 < s.size()) w += kNoteTrack * size;
    }
    return w;
}

static void note_draw(ImDrawList* dl, ImFont* f, float size, ImVec2 pos, ImU32 col, const std::string& s) {
    const float baseline = pos.y + f->Ascent * size / f->FontSize - kNoteLift * size;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const bool lower = c >= 'a' && c <= 'z';
        const char ch = lower ? static_cast<char>(c - 'a' + 'A') : c;
        const float gs = lower ? size * kNoteSmallCaps : size;
        const ImVec2 at{pos.x, baseline - f->Ascent * gs / f->FontSize};
        dl->AddText(f, gs, at, col, &ch, &ch + 1);
        const ImU32 half = (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(((col >> IM_COL32_A_SHIFT) & 0xFF) * kNoteWeightAlpha) << IM_COL32_A_SHIFT);
        dl->AddText(f, gs, {at.x + kNoteWeight, at.y}, half, &ch, &ch + 1);
        pos.x += f->CalcTextSizeA(gs, FLT_MAX, 0, &ch, &ch + 1).x + kNoteTrack * size;
    }
}

static std::vector<std::string> wrap_note(ImFont* f, float size, const std::string& text, float maxW, size_t maxLines) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= text.size() && lines.size() < maxLines) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        std::string row, word;
        auto flush = [&]() {
            if (word.empty()) return;
            const std::string cand = row.empty() ? word : row + " " + word;
            if (!row.empty() && note_width(f, size, cand) > maxW) { lines.push_back(row); row = word; }
            else row = cand;
            word.clear();
        };
        for (size_t i = start; i < nl; ++i) { if (text[i] == ' ') flush(); else word += text[i]; }
        flush();
        if (!row.empty()) lines.push_back(row);
        start = nl + 1;
    }
    if (lines.size() > maxLines) lines.resize(maxLines);
    return lines;
}

static std::string fit_path(ImFont* f, float size, const std::string& p, float maxW) {
    if (note_width(f, size, p) <= maxW) return p;
    std::vector<std::string> parts;
    size_t st = 0;
    for (size_t i = 0; i <= p.size(); ++i)
        if (i == p.size() || p[i] == '\\' || p[i] == '/') { parts.push_back(p.substr(st, i - st)); st = i + 1; }
    std::string best = "...\\" + parts.back();
    for (size_t keep = 1; keep < parts.size(); ++keep) {
        std::string tail;
        for (size_t k = parts.size() - keep; k < parts.size(); ++k) tail += "\\" + parts[k];
        const std::string cand = parts.front() + "\\..." + tail;
        if (note_width(f, size, cand) > maxW) break;
        best = cand;
    }
    return best;
}

void App::draw_footer(ImDrawList* dl, Item item, float y) {
    static int s_item = -1;
    static float s_fade = 0;
    if (static_cast<int>(item) != s_item) { s_item = static_cast<int>(item); s_fade = 0; }
    s_fade = std::min(1.0f, s_fade + ImGui::GetIO().DeltaTime / 0.18f);
    const float a = s_fade;

    std::string body;
    bool isError = false;
    switch (item) {
    case Item::Convert:
        if (ready_) {
            body = "Rebuild the Epilogue DLC for PC and install it into your game, along with the DLLs.";
        } else if (saved_.ps3_dlc.empty() || saved_.game.empty()) {
            body = "Choose your console Epilogue folder and PC game folder first.";
        } else if (!gameLooksRight_) {
            body = "Selected folder has no PrinceOfPersia_Launcher.exe.";
            isError = true;
        } else if (!missingEpilogue_.empty()) {
            body = std::to_string(missingEpilogue_.size()) + " required file(s) missing from the console Epilogue folder.";
            isError = true;
        } else {
            body = std::to_string(missingGame_.size()) + " required file(s) missing from the game folder.";
            isError = true;
        }
        break;
    case Item::InstallDlls:
        if (!dllsEmbedded_) {
            body = "This build has no DLLs packed into it.";
            isError = true;
        } else if (saved_.game.empty()) {
            body = "Choose your PC game folder first.";
        } else if (!gameLooksRight_) {
            body = "Selected folder has no PrinceOfPersia_Launcher.exe.";
            isError = true;
        } else if (!dlcInstalled_) {
            body = "The DLC isn't installed in that game folder yet. Use Convert & Install first.";
            isError = true;
        } else {
            body = "Update the DLLs without converting the .forge files again.";
        }
        break;
    case Item::EpilogueFolder:
        if (!saved_.ps3_dlc.empty()) {
            if (!missingEpilogue_.empty()) {
                body = std::to_string(missingEpilogue_.size()) + " file(s) missing (e.g. " +
                       fs::path(missingEpilogue_[0]).filename().string() + ")";
                isError = true;
            } else {
                body = saved_.ps3_dlc;
            }
        } else {
            body = "Folder with PS3 or Xbox 360 Epilogue files (dataps3_* or Data360_* forges).";
        }
        break;
    case Item::GameFolder:
        if (!saved_.game.empty()) {
            if (!gameLooksRight_) {
                body = "Selected folder has no PrinceOfPersia_Launcher.exe.";
                isError = true;
            } else {
                body = saved_.game;
            }
        } else {
            body = "Point to your Prince of Persia install (Steam is found automatically).";
        }
        break;
    case Item::CopyLog:
        body = "Copy the log to the clipboard, ready to paste into a bug report.";
        break;
    case Item::Back:
        body = "Go back to the main menu.";
        break;
    case Item::Quit:
        body = "Close the installer.";
        break;
    }

    const float bSize = menu_px(kTooltipSize * scale_);
    ImFont* font = sized(look_.menu, bSize);
    const float maxTextW = kTooltipWidth * scale_;
    std::vector<std::string> lines;
    if (!body.empty()) {
        const bool isPath = body == saved_.ps3_dlc || body == saved_.game;
        if (isPath) {
            lines.push_back(fit_path(font, bSize, body, maxTextW));
        } else {
            lines = wrap_note(font, bSize, body, maxTextW, 4);
        }
    }
    const ImU32 bodyCol = isError ? rgba(0.62f, 0.13f, 0.10f, 0.98f * a) : rgba(0.20f, 0.18f, 0.15f, 0.95f * a);
    draw_tooltip(dl, lines, y, bodyCol, a);
}

float App::draw_tooltip(ImDrawList* dl, const std::vector<std::string>& lines, float y, ImU32 col, float a) {
    if (lines.empty()) return y;
    const float cx = to_screen(kCenterX, 0).x, topY = to_screen(0, y).y;
    const float bSize = menu_px(kTooltipSize * scale_);
    ImFont* font = sized(look_.menu, bSize);
    float textW = 0;
    for (const std::string& line : lines) textW = std::max(textW, note_width(font, bSize, line));

    const float half = textW * 0.5f + 30.0f * scale_, d = 4.0f * scale_, gap = d * 2.5f, th = 0.6f * scale_;
    const ImU32 lineOn = rgba(0.42f, 0.38f, 0.30f, 0.6f * a), lineOff = rgba(0.42f, 0.38f, 0.30f, 0.0f);
    dl->AddRectFilledMultiColor({cx - half, topY - th}, {cx - gap, topY + th}, lineOff, lineOn, lineOn, lineOff);
    dl->AddRectFilledMultiColor({cx + gap, topY - th}, {cx + half, topY + th}, lineOn, lineOff, lineOff, lineOn);
    dl->AddQuadFilled({cx, topY - d}, {cx + d, topY}, {cx, topY + d}, {cx - d, topY}, rgba(0.42f, 0.38f, 0.30f, 0.8f * a));

    float ly = topY + 16.0f * scale_;
    for (const std::string& line : lines) {
        const float w = note_width(font, bSize, line);
        note_draw(dl, font, bSize, {cx - w * 0.5f, ly}, col, line);
        ly += kTooltipSize * scale_ * 1.25f;
    }
    return (ly - to_screen(0, 0).y) / scale_;
}

float App::draw_note(ImDrawList* dl, const std::string& text, float y, ImU32 col) {
    const float bSize = menu_px(kTooltipSize * scale_);
    ImFont* font = sized(look_.menu, bSize);
    const float maxTextW = kTooltipWidth * scale_;
    const std::vector<std::string> lines = wrap_note(font, bSize, text, maxTextW, 8);
    return draw_tooltip(dl, lines, y, col, 1.0f);
}

static constexpr float kRingFinishSeconds = 1.4f;
static constexpr float kRingSettleSeconds = 0.9f;
static constexpr float kRingHeadFadeSeconds = 0.8f;

float App::draw_progress(ImDrawList* dl) {
    const int st = stage_;
    const State state = state_;
    const float dt = ImGui::GetIO().DeltaTime;
    std::string label;
    {
        std::lock_guard lock(logMutex_);
        label = state == State::Running ? stageLabel_ : state == State::Done ? "Installed" : "Stopped";
    }

    static int s_stage = -1;
    static float s_inStage = 0, s_shown = 0, s_clock = 0;
    if (st != s_stage) { s_stage = st; s_inStage = 0; }
    s_inStage += dt;
    s_clock += dt;
    const int nStages = stages();
    const float done = static_cast<float>(st > 0 ? st - 1 : 0) / nStages;
    float target = state == State::Done ? 1.0f : done + (1.0f / nStages) * 0.9f * (1.0f - std::exp(-s_inStage / (dllsOnly_ ? 0.1f : 25.0f)));
    if (state == State::Failed) target = s_shown;
    static float s_doneFrom = -1, s_doneT = 0;
    if (state == State::Done) {
        if (s_doneFrom < 0) { s_doneFrom = s_shown; s_doneT = 0; }
        s_doneT = std::min(1.0f, s_doneT + dt / kRingFinishSeconds);
        const float e = 1.0f - (1.0f - s_doneT) * (1.0f - s_doneT) * (1.0f - s_doneT);
        s_shown = s_doneFrom + (1.0f - s_doneFrom) * e;
    } else {
        s_doneFrom = -1;
        s_shown += (target - s_shown) * std::min(1.0f, dt * 4.0f);
    }
    const float frac = std::clamp(s_shown, 0.0f, 1.0f);
    const float page = kPageScale * scale_;

    const ImVec2 c = to_screen(kCenterX, 615);
    const float R = 125.0f * scale_, thick = 11.0f * scale_;
    const float a0 = -1.5707963f;
    const float a1 = a0 + 6.2831853f * frac;
    const int segs = 96;

    dl->AddCircleFilled(c, R + thick, rgba(1.0f, 1.0f, 1.0f, 0.22f), segs);
    dl->AddCircle(c, R, rgba(0.30f, 0.22f, 0.38f, 0.18f), segs, thick);
    {
        const float ri = R - thick * 2.2f;
        const int dashes = 36;
        for (int i = 0; i < dashes; ++i) {
            const float t = s_clock * 0.25f + 6.2831853f * i / dashes;
            dl->PathArcTo(c, ri, t, t + 6.2831853f / dashes * 0.45f, 4);
            dl->PathStroke(rgba(0.45f, 0.25f, 0.62f, 0.35f), 0, 1.2f * scale_);
        }
    }
    // once the ring is full, fade the head out and let the glow breathe
    static float s_settle = 0;
    s_settle = frac > 0.999f ? std::min(1.0f, s_settle + dt / kRingSettleSeconds) : 0.0f;
    const float k = s_settle * s_settle * (3.0f - 2.0f * s_settle);
    if (frac > 0.002f) {
        const float breathe = 0.5f + 0.5f * std::sin(s_clock * 2.5f);
        for (int g = 3; g >= 1; --g) {
            dl->PathArcTo(c, R, a0, a1, segs);
            dl->PathStroke(rgba(0.75f, 0.45f, 1.0f, 0.07f + k * (0.04f * breathe - 0.01f)), 0, thick + g * 6.0f * scale_);
        }
        const ImVec4 dark{0.40f, 0.16f, 0.60f, 1}, light{0.86f, 0.62f, 1.0f, 1};
        const int n = std::max(2, static_cast<int>(segs * frac));
        for (int i = 0; i < n; ++i) {
            const float t0 = static_cast<float>(i) / n, t1 = static_cast<float>(i + 1) / n;
            const float aa = a0 + (a1 - a0) * t0, ab = a0 + (a1 - a0) * t1 + 0.01f;
            dl->PathArcTo(c, R, aa, ab, 3);
            // fixed around the ring: dark at the top (step 1), lightest at step 5, dark again at the end of step 8
            const float u = frac * (t0 + t1) * 0.5f;
            const float l = 0.5f - 0.5f * std::cos(u * 6.2831853f);
            const ImVec4 m{dark.x + (light.x - dark.x) * l, dark.y + (light.y - dark.y) * l, dark.z + (light.z - dark.z) * l, 1};
            dl->PathStroke(ImGui::ColorConvertFloat4ToU32(m), 0, thick);
        }
        // round the tail so the arc starts in a soft cap instead of a square cut against the track
        dl->AddCircleFilled({c.x + std::cos(a0) * R, c.y + std::sin(a0) * R}, thick * 0.5f,
                            ImGui::ColorConvertFloat4ToU32(dark), 24);
        // the head dims and shrinks while the ring closes and is gone before it is complete
        static float s_doneClock = 0;
        s_doneClock = state == State::Done ? s_doneClock + dt : 0.0f;
        const float hf = std::clamp(s_doneClock / kRingHeadFadeSeconds, 0.0f, 1.0f);
        const float headA = 1.0f - hf * hf * (3.0f - 2.0f * hf);
        const float headR = 0.55f + 0.45f * headA;
        if (headA > 0.01f) {
            const ImVec2 head{c.x + std::cos(a1) * R, c.y + std::sin(a1) * R};
            const float pulse = 0.5f + 0.5f * std::sin(s_clock * 4.0f);
            for (int g = 5; g >= 1; --g)
                dl->AddCircleFilled(head, thick * (0.6f + g * 0.45f) * headR, rgba(0.80f, 0.50f, 1.0f, (0.05f + 0.03f * pulse) * headA));
            dl->AddCircleFilled(head, thick * 0.55f * headR, rgba(0.98f, 0.92f, 1.0f, 0.95f * headA));
        }
    }

    for (int i = 0; i < nStages; ++i) {
        const float a = a0 + 6.2831853f * i / nStages;
        const ImVec2 p{c.x + std::cos(a) * (R + thick + 9.0f * scale_), c.y + std::sin(a) * (R + thick + 9.0f * scale_)};
        const float r = 4.0f * scale_;
        const bool reached = state == State::Done || i < std::max(st, 1);
        const ImVec2 q0{p.x, p.y - r}, q1{p.x + r, p.y}, q2{p.x, p.y + r}, q3{p.x - r, p.y};
        if (reached) dl->AddQuadFilled(q0, q1, q2, q3, rgba(0.50f, 0.26f, 0.70f, 0.95f));
        else dl->AddQuad(q0, q1, q2, q3, rgba(0.40f, 0.30f, 0.48f, 0.55f), 1.2f * scale_);
    }

    {
        const std::string num = std::to_string(state == State::Done ? nStages : std::max(st, 1));
        const float ns = menu_px(72.0f * scale_), os = menu_px(20.0f * scale_);
        ImFont* nf = sized(look_.menu, ns);
        ImFont* of = sized(look_.menu, os);
        const ImVec2 nw = nf->CalcTextSizeA(ns, FLT_MAX, 0, num.c_str());
        const std::string sub = "of " + std::to_string(nStages) + (dllsOnly_ ? " DLLs" : "");
        const ImVec2 ow = of->CalcTextSizeA(os, FLT_MAX, 0, sub.c_str());
        const float top = c.y - (nw.y + ow.y * 0.8f) * 0.5f;
        const ImVec2 np{std::round(c.x - nw.x * 0.5f), std::round(top)};
        dl->AddText(nf, ns, np, rgba(0.08f, 0.07f, 0.10f, 1), num.c_str());
        dl->AddText(nf, ns, {np.x + 1.0f, np.y}, rgba(0.08f, 0.07f, 0.10f, 1), num.c_str());
        dl->AddText(of, os, {std::round(c.x - ow.x * 0.5f), std::round(top + nw.y * 0.92f)}, rgba(0.45f, 0.24f, 0.62f, 1), sub.c_str());
    }

    const float sc = page;
    const float maxW = 640.0f * scale_;
    const ImU32 col = state == State::Failed ? IM_COL32(120, 26, 20, 255) : IM_COL32(0, 0, 0, 255);
    std::vector<std::string> rows;
    {
        std::string row, word;
        auto flush_word = [&]() {
            if (word.empty()) return;
            const std::string cand = row.empty() ? word : row + " " + word;
            if (!row.empty() && row_width(cand, sc, 0) > maxW) { rows.push_back(row); row = word; }
            else row = cand;
            word.clear();
        };
        for (char ch : label) { if (ch == ' ') flush_word(); else word += ch; }
        flush_word();
        if (!row.empty()) rows.push_back(row);
    }
    float y = c.y + R + thick + 45.0f * scale_;
    for (const std::string& r : rows) {
        const float w = row_width(r, sc, 0);
        row_draw(dl, r, c.x - w * 0.5f, y + row_cap(sc), sc, col, 0);
        y += row_cap(sc) * 1.7f;
    }
    return (y - to_screen(0, 0).y) / scale_;
}

void App::draw_logo(ImDrawList* dl) {
    if (!look_.logo) return;
    const float w = 550.0f * scale_, h = w * look_.logoSize.y / look_.logoSize.x;
    const ImVec2 c = to_screen(kCenterX, 305);
    const ImVec2 p0{c.x - w * 0.5f, c.y - h * 0.5f}, p1{c.x + w * 0.5f, c.y + h * 0.5f};

    for (int k = 6; k >= 1; --k) {
        const float f = k / 6.0f;
        dl->AddEllipseFilled(c, {w * 0.42f * f + 20.0f * scale_, h * 0.42f * f + 10.0f * scale_},
                             rgba(0.62f, 0.40f, 0.85f, 0.035f), 0.0f, 48);
    }
    const ImVec2 drop{2.0f * scale_, 5.0f * scale_};
    const float blur = 5.0f * scale_;
    for (int i = 0; i < 12; ++i) {
        const float a = 6.2831853f * i / 12;
        const ImVec2 o{drop.x + std::cos(a) * blur, drop.y + std::sin(a) * blur};
        dl->AddImage(look_.logo, {p0.x + o.x, p0.y + o.y}, {p1.x + o.x, p1.y + o.y}, {0, 0}, {1, 1}, IM_COL32(30, 20, 40, 14));
    }
    dl->AddImage(look_.logo, {p0.x + drop.x * 0.4f, p0.y + drop.y * 0.4f}, {p1.x + drop.x * 0.4f, p1.y + drop.y * 0.4f},
                 {0, 0}, {1, 1}, IM_COL32(30, 20, 40, 60));
    dl->AddImage(look_.logo, p0, p1);
}

void App::frame() {
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    draw_backdrop(dl);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("main", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    refresh_checks();
    const State state = state_;
    const std::vector<Entry> list = entries();

    if (state == State::Idle) {
        draw_logo(dl);
        draw_menu(dl, list, kMenuY);
        draw_footer(dl, list[std::clamp(selected_, 0, static_cast<int>(list.size()) - 1)].item,
                    kMenuY + kItemStep * list.size() + 25.0f);
    } else {
        draw_logo(dl);
        const float hintY = draw_progress(dl) + 14.0f;
        const ImU32 noteCol = rgba(0.20f, 0.18f, 0.15f, 0.95f);
        float after = hintY;
        if (state == State::Done)
            after = draw_note(dl, dllsOnly_ ? "The update is installed.\nStart the game as usual."
                                            : "Start the game and choose\nEpilogue in the main menu.", hintY, noteCol);
        else if (state == State::Failed)
            after = draw_note(dl, "Copy the log to see\nwhat went wrong.",
                              hintY, rgba(0.62f, 0.13f, 0.10f, 0.98f));
        else if (!dllsOnly_)
            after = draw_note(dl, "This takes a few minutes\nand a lot of memory.", hintY, noteCol);
        if (!list.empty()) draw_menu(dl, list, after + 30.0f);
    }
    ImGui::End();
}

}
