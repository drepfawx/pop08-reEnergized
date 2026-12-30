static void LodDlcQueueTick() {
    if (g_pendingLodN == 0) return;
    // Copy and clear first: ForceLodDlcRequest calls into the engine, which may call back into us.
    uint32_t take[16]; int n = g_pendingLodN;
    for (int i = 0; i < n; ++i) take[i] = g_pendingLod[i];
    g_pendingLodN = 0;
    for (int i = 0; i < n; ++i) ForceLodDlcRequest(take[i]);
}

// sub_87E920 target guard (the shapeshifter-fight crash).
//
// sub_885D10 calls sub_87E920(element) for each entry of its list at manager+24. One entry turned
// out to be float data (0.2f), not an object; its "vtable" slot 21 happened to reach sub_8B4D50,
// which then walked garbage and faulted at 0x8B4CAA. An entry whose first dword isn't a vtable
// for a large-enough class is skipped. sub_87E920 is __thiscall with no stack arguments, so the
// bail is xor eax,eax; ret.
//
// Prologue (7 bytes, no relative operands): 51 56 8B F1 8A 46 51.
static const uintptr_t ADDR_BHV_TICK = EXE(0x0087E920);
static uintptr_t g_resumeBhvTick = ADDR_BHV_TICK + 7;
static uint8_t   g_bhvTargetOk = 1;

// Check the object's class size, not just its vtable: the known offenders have real vtables
// but are 36-byte objects, while sub_87E920 reads up to +112. Slot 5 returns the class
// descriptor; size is at +0x2C, name at +0x20.
typedef uint32_t (__thiscall* GetDescFn5)(uint32_t self);

extern "C" void __cdecl CheckBhvTarget(uint32_t self) {
    static int n = 0;
    g_bhvTargetOk = 1;
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 4)) {
        g_bhvTargetOk = 0;
        if (n++ < 16) Log("[bhv] sub_87E920 target %08x is unreadable -- skipped", self);
        return;
    }
    uint32_t vt = *reinterpret_cast<uint32_t*>(self);
    if (vt < 0x00C00000u || vt > 0x00F50000u || IsBadReadPtr(reinterpret_cast<void*>(vt + 84), 4)) {
        g_bhvTargetOk = 0;
        if (n++ < 16)
            Log("[bhv] sub_87E920 target %08x: first dword %08x is not a vtable -- skipped",
                self, vt);
        return;
    }
    uint32_t desc = 0, size = 0;
    const char* nm = "?";
    __try {
        uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);          // slot 5
        if (fn >= 0x00401000u && fn < 0x00D25000u)
            desc = reinterpret_cast<GetDescFn5>(fn)(self);
    } __except (EXCEPTION_EXECUTE_HANDLER) { desc = 0; }
    if (desc && !IsBadReadPtr(reinterpret_cast<void*>(desc + 0x30), 4)) {
        size = *reinterpret_cast<uint32_t*>(desc + 0x2C);
        const char* c = *reinterpret_cast<const char**>(desc + 0x20);
        if (c && !IsBadStringPtrA(c, 64)) nm = c;
    }
    if (size && size < 116) {
        g_bhvTargetOk = 0;
        if (n++ < 16)
            Log("[bhv] sub_87E920 target %08x vt=%08x class=\"%s\" size=%u -- TOO SMALL "
                "(needs >=116; it reads +80/+88/+108/+112 and calls vtable slot 21). Skipped: this "
                "is the shapeshifter-fight crash, a wrong-class object in the list at manager+24.",
                self, vt, nm, size);
    } else if (!desc) {
        // No descriptor: reject the two vtables known to be the 36-byte list nodes.
        if (vt == EXE(0x00D767BC) || vt == EXE(0x00D80808)) {
            g_bhvTargetOk = 0;
            if (n++ < 16)
                Log("[bhv] sub_87E920 target %08x vt=%08x is a known 36-byte non-clip -- skipped",
                    self, vt);
        }
    }
}

__declspec(naked) void BhvTickGuard() {
    __asm {
        pushad
        pushfd
        push ecx
        call CheckBhvTarget
        add  esp, 4
        popfd
        popad
        cmp  byte ptr [g_bhvTargetOk], 0
        je   bail
        push ecx                    // displaced
        push esi                    // displaced
        mov  esi, ecx               // displaced
        mov  al, byte ptr [esi+0x51]// displaced
        jmp  [g_resumeBhvTick]
bail:
        xor  eax, eax
        ret
    }
}

static void PatchBhvTickGuard() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_BHV_TICK);
    static const uint8_t want[7] = { 0x51, 0x56, 0x8B,0xF1, 0x8A,0x46,0x51 };
    if (memcmp(p, want, 7) != 0) {
        Log("[bhv] guard: unexpected bytes at %08x -- not patching", ADDR_BHV_TICK);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[bhv] guard: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&BhvTickGuard)
                                       - (ADDR_BHV_TICK + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    p[5] = 0x90; p[6] = 0x90;
    VirtualProtect(p, 7, old, &old);
    Log("[bhv] guard: sub_87E920 target guard installed at %08x", ADDR_BHV_TICK);
}

