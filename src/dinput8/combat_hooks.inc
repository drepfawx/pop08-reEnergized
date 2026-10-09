__declspec(naked) void FmResetHook() {
    __asm {
        mov  dword ptr [g_fmDlcBytes], 0
        mov  dword ptr [g_fmDlcBytes + 4], 0
        push ebp
        mov  ebp, esp
        and  esp, 0FFFFFFF0h
        sub  esp, 14h
        jmp  [g_resumeFmReset]
    }
}

static void PatchFmResetHook() {
    uint8_t* p = reinterpret_cast<uint8_t*>(0x00816450);
    static const uint8_t want[9] = { 0x55, 0x8B,0xEC, 0x83,0xE4,0xF0, 0x83,0xEC,0x14 };
    if (memcmp(p, want, 9) != 0) {
        Log("[spawn] FM reset hook: unexpected bytes at 00816450 -- not patching");
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 9, PAGE_EXECUTE_READWRITE, &old)) return;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&FmResetHook) - (0x00816450 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    for (int i = 5; i < 9; ++i) p[i] = 0x90;
    VirtualProtect(p, 9, old, &old);
    Log("[spawn] FM reset hook installed at 00816450 (clears the DLC fight-manager bytes)");
}

// StruggleWithoutElika (X360 FM +2982): the Prince pushes the Mourning King off alone.
// Struggle validate X360 sub_825F91B8 <-> PC sub_6935C0, struggle enter X360 sub_826354B0 <-> PC
// sub_6BC200 (struggle vtable 0xD56D10; X360 0x82047EC0). The two PC functions are the X360 ones
// minus exactly these FM[2982] reads -- nothing else in either differs:
//
//   validate:  v24 = "the pack's struggle entry lists this enemy kind" (sub_826EBED0 <-> sub_7DF320)
//                if (v24 && !FM[2982]) { st+28 = Elika's record, dropped if not live/weak }
//                v38 = v24 && !st+28 && !FM[2982];     // no Elika -> st+92 -> pushed-back +44 actions
//              PC keeps v24 in bl and reads it only at 0x69377F and 0x693841 (those two tests), so
//              clearing bl when FM[2982] is set reproduces both X360 conditions exactly.
//   enter:     per side, before the pack's own action (defender st+16 first, then attacker st+12):
//                if (FM[2982] && !st+28 && rec+844
//                    && (e = find(addon StruggleDef@2760 / StruggleAtt@2740, *e+4 == st+112))
//                    && (act = DuelAction::Resolve(e+8, sub_826CE078(FM))))
//                    play act                           // instead of sub_825F9BB0's pick
//              X360 rec+844 (DuelPackAddon) is PC rec+0x248 (chargeclash/engine.h, measured);
//              sub_826EC360 = +2760, sub_826EC310 = +2740; sub_826E9F60 <-> sub_7DDDC0,
//              sub_826CE078 <-> sub_7CCEF0. PC DArray counts are packed & 0x3FFF.
static const uintptr_t ADDR_STRUGGLE_VALIDATE = 0x0069377B;   // mov bl,al / test bl,bl / jz 6937C6
static const uintptr_t ADDR_STRUGGLE_ENT_DEF  = 0x006BC266;   // cmp [esi+5Ch],0 / jz 6BC279
static const uintptr_t ADDR_STRUGGLE_ENT_ATT  = 0x006BC2BA;   // cmp [esi+5Ch],0 / jz 6BC2D1
static uintptr_t g_svElikaLookup = 0x00693781, g_svNoElika   = 0x006937C6;
static uintptr_t g_seDefPlay     = 0x006BC282, g_seDefAlt    = 0x006BC26C, g_seDefBase = 0x006BC279;
static uintptr_t g_seAttPlay     = 0x006BC2DE, g_seAttAlt    = 0x006BC2C0, g_seAttBase = 0x006BC2D1;

static bool StruggleIsAddonPack(uint32_t pack) {
    if (!pack || IsBadReadPtr(reinterpret_cast<void*>(pack), 2780)) return false;
    void* vp = *reinterpret_cast<void**>(pack);
    if (g_duelPackAddonVtable && vp == g_duelPackAddonVtable) return true;
    if (g_dpaVptr && vp == g_dpaVptr && vp != reinterpret_cast<void*>(0x00D6D204)) return true;
    for (int i = 0; i < g_duelPackN; ++i) if (g_duelPacks[i] == reinterpret_cast<void*>(pack)) return true;
    return false;
}

