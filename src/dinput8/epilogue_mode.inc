// Epilogue mode: the base game stays vanilla until the Epilogue is entered.
//
// InstallPatches wraps every patch in a group (BP / BGB). The exe image is diffed against a rolling snapshot around
// each group, so the exact bytes it changed are known whatever the patch is (jmp, vtable slot, import, flag).
// Groups not in kAlways are written back after installation (OFF) and re-applied when a transition to DLCWorld
// starts (ON); OFF again once the base world is current.
//
// kAlways = what the menus and world switches need to reach the Epilogue (menu entry, alert, load list, class
// registration, archive lookup) plus base-game features (Reset Camera, shader alias). Gameplay, duel/clash/FX/clip
// guards, probes, DLC load hooks, tutorial text and credits are Epilogue only.
//
// DLC_LEGACY_ALWAYS_ON in dlc_dll.cfg keeps every patch live in every world.
#include <vector>

static bool g_epilogueOn = true;               // are the Epilogue-only groups currently written into the exe?

namespace epm {
struct Entry { uintptr_t addr; std::vector<uint8_t> orig, patched; };
struct Group { const char* name; bool always; std::vector<Entry> entries; };
static std::vector<Group> g_groups;
static uint8_t* g_snap = nullptr;               // rolling copy of the image sections
struct Sec { uintptr_t base; size_t size; size_t off; bool stable; };   // stable = not writable at run time (.text, .rdata)
static std::vector<Sec> g_secs;
static bool g_enabled = false;                  // journal active (a snapshot exists)
static bool g_open = false;

static const char* const kAlways[] = {
    "PatchWorldRegistry", "PatchResetCamera", "PatchArchiveLookup", "PatchCallSite", "PatchKind1Fallback",
    "PatchSubAE8C30", "PatchStreamedMount", "PatchNewGamePrep", "PatchBonusContentMenu", "PatchMainMenuBuilder",
    "PatchMenuStateProbe", "PatchLoadGameProbe", "PatchLeaveSessionProbe", "PatchLoadSaveFinishGuard",
    "PatchAlertConsoleInputs", "PatchLoadGate", "PatchWorldSetDirectMenuPass", "PatchPauseListProbe",
    "PatchSetRootMission", "PatchPeekMessageCallSite", "PatchWindowTitle","PatchContentPackageCtor", "PatchMenuInputProbe", "PatchAddItemProbe",
    "PatchPageActivateProbe", "PatchMenuCloseProbe", "PatchPageShowProbe", "PatchTransitionProbe",
    "PatchMenuEventProbe", "PatchPageShowGate", "PatchLoadExitGlobalEntities", "PatchGraphTreeBuild",
    "InstallShaderKeyProbe", "PatchShaderMissProbe", "PatchBootWorld", "PatchBankOpenProbe",
};

static bool IsAlways(const char* stmt) {
    for (const char* a : kAlways) {
        const size_t n = strlen(a);
        if (strncmp(stmt, a, n) == 0 && (stmt[n] == '(' || stmt[n] == 0)) return true;
    }
    return false;
}

static void SnapCopy(uint8_t* dst, const void* src, size_t n) {
    __try { memcpy(dst, src, n); } __except (EXCEPTION_EXECUTE_HANDLER) { memset(dst, 0, n); }
}

static void Init() {
    if (CfgHas("DLC_LEGACY_ALWAYS_ON")) { Log("[epm] DLC_LEGACY_ALWAYS_ON set -- every patch stays live in every world"); return; }
    const uint8_t* b = reinterpret_cast<const uint8_t*>(0x00400000);
    const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(b);
    const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(b + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sh = IMAGE_FIRST_SECTION(nt);
    size_t total = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        const size_t sz = sh[i].Misc.VirtualSize;
        if (!sz) continue;
        g_secs.push_back({ 0x00400000u + sh[i].VirtualAddress, sz, total, (sh[i].Characteristics & IMAGE_SCN_MEM_WRITE) == 0 });
        total += (sz + 15) & ~size_t(15);
    }
    g_snap = static_cast<uint8_t*>(VirtualAlloc(nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!g_snap) { Log("[epm] no memory for the snapshot -- every patch stays live"); return; }
    for (const Sec& s : g_secs) SnapCopy(g_snap + s.off, reinterpret_cast<const void*>(s.base), s.size);
    g_enabled = true;
    Log("[epm] journal on: %zu image section(s), %zu KB snapshot", g_secs.size(), total / 1024);
}

static void Begin(const char* stmt) {
    if (!g_enabled) return;
    g_groups.push_back({ stmt, IsAlways(stmt), {} });
    g_open = true;
}

// plain data only: __try cannot live in a function with C++ objects
static int RawDiff(const Sec& s, size_t* starts, size_t* ends, int cap) {
    const uint8_t* live = reinterpret_cast<const uint8_t*>(s.base);
    const uint8_t* snap = g_snap + s.off;
    int n = 0;
    __try {
        size_t i = 0;
        while (i < s.size && n < cap) {
            if (i + 64 <= s.size && memcmp(live + i, snap + i, 64) == 0) { i += 64; continue; }
            if (live[i] == snap[i]) { ++i; continue; }
            size_t end = i + 1, gap = 0;
            for (size_t j = i + 1; j < s.size && gap < 8; ++j) {            // one run: tolerate short equal gaps
                if (live[j] != snap[j]) { end = j + 1; gap = 0; } else ++gap;
            }
            starts[n] = i; ends[n] = end; ++n;
            i = end;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}

// saveload.dll / dlcworldcomponent.dll hooks can land inside a Helper group's window; they must stay on in every world.
static bool PointsIntoAlwaysHelper(const Entry& e) {
    static const char* const kMods[] = { "saveload.dll", "dlcworldcomponent.dll" };
    for (const char* m : kMods) {
        HMODULE h = GetModuleHandleA(m);
        if (!h) continue;
        const uintptr_t lo = reinterpret_cast<uintptr_t>(h);
        const IMAGE_NT_HEADERS* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(lo + reinterpret_cast<const IMAGE_DOS_HEADER*>(lo)->e_lfanew);
        const uintptr_t hi = lo + nt->OptionalHeader.SizeOfImage;
        const std::vector<uint8_t>& b = e.patched;
        for (size_t i = 0; i + 4 <= b.size(); ++i) {
            uint32_t v; memcpy(&v, &b[i], 4);
            const uintptr_t rel = e.addr + i + 4 + static_cast<int32_t>(v);
            if ((v >= lo && v < hi) || (rel >= lo && rel < hi)) return true;
        }
    }
    return false;
}

static void End(bool stableOnly = false) {   // stableOnly: groups made after start-up must not record the game's own data writes
    if (!g_enabled || !g_open) return;
    g_open = false;
    Group& g = g_groups.back();
    static size_t starts[4096], ends[4096];
    for (const Sec& s : g_secs) {
        if (stableOnly && !s.stable) continue;
        const uint8_t* live = reinterpret_cast<const uint8_t*>(s.base);
        uint8_t* snap = g_snap + s.off;
        const int n = RawDiff(s, starts, ends, 4096);
        for (int k = 0; k < n; ++k) {
            Entry e;
            e.addr = s.base + starts[k];
            e.orig.assign(snap + starts[k], snap + ends[k]);
            e.patched.assign(live + starts[k], live + ends[k]);
            memcpy(snap + starts[k], live + starts[k], ends[k] - starts[k]);
            if (stableOnly && PointsIntoAlwaysHelper(e)) continue;     // snapshot follows; the hook stays on
            g.entries.push_back(std::move(e));
        }
    }
    size_t bytes = 0; for (const Entry& e : g.entries) bytes += e.patched.size();
    char addrs[200] = ""; size_t len = 0;
    for (size_t k = 0; k < g.entries.size() && len < 170; ++k)
        len += _snprintf_s(addrs + len, sizeof addrs - len, _TRUNCATE, " %06x+%zu", static_cast<unsigned>(g.entries[k].addr), g.entries[k].patched.size());
    Log("[epm] %-34s %s %zu range(s), %zu byte(s):%s", g.name, g.always ? "always" : "epilogue-only", g.entries.size(), bytes, addrs);
}

// Writes `want` byte by byte, only where the live byte still holds `expect`: another module may have hooked the same
// function after us, and its bytes are not ours to restore.
static int Write(const Entry& e, const std::vector<uint8_t>& expect, const std::vector<uint8_t>& want) {
    DWORD old = 0;
    uint8_t* p = reinterpret_cast<uint8_t*>(e.addr);
    if (!VirtualProtect(p, want.size(), PAGE_EXECUTE_READWRITE, &old)) return 0;
    int skipped = 0;
    for (size_t i = 0; i < want.size(); ++i) {
        if (p[i] == expect[i]) p[i] = want[i];
        else if (p[i] != want[i]) ++skipped;      // someone else's byte: left alone
    }
    VirtualProtect(p, want.size(), old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, want.size());
    for (const Sec& s : g_secs)                                   // the snapshot follows the live bytes
        if (e.addr >= s.base && e.addr + want.size() <= s.base + s.size) { memcpy(g_snap + s.off + (e.addr - s.base), p, want.size()); break; }
    return skipped;
}

static int Set(bool on) {
    int n = 0;
    int skipped = 0;
    if (on) { for (Group& g : g_groups) if (!g.always) { for (const Entry& e : g.entries) skipped += Write(e, e.orig, e.patched); ++n; } }
    else    { for (size_t k = g_groups.size(); k-- > 0;) { Group& g = g_groups[k]; if (g.always) continue;
                  for (size_t i = g.entries.size(); i-- > 0;) skipped += Write(g.entries[i], g.entries[i].patched, g.entries[i].orig); ++n; } }
    if (skipped) Log("[epm] %d byte(s) were changed by another module since -- left as they are", skipped);
    return n;
}
}  // namespace epm

// a patch group: the diff around it is what it changed
#define BP(stmt) do { epm::Begin(#stmt); stmt; epm::End(); } while (0)
static bool BGB(const char* name, bool (*fn)()) { epm::Begin(name); const bool r = fn(); epm::End(); return r; }

// Epilogue-only groups on / off. Called on the game thread between frames (transition code).
static void EpilogueHooks(bool on, const char* why) {
    if (!epm::g_enabled || on == g_epilogueOn) return;
    const int n = epm::Set(on);
    g_epilogueOn = on;
    Log("[epm] Epilogue hooks %s (%d group(s)) -- %s", on ? "ON" : "OFF", n, why);
}

// end of InstallPatches: the base game starts vanilla
static void EpilogueModeFinalize() {
    if (!epm::g_enabled) return;
    if (CfgHas("DLC_BOOT_WORLD")) { Log("[epm] DLC_BOOT_WORLD set -- the Epilogue is the boot world, every group stays on"); return; }
    size_t always = 0, only = 0;
    for (const auto& g : epm::g_groups) (g.always ? always : only)++;
    Log("[epm] %zu patch group(s): %zu always on, %zu Epilogue-only", epm::g_groups.size(), always, only);
    g_epilogueOn = true;
    EpilogueHooks(false, "installation finished -- the base game starts vanilla");
}
