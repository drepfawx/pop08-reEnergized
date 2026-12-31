static void MStateWalk(FILE* f, uint32_t h, int depth, int* n) {
    if (*n >= 6000 || depth > 24) return;
    uint32_t obj = 0, fl = 0, uid = 0, vt = 0;
    if (!ChargeReadU32(h, &obj) || !ChargeReadU32(h + 8, &fl) || !ChargeReadU32(h + 12, &uid)) return;
    ++*n;
    if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 0xD0)) {
        fprintf(f, "%*s%08x obj=%08x flags=%08x UNRESOLVED\n", depth * 2, "", uid, obj, fl);
        return;
    }
    ChargeReadU32(obj, &vt);
    fprintf(f, "%*s%08x vt=%08x %s |", depth * 2, "", uid, vt, RtClassName(obj));
    for (uint32_t o = 0x00; o < 0xD0; o += 4)
        fprintf(f, " %08x", *reinterpret_cast<uint32_t*>(obj + o));
    fprintf(f, "\n");
    if (vt != EXE(0x00D99E18)) return;
    uint32_t arr = *reinterpret_cast<uint32_t*>(obj + 156);
    uint32_t cnt = *reinterpret_cast<uint32_t*>(obj + 160) & 0x3FFF;
    if (!arr || cnt > 512 || IsBadReadPtr(reinterpret_cast<void*>(arr), cnt * 4)) return;
    for (uint32_t i = 0; i < cnt; ++i) MStateWalk(f, reinterpret_cast<uint32_t*>(arr)[i], depth + 1, n);
}

static void MissionStateSnapshotTick() {
    if (!g_mstateDumpEnabled) return;
    static DWORD s_second = 0;                    // a second snapshot 25 s after the first
    if (s_second && GetTickCount() >= s_second) { s_second = 0; }
    else if (!g_mstateDumpAt || GetTickCount() < g_mstateDumpAt) return;
    else { g_mstateDumpAt = 0; s_second = GetTickCount() + 25000; }
    static int seq = 0;
    char name[64];
    sprintf_s(name, "mission_state_%d.txt", ++seq);
    FILE* f = fopen(name, "w");
    if (!f) return;
    int n = 0;
    __try {
        const uint32_t mm = *reinterpret_cast<uint32_t*>(EXE(0x00F0E86C));
        const uint32_t root = mm ? *reinterpret_cast<uint32_t*>(mm + 72) : 0;   // holder(+40)+32
        fprintf(f, "world=%08x MissionManager=%08x root handle=%08x\n", CurrentWorldUid(), mm, root);
        if (mm && !IsBadReadPtr(reinterpret_cast<void*>(mm), 0x100)) {
            fprintf(f, "MM |");
            for (uint32_t o = 0; o < 0x100; o += 4) fprintf(f, " %08x", *reinterpret_cast<uint32_t*>(mm + o));
            fprintf(f, "\n");
        }
        if (root) MStateWalk(f, root, 0, &n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        fprintf(f, "WALK FAULTED %08X\n", GetExceptionCode());
    }
    fclose(f);
    Log("[mstate] mission tree snapshot -> %s (%d item(s), world %08x)", name, n, CurrentWorldUid());
}

static void MissionWatchTick() {
    MissionStateSnapshotTick();
    (void)&WorldFxReport;   // disabled: diagnostic only, called RtClassName on a vtable pointer
    LoadingWatchTick();
    LoadMuteTick();
    if (!g_epilogueOn) {   // base game: only what the menus and the world switches need
        WorldEpochTick();
        DlcLocalizationTick();   // the Epilogue strings (menu entry, save titles) must resolve in the menus
        SaveLoadHostTick();
        OptionsCarryTick();
        return;
    }
    LodDlcQueueTick();
    MourningKingProbe();
    KingPackTick();
    DumpWorldRegistry();
    OnDemandLoaderTick();
    KingPackHandlesTick();
    DuelProbeTick();
    WorldEpochTick();                 // must precede DuelApplyTick: it re-arms what that uses
    DuelApplyTick();
    DlcLocalizationTick();            // DLC subtitles: the TEXT
    DlcExtraOasisInfoTick();          // DLC subtitles: which spoken line maps to it
    DlcRequestGraphBooksOnDemand();
    DlcGraphAddonApplyTick();
    RuleWatchTick();
    ChargeDumpPacks();
    ChargeEnsureCgstNodes();
    ChargeAnimTableTick();
    ChargeInputTick();
    ChargeClashHostTick();
    ShapeShiftHostTick();
    SaveLoadHostTick();
    OptionsCarryTick();
    for (uint32_t i = 0; i < g_seqWatchN; ++i) {
        SeqWatch& w = g_seqWatch[i];
        uint8_t* p = reinterpret_cast<uint8_t*>(w.self);
        if (!p || IsBadReadPtr(p + 192, 8)) continue;
        int st   = *reinterpret_cast<int*>(p + 152);
        int pend = *reinterpret_cast<int*>(p + 192);
        if (st != w.lastState || pend != w.lastPend) {
            Log("[mission] STATE  %-20s state %d -> %d   pending %d -> %d",
                w.nm, w.lastState, st, w.lastPend, pend);
            w.lastState = st;
            w.lastPend  = pend;
        }
    }
}

__declspec(naked) void MIListStartHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call LogMIListStart
        add  esp, 4
        popfd
        popad
        jmp  [g_origMIListStart]
    }
}