extern "C" void __cdecl StruggleValidateNote(uint32_t st) {
    static int n = 0;
    if (n++ < 40)
        Log("[struggle] StruggleWithoutElika: st=%08x type=%u -- Elika not requested, no pushed-back "
            "flag (X360 sub_825F91B8 FM[2982])", st,
            IsBadReadPtr(reinterpret_cast<void*>(st + 112), 4) ? 0u : *reinterpret_cast<uint32_t*>(st + 112));
}

extern "C" uint32_t __cdecl StruggleAddonAction(uint32_t st, uint32_t attacker) {
    if (!g_fmDlcBytes[4]) return 0;
    static int n = 0;
    const char* side = attacker ? "attacker" : "defender";
    uint32_t rec = 0, pack = 0, type = 0, elem = 0, cnt = 0, ent = 0, act = 0;
    __try {
        if (*reinterpret_cast<uint32_t*>(st + 28)) {
            if (n++ < 40) Log("[struggle] %s: Elika record present (%08x) -- pack action", side,
                              *reinterpret_cast<uint32_t*>(st + 28));
            return 0;
        }
        rec = *reinterpret_cast<uint32_t*>(st + (attacker ? 12 : 16));
        if (!rec || IsBadReadPtr(reinterpret_cast<void*>(rec), 0x24C)) return 0;
        pack = *reinterpret_cast<uint32_t*>(rec + 0x248);
        type = *reinterpret_cast<uint32_t*>(st + 112);
        if (!StruggleIsAddonPack(pack)) {
            if (n++ < 40) Log("[struggle] %s rec=%08x pack=%08x is not a DuelPackAddon -- pack action",
                              side, rec, pack);
            return 0;
        }
        const uint32_t off = attacker ? 2740u : 2760u;
        uint32_t* arr = *reinterpret_cast<uint32_t**>(pack + off);
        cnt = *reinterpret_cast<uint32_t*>(pack + off + 4) & 0x3FFF;
        if (arr && cnt && cnt <= 64 && !IsBadReadPtr(arr, cnt * 4)) {
            for (uint32_t i = 0; i < cnt; ++i) {
                uint32_t e = arr[i];
                if (e && !IsBadReadPtr(reinterpret_cast<void*>(e), 44) &&
                    *reinterpret_cast<uint32_t*>(e + 4) == type) { elem = e; break; }
            }
        }
        if (!elem) {
            if (n++ < 40) Log("[struggle] %s pack=%08x: no Struggle%s entry for type %u (%u entries) "
                              "-- pack action", side, pack, attacker ? "Att" : "Def", type, cnt);
            return 0;
        }
        uint32_t fm = *reinterpret_cast<uint32_t*>(st + 4);
        ent = reinterpret_cast<EseThis0>(0x007CCEF0)(fm);
        act = reinterpret_cast<EseThis1>(0x007DDDC0)(elem + 8, ent);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[struggle] %s lookup FAULTED (code %08X) st=%08x rec=%08x pack=%08x -- pack action",
            side, GetExceptionCode(), st, rec, pack);
        return 0;
    }
    if (n++ < 40)
        Log("[struggle] %s rec=%08x DuelPackAddon=%08x Struggle%s[type %u]=%08x ent=%08x -> action %08x%s",
            side, rec, pack, attacker ? "Att" : "Def", type, elem, ent, act,
            act ? "" : " (unresolved -- pack action)");
    return act;
}

__declspec(naked) void StruggleValidateStub() {
    __asm {
        mov  bl, al                              // displaced
        test bl, bl
        jz   no_elika
        cmp  byte ptr [g_fmDlcBytes + 4], 0      // FM[2982] StruggleWithoutElika
        jz   elika
        pushad
        pushfd
        push esi
        call StruggleValidateNote
        add  esp, 4
        popfd
        popad
        xor  bl, bl
    no_elika:
        jmp  [g_svNoElika]
    elika:
        jmp  [g_svElikaLookup]
    }
}

__declspec(naked) void StruggleEnterDefStub() {
    __asm {
        push 0
        push esi
        call StruggleAddonAction                 // cdecl: ebx/esi/edi/ebp preserved
        add  esp, 8
        test eax, eax
        jz   base
        jmp  [g_seDefPlay]                       // eax = action -> sub_A57150 on rec+576
    base:
        cmp  byte ptr [esi+5Ch], 0               // displaced
        jz   plain
        jmp  [g_seDefAlt]
    plain:
        jmp  [g_seDefBase]
    }
}

__declspec(naked) void StruggleEnterAttStub() {
    __asm {
        push 1
        push esi
        call StruggleAddonAction
        add  esp, 8
        test eax, eax
        jz   base
        jmp  [g_seAttPlay]
    base:
        cmp  byte ptr [esi+5Ch], 0
        jz   plain
        jmp  [g_seAttAlt]
    plain:
        jmp  [g_seAttBase]
    }
}