// Diagnostic: the World's runtime FX manager. Character and duel FX are created through
// *(*(entity+116)+48), a runtime (not serialized) FXManager reference on the World; +52 and +56
// are the next two runtime refs. g_worldThis is captured by the World::Deserialize probe.
void* g_worldThis = nullptr;
static void WorldFxReport() {
    static uint64_t last = 0;
    if (GetTickCount64() - last < 5000) return;
    last = GetTickCount64();
    const uint32_t w = reinterpret_cast<uint32_t>(g_worldThis);
    if (!w || IsBadReadPtr(g_worldThis, 64)) return;
    char buf[640];
    int len = _snprintf_s(buf, sizeof(buf), _TRUNCATE, "[worldfx] World %08x (%s):", w, RtClassName(w));
    for (uint32_t off = 48; off <= 56; off += 4) {
        uint32_t h = 0, obj = 0, fl = 0, uid = 0;
        ChargeReadU32(w + off, &h);
        if (h && !IsBadReadPtr(reinterpret_cast<void*>(h), 16)) {
            ChargeReadU32(h, &obj); ChargeReadU32(h + 8, &fl); ChargeReadU32(h + 12, &uid);
        }
        int wr = _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE,
                             " +%u handle=%08x obj=%08x flags=%08x uid=%08x %s%s;", off, h, obj, fl, uid,
                             obj ? RtClassName(obj) : "", (fl & 0x10000000) ? "" : " [UNRESOLVED]");
        if (wr > 0) len += wr;
    }
    static char lastBuf[640] = { 0 };
    if (strcmp(buf, lastBuf) != 0) { Log("%s", buf); strcpy_s(lastBuf, sizeof(lastBuf), buf); }
}

// World epoch: re-arm everything applied once per world.
//
// Loading a save rebuilds the world even when it is already current: DLCWorldComponent unapplies
// and reapplies, the world object changes and actors respawn with their retail DuelPack. Anything
// keyed on "already did this" must be reset in ResetPerWorldState(), or it silently stops
// working after the first save load.
static void* g_epochWorld = nullptr;
static uint32_t g_worldEpoch = 0;

static void ResetPerWorldState(const char* why) {
    ++g_worldEpoch;
    g_duelDoneN  = 0;                 // permanent per-uid refusals: a new world deserves a new try
    g_duelApplyN = 0;                 // and a fresh re-apply budget
    for (int i = 0; i < 16; ++i) g_duelMiss[i] = 0;
    g_duelGripeReset = true;          // re-arm DuelApplyTick's own throttle (see below)
    g_wsAppliedN = 0; // weak-state addon tables
    g_animMergedN = 0;                // AnimTable merge markers
    EnergizeHostWorldReset();         // energize cycles refer to entities the rebuild destroyed
    // Not reset: the localization and ExtraOasisInfo merge markers. The live LocalizationPackage
    // belongs to the game and survives a world rebuild with our strings still in it; resetting the
    // marker merged them again on every load. Those ticks re-merge on their own when the package
    // object or its count changes.
    Log("[world] epoch %u (%s): re-armed duel apply, weak-state tables and anim merges",
        g_worldEpoch, why);
}

static void WorldEpochTick() {
    void* w = g_worldThis;
    if (!w || IsBadReadPtr(w, 64)) return;
    if (w == g_epochWorld) return;
    void* prev = g_epochWorld;
    g_epochWorld = w;
    if (!prev) { Log("[world] epoch: first world %p", w); return; }
    Log("[world] world object changed %p -> %p -- rebuilding per-world state", prev, w);
    ResetPerWorldState("world rebuilt");
}

// DLC subtitles: port of DLCLocalizationAddon slot 12 (X360 sub_821BF7C0).
//
// The nine LocalizationPackage_* bundles ship in DataPC_lod_dlc.forge (English: uid 187ac005,
// language 1, 871 strings). Console, per addon handle whose language matches: hold the package,
// request its bundle, and on completion append its LocalizedStrings to the game's live package
// (only if the languages match). Here the request is polled instead of called back, and the
// strings are appended in one bulk merge. The strings stay owned by the DLC package, so its handle
// is held while the merge stands.
//
// Layouts (from the PC descriptors):
//   LocalizationManager  0x4A70DE43, 20 B: +0 Language, +8 SuppPackagesHandle[], +16 Package
//   LocalizationPackage  0x6E3C9C6F, 20 B: +8 Language, +12 LocalizedString[]
//   LocalizedString      0x5FC9CE4D,  8 B: +0 id, +4 text
//   DLCLocalizationAddon 0x4CF9455E, 20 B: +8 SuppPackagesHandle[], +16 held package
// Array count is `packed & 0x3FFF` (as PC sub_991520 reads it).
enum : uint32_t {
    LOC_ADDON_HANDLES = 8,    // SuppPackagesHandle[] -- data, packed at +12
    LOC_ADDON_HELD    = 16,   // where console parks the package it holds
    LOC_MGR_LANGUAGE  = 0,
    LOC_MGR_PACKAGE   = 16,   // ref slot -> the live LocalizationPackage
    LOC_PKG_LANGUAGE  = 8,
    LOC_PKG_STRINGS   = 12,   // data, packed at +16
    LOC_STR_TEXT      = 4,    // LocalizedString: +0 TextID, +4 Text (wchar_t*)
};
// Manager holder allocated by sub_892F00; sub_8699D0 puts the LocalizationManager ref slot at +0x3C.
static const uintptr_t ADDR_MGR_HOLDER  = EXE(0x00F38498);
static const uint32_t  LOC_HOLDER_SLOT  = 0x3C;