__declspec(naked) void MISceneStartHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call LogMISceneStart
        add  esp, 4
        popfd
        popad
        jmp  [g_origMISceneStart]
    }
}

// MissionManager::SetRootMission (sub_A88F30) decides which mission graph runs. sub_406EE0
// calls it only when the /mission name resolved to a live uid, and skips it silently on a miss.
// Logging the uid shows whether DLC_Root (d3258002) became the root. The 5-byte prologue is
// whole instructions.
static const uintptr_t ADDR_SET_ROOT_MISSION = EXE(0x00A88F30);
static uintptr_t g_resumeSetRoot = ADDR_SET_ROOT_MISSION + 5;

uint32_t g_bootRootUid = 0;   // the root WinMain's mission bootstrap set (/mission:pop0_root)

extern "C" void __cdecl LogSetRootMission(void* self, void** pHandle) {
    void* obj = nullptr; bool res = false;
    uint32_t uid = pHandle && !IsBadReadPtr(pHandle, 4) ? HandleInfo(*pHandle, &obj, &res) : 0;
    Log("[mission] SetRootMission mgr=%p  uid=%08x  %s  obj=%p", self, uid,
        res ? "RESOLVED" : "UNRESOLVED", obj);
    if (!g_bootRootUid && res && uid && uid != 0xD3258002u) {
        g_bootRootUid = uid;
        Log("[mission] boot mission root recorded: %08x (sub_4070A0 -> sub_406EE0, /mission option)", uid);
    }
    // Still inside sub_406EE0, right after its own sub_516810 for the root, so the streaming
    // context (dword_E46938/E4693C) is live: the one place load-on-demand requests can be made.
    // Not DlcRequestGraphBooks(): that blocking path deadlocked streaming from here, so the books
    // are requested from the tick through the engine's deferring loader.
    if (uid == 0xD3258002u) DlcLoadOnDemandApply();
}

__declspec(naked) void SetRootMissionHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+40]          // a2 = &handle (orig [esp+4] + 36 for pushad/pushfd)
        push eax
        mov  eax, [esp+32]          // pushad-saved ECX = this (+28, +4 for the push above)
        push eax
        call LogSetRootMission
        add  esp, 8
        popfd
        popad
        push ecx                    // the displaced prologue
        push ebx
        push esi
        mov  esi, ecx
        jmp  [g_resumeSetRoot]
    }
}