static bool StrugglePatch6(uintptr_t addr, const uint8_t* expect, void* stub) {
    uint8_t* p = reinterpret_cast<uint8_t*>(addr);
    if (memcmp(p, expect, 6) != 0) {
        Log("[struggle] %08x: unexpected bytes -- not patching", static_cast<unsigned>(addr));
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(stub) - (addr + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    p[5] = 0x90;
    VirtualProtect(p, 6, old, &old);
    return true;
}

static void PatchStruggleNoElika() {
    static const uint8_t kValidate[6] = { 0x8A,0xD8, 0x84,0xDB, 0x74,0x45 };
    static const uint8_t kEnterDef[6] = { 0x80,0x7E,0x5C,0x00, 0x74,0x0D };
    static const uint8_t kEnterAtt[6] = { 0x80,0x7E,0x5C,0x00, 0x74,0x11 };
    // All three or none: half a port would pick addon actions for a struggle Elika still joins.
    if (memcmp(reinterpret_cast<void*>(ADDR_STRUGGLE_VALIDATE), kValidate, 6) != 0 ||
        memcmp(reinterpret_cast<void*>(ADDR_STRUGGLE_ENT_DEF),  kEnterDef, 6) != 0 ||
        memcmp(reinterpret_cast<void*>(ADDR_STRUGGLE_ENT_ATT),  kEnterAtt, 6) != 0) {
        Log("[struggle] StruggleWithoutElika hooks NOT installed: unexpected bytes in sub_6935C0/sub_6BC200");
        return;
    }
    bool ok = StrugglePatch6(ADDR_STRUGGLE_VALIDATE, kValidate, &StruggleValidateStub);
    ok = StrugglePatch6(ADDR_STRUGGLE_ENT_DEF, kEnterDef, &StruggleEnterDefStub) && ok;
    ok = StrugglePatch6(ADDR_STRUGGLE_ENT_ATT, kEnterAtt, &StruggleEnterAttStub) && ok;
    Log("[struggle] StruggleWithoutElika hooks %s (validate 0069377B, enter 006BC266/006BC2BA)",
        ok ? "installed" : "PARTIALLY installed");
}

// AbilitySetClip teardown guard (credits crash, AV at 0x658224 in sub_658200).
// BhvPrinceData+424/+428 is a {base, override} pair of PrinceAbilitySet pointers, set by the
// AssassinAbilityEvent handler sub_695C70: mode 0 -> +424, mode 1 -> +428 (or 0 to clear).
// AbilitySetClip (D5352A62, vtable 0xD4F3C8, set @+28) sends mode 1 on clip start (slot 22
// sub_679190) and the clear on clip end (slot 23 sub_679210), always to the player. Destroy
// (slot 8 sub_652DF0) never runs the end, so an animation unloaded mid-clip leaves +428 dangling.
// X360 behaves the same; its data just never unloads that animation under a live clip.
// The guard clears +428 synchronously when it still holds this clip's set; the engine's own
// clear is a queued event (sub_883A10) that would land after the free.
static volatile LONG g_princeAbilityData = 0;   // last BhvPrinceData the handler resolved
static uintptr_t g_abilityHandlerResume = 0x00695C84;
static const uintptr_t ADDR_ABILITY_HANDLER_PROBE = 0x00695C7D;   // after `call edx` (vt[240])
static const uintptr_t ADDR_ABILITYCLIP_VT = 0x00D4F3C8;
static const uintptr_t VT_BHVPRINCEDATA = 0x00D5030C;

__declspec(naked) void AbilityHandlerDataProbe() {
    __asm {
        mov  dword ptr [g_princeAbilityData], eax   // eax = BhvPrinceData from vt[240]
        mov  edx, [esp+4]                           // displaced: event
        mov  ecx, [edx+18h]                         // displaced: mode
        jmp  [g_abilityHandlerResume]
    }
}

static uint32_t AbilityPrinceData() {
    const uint32_t d = static_cast<uint32_t>(g_princeAbilityData);
    if (!d || IsBadReadPtr(reinterpret_cast<void*>(d), 432)) return 0;
    return (*reinterpret_cast<uint32_t*>(d) == VT_BHVPRINCEDATA) ? d : 0;
}

extern "C" uint32_t __fastcall AbilityClipDestroy(uint32_t self, uint32_t) {
    uint32_t set = 0;
    __try {
        set = *reinterpret_cast<uint32_t*>(self + 28);
        const uint32_t d = set ? AbilityPrinceData() : 0;
        if (d && *reinterpret_cast<uint32_t*>(d + 428) == set) {
            *reinterpret_cast<uint32_t*>(d + 428) = 0;
            static int n = 0;
            if (n++ < 40)
                Log("[ability] AbilitySetClip %08x destroyed while its PrinceAbilitySet %08x was the Prince's "
                    "override (BhvPrinceData %08x +428) -- cleared before the free", self, set, d);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[ability] destroy guard FAULTED (code %08X) clip=%08x", GetExceptionCode(), self);
    }
    return reinterpret_cast<EseThis0>(0x00652DF0)(self);
}

static void AbilityClipLog(const char* what, uint32_t self) {
    static int n = 0;
    if (n >= 80) return;
    ++n;
    uint32_t set = 0, applied = 0, base = 0, over = 0;
    const uint32_t d = AbilityPrinceData();
    __try {
        set = *reinterpret_cast<uint32_t*>(self + 28);
        applied = *reinterpret_cast<uint8_t*>(self + 116);
        if (d) { base = *reinterpret_cast<uint32_t*>(d + 424); over = *reinterpret_cast<uint32_t*>(d + 428); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    Log("[ability] AbilitySetClip %08x %s: set=%08x applied=%u  BhvPrinceData=%08x base=%08x override=%08x",
        self, what, set, applied, d, base, over);
}

extern "C" void __fastcall AbilityClipStart(uint32_t self, uint32_t) {
    reinterpret_cast<void (__thiscall*)(uint32_t)>(0x00679190)(self);
    AbilityClipLog("START", self);
}

extern "C" void __fastcall AbilityClipEnd(uint32_t self, uint32_t) {
    reinterpret_cast<void (__thiscall*)(uint32_t)>(0x00679210)(self);
    AbilityClipLog("END", self);
}

// sub_658200 reads the {base, override} pair at BhvPrinceData+424 (the credits AV at 0x658224 is its
// override read). Replaced by an identical body that also (1) records BhvPrinceData = pair-424, so the
// destroy guard works even when the handler probe has not run yet this session, and (2) drops an
// override whose memory is already gone instead of faulting on it.
extern "C" int __fastcall AbilityPairQuery(int* pair, int) {
    const uint32_t d = reinterpret_cast<uint32_t>(pair) - 424;
    if (static_cast<uint32_t>(g_princeAbilityData) != d &&
        !IsBadReadPtr(reinterpret_cast<void*>(d), 4) && *reinterpret_cast<uint32_t*>(d) == VT_BHVPRINCEDATA)
        InterlockedExchange(&g_princeAbilityData, static_cast<LONG>(d));
    const int base = pair[0];
    if (!base) return 4;
    int over = pair[1];
    if (over && IsBadReadPtr(reinterpret_cast<void*>(over), 16)) {
        static int n = 0;
        if (n++ < 20) Log("[ability] dropped a freed PrinceAbilitySet override %08x (pair %p)", over, pair);
        pair[1] = 0;
        over = 0;
    }
    if (!over) return (*reinterpret_cast<uint8_t*>(base + 12) & 1) ? *reinterpret_cast<int*>(base + 4) : 0;
    if (!(*reinterpret_cast<uint8_t*>(base + 12) & 1) || !(*reinterpret_cast<uint8_t*>(over + 12) & 1)) return 0;
    const int a = *reinterpret_cast<int*>(base + 4), b = *reinterpret_cast<int*>(over + 4);
    return a > b ? b : a;
}

static void PatchAbilityClipGuard() {
    static const uint8_t kProbe[7] = { 0x8B,0x54,0x24,0x04, 0x8B,0x4A,0x18 };
    uint32_t* vt = reinterpret_cast<uint32_t*>(ADDR_ABILITYCLIP_VT);
    if (memcmp(reinterpret_cast<void*>(ADDR_ABILITY_HANDLER_PROBE), kProbe, 7) != 0 ||
        vt[8] != 0x00652DF0u || vt[22] != 0x00679190u || vt[23] != 0x00679210u) {
        Log("[ability] AbilitySetClip guard NOT installed: unexpected bytes/vtable");
        return;
    }
    DWORD old;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_ABILITY_HANDLER_PROBE);
    if (!VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &old)) return;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AbilityHandlerDataProbe) -
                                             (ADDR_ABILITY_HANDLER_PROBE + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4); p[5] = 0x90; p[6] = 0x90;
    VirtualProtect(p, 7, old, &old);
    if (!VirtualProtect(vt, 96, PAGE_READWRITE, &old)) return;
    vt[8]  = reinterpret_cast<uint32_t>(&AbilityClipDestroy);
    vt[22] = reinterpret_cast<uint32_t>(&AbilityClipStart);
    vt[23] = reinterpret_cast<uint32_t>(&AbilityClipEnd);
    VirtualProtect(vt, 96, old, &old);
    // sub_658200 -> AbilityPairQuery (jmp at the entry; the function is 0x39 bytes, self-contained)
    static const uint8_t kPair[6] = { 0x8B,0x01, 0x85,0xC0, 0x75,0x06 };
    uint8_t* q = reinterpret_cast<uint8_t*>(0x00658200);
    if (memcmp(q, kPair, 6) == 0 && VirtualProtect(q, 5, PAGE_EXECUTE_READWRITE, &old)) {
        const int32_t r2 = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AbilityPairQuery) - (0x00658200 + 5));
        q[0] = 0xE9; memcpy(q + 1, &r2, 4);
        VirtualProtect(q, 5, old, &old);
    } else {
        Log("[ability] sub_658200 replacement NOT installed: unexpected bytes");
    }
    Log("[ability] AbilitySetClip guard installed (handler probe 00695C7D, vtable 00D4F3C8 slots 8/22/23, pair query 00658200)");
}