static uint8_t* g_locAddons[4] = {0};
static int      g_locAddonN    = 0;
static uint32_t g_locHeld[4]   = {0};   // handles we hold (never released while merged)
static DWORD    g_locNextTry   = 0;

// ---- DLC credits ----------------------------------------------------------------------------------
// X360 credits menu: activate (sub_82681020) sets a flag when the current world's DLCWorldComponent
// has a DLCCreditsAddon, and the line feeder (sub_82671728) then reads the addon's credit list
// (addon+8) instead of CreditManager's (dword_82E08AD8+8). PC's feeder sub_6E6630 only knows
// CreditManager (dword_F381E4, list at +8: DArray of Credit references, count & 0x3FFF at +12), so
// the DLC credits never showed. The addon's list has the same layout at the same offset, so the
// load at 0x6E6657 (`mov ebp, [F381E4]`) is redirected to return the addon while the DLC world is
// current, with every entry resolved (the feeder dereferences each Credit without checks).
static const uintptr_t ADDR_CREDITS_LIST_LOAD = EXE(0x006E6657);
static const uintptr_t ADDR_CREDIT_MANAGER    = EXE(0x00F381E4);
static uint8_t* g_creditsAddon   = nullptr;
static void*    g_creditsAddonVt = nullptr;

void CreditsNoteAddon(void* obj) {
    g_creditsAddon   = reinterpret_cast<uint8_t*>(obj);
    g_creditsAddonVt = obj ? *reinterpret_cast<void**>(obj) : nullptr;
    Log("[credits] captured DLCCreditsAddon obj=%p", obj);
}

static bool CreditsAddonUsable() {
    uint8_t* o = g_creditsAddon;
    if (!o || IsBadReadPtr(o, 16) || *reinterpret_cast<void**>(o) != g_creditsAddonVt) return false;
    uint32_t** arr = *reinterpret_cast<uint32_t***>(o + 8);
    uint32_t n = *reinterpret_cast<uint32_t*>(o + 12) & 0x3FFF;
    if (!arr || !n || IsBadReadPtr(arr, n * 4)) return false;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t* ref = arr[i];
        if (!ref || IsBadReadPtr(ref, 12) || !(ref[2] & 0x10000000) || !ref[0]) return false;
    }
    return true;
}

extern "C" uint32_t __cdecl ChooseCreditsList() {
    uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_CREDIT_MANAGER);
    bool dlc = false;
    __try {
        dlc = CurrentWorldUid() == WORLD_UID_DLC && CreditsAddonUsable();
    } __except (EXCEPTION_EXECUTE_HANDLER) { dlc = false; }
    static int s_last = -1;
    if (s_last != (dlc ? 1 : 0)) {
        s_last = dlc ? 1 : 0;
        Log("[credits] showing %s credits", dlc ? "DLC (DLCCreditsAddon)" : "base game");
    }
    return dlc ? reinterpret_cast<uint32_t>(g_creditsAddon) : mgr;
}

// replaces `mov ebp, dword_F381E4` (6 bytes); only ebp changes, the next instruction sets no flags
// that the original relied on
__declspec(naked) static void CreditsListLoadHook() {
    __asm {
        pushad
        call ChooseCreditsList
        mov  [esp + 8], eax         // pushad slot of ebp
        popad
        ret
    }
}

static void PatchDlcCredits() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CREDITS_LIST_LOAD);
    static const uint8_t expect[6] = { 0x8B, 0x2D, 0xE4, 0x81, 0xF3, 0x00 };
    if (memcmp(p, expect, 6) != 0) {
        Log("[credits] unexpected code at %#x, DLC credits not installed", ADDR_CREDITS_LIST_LOAD);
        return;
    }
    DWORD oldProtect;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &oldProtect)) return;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CreditsListLoadHook) - (ADDR_CREDITS_LIST_LOAD + 5));
    p[0] = 0xE8;
    memcpy(p + 1, &rel, 4);
    p[5] = 0x90;
    VirtualProtect(p, 6, oldProtect, &oldProtect);
    Log("[credits] DLC credits list hook installed at %#x", ADDR_CREDITS_LIST_LOAD);
}

void LocNoteAddon(void* obj) {
    if (!obj || g_locAddonN >= 4) return;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    for (int i = 0; i < g_locAddonN; ++i) if (g_locAddons[i] == o) return;
    g_locAddons[g_locAddonN++] = o;
    Log("[subs] captured DLCLocalizationAddon #%d obj=%p", g_locAddonN - 1, o);
}