static void PatchSetRootMission() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SET_ROOT_MISSION);
    if (p[0] != 0x51 || p[1] != 0x53 || p[2] != 0x56 || p[3] != 0x8B || p[4] != 0xF1) {
        Log("[mission] SetRootMission hook: unexpected bytes (%02x %02x %02x %02x %02x) -- not patching",
            p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[mission] SetRootMission hook: VirtualProtect failed: %lu", GetLastError());
        return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SetRootMissionHook)
                                       - (ADDR_SET_ROOT_MISSION + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    Log("[mission] SetRootMission hook: redirected %08x to %p", ADDR_SET_ROOT_MISSION, &SetRootMissionHook);
}

static void PatchMissionVtables() {
    struct { uintptr_t vt; MissionStartFn* save; void* hook; const char* nm; } t[] = {
        { ADDR_VT_MILIST,  &g_origMIListStart,  reinterpret_cast<void*>(&MIListStartHook),  "MissionItemList"           },
        { ADDR_VT_MISCENE, &g_origMISceneStart, reinterpret_cast<void*>(&MISceneStartHook), "MissionItemSceneSequencer" },
    };
    for (int i = 0; i < 2; ++i) {
        void** slot = reinterpret_cast<void**>(t[i].vt + VT_SLOT_START * 4);
        DWORD old;
        if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) {
            Log("[mission] vtable hook: VirtualProtect failed for %s: %lu", t[i].nm, GetLastError());
            continue;
        }
        *t[i].save = reinterpret_cast<MissionStartFn>(*slot);
        *slot = t[i].hook;
        VirtualProtect(slot, 4, old, &old);
        Log("[mission] vtable hook: %s slot %u  %p -> %p", t[i].nm, VT_SLOT_START, *t[i].save, t[i].hook);
    }
}

__declspec(naked) void RegistryTailHook() {
    __asm {
        pushad
        push esi                    // esi == this + 0x18 at this point
        call AppendDlcWorld
        add esp, 4
        popad
        // displaced epilogue
        pop edi
        pop esi
        pop ebp
        pop ebx
        retn 4
    }
}

// Diagnostic: log the world-load entry points (sub_407150 and the registry) on every boot,
// so a normal boot and a DLC boot can be compared.
static const uintptr_t ADDR_SUB_407150 = EXE(0x00407150);   // prologue: A1 18 93 EE 00 (5 bytes)
static const uintptr_t ADDR_SUB_96AD80 = EXE(0x0096AD80);   // prologue: 53 55 56 57 8B D9 (6 bytes)
static const uintptr_t ADDR_SUB_9CA650 = EXE(0x009CA650);   // prologue: 53 55 56 57 8B 7C 24 14 (8)
static uintptr_t g_resume407150 = EXE(0x00407155);
static uintptr_t g_resume96AD80 = EXE(0x0096AD86);
static uintptr_t g_resume9CA650 = EXE(0x009CA658);

static void LogRegistrySnapshot(const char* when) {
    uint8_t* reg = *reinterpret_cast<uint8_t**>(EXE(0x00F0E868));
    if (!reg) { Log("[dlc] %s: dword_F0E868 = NULL", when); return; }
    if (IsBadReadPtr(reg + 0x1C, 8)) { Log("[dlc] %s: dword_F0E868 = %p (unreadable)", when, reg); return; }
    uint8_t** arr = *reinterpret_cast<uint8_t***>(reg + 0x1C);
    uint32_t packed = *reinterpret_cast<uint32_t*>(reg + 0x20);
    Log("[dlc] %s: dword_F0E868=%p arr=%p count=%u cap=%u",
        when, reg, arr, packed & 0x3FFF, (packed >> 14) & 0x3FFF);
}

// sub_407150(a1): a1+1944 world count, a1+1948 first entry (stride 520); entry+512 is a
// pre-resolved id that skips the name lookup when nonzero.
extern "C" void __cdecl LogWorldLoadEntry(uint8_t* a1) {
    LogRegistrySnapshot("sub_407150 entry");
    if (!a1 || IsBadReadPtr(a1 + 1944, 4)) { Log("[dlc] sub_407150: bad options %p", a1); return; }
    uint32_t n = *reinterpret_cast<uint32_t*>(a1 + 1944);
    Log("[dlc] sub_407150: world count=%u", n);
    for (uint32_t i = 0; i < n && i < 8; ++i) {
        uint8_t* e = a1 + 1948 + i * 520;
        if (IsBadReadPtr(e, 516)) break;
        Log("[dlc]   world[%u] name=\"%s\"  preresolved_id=%08x",
            i, reinterpret_cast<const char*>(e), *reinterpret_cast<uint32_t*>(e + 512));
    }
}