// CGST graph-state tree: the DLC nodes.
// PC builder sub_605A70 (X360 sub_825A4B68) fills the registry dword_F37F7C, a DArray of 20-byte
// nodes {+0 id, +4 children DArray, +12 parents DArray}. Parsing both builders into trees and
// diffing them gives exactly these missing edges, all under 150: 316 (between 267 and 284), then
// after 264 the ComplexCharge 311/312 {313,315,314} and ShapeShift 317 {318,320,321,319,322}.
// SetGraphState (sub_6BBF90) walks the tree by id, so without them every DLC state write is cut
// down to [150] and no DLC graph rule (camera, FX) ever matches. X360 order is kept below.
typedef void (__thiscall* GraphTreeBuildFn)(int* reg);
typedef void* (__thiscall* GraphTreeAddChildFn)(int* reg, const int* parentId, const int* childId);

static void AddDlcGraphStates(int* reg) {
    static const int kEdges[][2] = {
        { 150, 316 },
        { 150, 311 }, { 311, 313 }, { 311, 315 }, { 311, 314 },
        { 150, 312 }, { 312, 313 }, { 312, 315 }, { 312, 314 },
        { 150, 317 }, { 317, 318 }, { 317, 320 }, { 317, 321 }, { 317, 319 }, { 317, 322 },
    };
    const auto AddChild = reinterpret_cast<GraphTreeAddChildFn>(0x005EB9D0);
    for (const auto& e : kEdges) AddChild(reg, &e[0], &e[1]);

    // X360 adds 316 right after 267; sub_5EB9D0 appends, so move it back into that slot.
    int** nodes = reinterpret_cast<int**>(reg[0]);
    const int nNodes = reg[1] & 0x3FFF;
    for (int i = 0; i < nNodes; ++i) {
        if (!nodes[i] || nodes[i][0] != 150) continue;
        int** kids = reinterpret_cast<int**>(nodes[i][1]);
        const int n = nodes[i][2] & 0x3FFF;
        int at267 = -1, at316 = -1;
        for (int k = 0; k < n; ++k) {
            if (kids[k][0] == 267) at267 = k;
            if (kids[k][0] == 316) at316 = k;
        }
        if (at267 >= 0 && at316 > at267 + 1) {
            int* moved = kids[at316];
            memmove(kids + at267 + 2, kids + at267 + 1, (at316 - at267 - 1) * sizeof(int*));
            kids[at267 + 1] = moved;
        }
        Log("[graph] CGST tree: DLC nodes 311-322 added (150 now has %d children, 316 at %d)",
            n, at267 + 1);
        return;
    }
    Log("[graph] CGST tree: node 150 not found -- DLC nodes added without reordering");
}

static void __fastcall GraphTreeBuildHook(int* reg, int /*edx*/) {
    reinterpret_cast<GraphTreeBuildFn>(0x00605A70)(reg);
    AddDlcGraphStates(reg);
}

static void PatchGraphTreeBuild() {
    const uintptr_t site = 0x0063B134;
    uint8_t* p = reinterpret_cast<uint8_t*>(site);
    int32_t rel;
    memcpy(&rel, p + 1, 4);
    if (p[0] != 0xE8 || site + 5 + rel != 0x00605A70) {
        Log("[graph] CGST tree: unexpected call at 0063B134 -- not patching");
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&GraphTreeBuildHook) - (site + 5));
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    Log("[graph] CGST tree hook installed at 0063B134");
}