extern "C" void __cdecl LogWorldLookup(uint8_t* self, const char* name) {
    static int n = 0;
    if (n++ >= 24) return;
    if (!self) { Log("[dlc] sub_96AD80(NULL, \"%s\")  <-- would fault", name ? name : "(null)"); return; }
    uint32_t packed = IsBadReadPtr(self + 0x20, 4) ? 0 : *reinterpret_cast<uint32_t*>(self + 0x20);
    Log("[dlc] sub_96AD80(self=%p, \"%s\")  count=%u", self, name ? name : "(null)", packed & 0x3FFF);
}

extern "C" void __cdecl LogRegistryDeser(uint8_t* self) {
    Log("[dlc] sub_9CA650 (world-registry Deserialize) CALLED, this=%p", self);
}

__declspec(naked) void Sub407150Hook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+40]           // a1
        push eax
        call LogWorldLoadEntry
        add esp, 4
        popfd
        popad
        mov  eax, kExeEE9318      // the displaced prologue
        mov  eax, dword ptr [eax]
        jmp [g_resume407150]
    }
}

__declspec(naked) void Sub96AD80Hook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+40]           // String2
        push eax
        mov eax, [esp+32]           // saved ECX = this
        push eax
        call LogWorldLookup
        add esp, 8
        popfd
        popad
        push ebx                    // the displaced prologue
        push ebp
        push esi
        push edi
        mov ebx, ecx
        jmp [g_resume96AD80]
    }
}

__declspec(naked) void Sub9CA650EntryHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+28]           // saved ECX = this
        push eax
        call LogRegistryDeser
        add esp, 4
        popfd
        popad
        push ebx                    // the displaced prologue
        push ebp
        push esi
        push edi
        mov edi, dword ptr [esp+14h]
        jmp [g_resume9CA650]
    }
}

static bool PatchJmp(uintptr_t at, void* to, size_t displaced, const char* what) {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(at), displaced, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] %s hook: VirtualProtect failed: %lu", what, GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(to) - (at + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    for (size_t i = 5; i < displaced; ++i) p[i] = 0x90;
    VirtualProtect(reinterpret_cast<void*>(at), displaced, oldProtect, &oldProtect);
    Log("[dlc] %s hook: redirected %08x to %p", what, at, to);
    return true;
}

void WorldDeserHook();   // defined below, with the World::Deserialize probe
void SlotResolveHook();
void BlockStreamHook();
void BlockReadHook();
void ResSetupHook();
static const uintptr_t ADDR_SUB_5017B0_FWD = EXE(0x005017B0);
static const uintptr_t ADDR_BLOCKREAD_FWD = EXE(0x004F451D);
static const uintptr_t ADDR_SUB_4F44F0_FWD = EXE(0x004F44F0);
static const uintptr_t ADDR_SUB_5137B0_FWD = EXE(0x005137B0);
void CursorHook();
extern "C" void __cdecl DumpCursors(void);
void ConstructByUidHook();
static const uintptr_t ADDR_SUB_509C50_FWD = EXE(0x00509C50);
void NestedObjectHook();
static const uintptr_t ADDR_SUB_956C60_FWD = EXE(0x00956C60);
static const uintptr_t ADDR_SUB_515B50_FWD = EXE(0x00515B50);

// Diagnostic: sub_473C00 (stream@ecx, dest, ti), the in-place embedded reader (PS3 sub_1399A8).
// It reads the [uid][typehash] header and calls Deserialize (slot 2) on the object at dest.
// Logs dest and caller when dest has a null vtable (historic DuelPackAddon fault at 0x473C54).
static uintptr_t g_resume473C00 = EXE(0x00473C07);   // 55 56 8B F1 8B 46 10 = 7 displaced bytes
