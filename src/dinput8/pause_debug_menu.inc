static int PauseListRows(uint8_t* handler) {
    __try {
        uint8_t* list = handler ? *reinterpret_cast<uint8_t**>(handler + 88) : nullptr;
        if (!list || IsBadReadPtr(list, 0x90)) return -1;
        const uint32_t b = *reinterpret_cast<uint32_t*>(list + 0x80);
        const uint32_t e = *reinterpret_cast<uint32_t*>(list + 0x84);
        if (!b || e < b) return -1;
        return static_cast<int>((e - b) / 84);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}

extern "C" char __fastcall PauseInitLog(uint8_t* self, void* /*edx*/, void* a2) {
    const int before = PauseListRows(self);
    const char r = reinterpret_cast<char (__thiscall*)(uint8_t*, void*)>(ADDR_PAUSE_INIT)(self, a2);
    const LONG n = InterlockedIncrement(&g_pauseInits);
    const int after = PauseListRows(self);
    void* debugMenu = nullptr;
    __try { debugMenu = reinterpret_cast<void* (__stdcall*)(uint32_t)>(EXE(0x00AB99D0))(0x5345255Fu); }
    __except (EXCEPTION_EXECUTE_HANDLER) { debugMenu = nullptr; }
    Log("[pause] list BUILD #%ld handler=%p ret=%d rows %d -> %d (builds %ld / clears %ld)%s  DebugMenuHandler_m=%p  caller=%p",
        n, self, r, before, after, n, g_pauseUninits,
        after > 4 ? "  <-- EXTRA ROWS: the console 'Option' rows / debug menu state" : "", debugMenu,
        _ReturnAddress());
    return r;
}

extern "C" int __fastcall PauseUninitLog(uint8_t* self, void* /*edx*/) {
    const int before = PauseListRows(self);
    const int r = reinterpret_cast<int (__thiscall*)(uint8_t*)>(ADDR_PAUSE_UNINIT)(self);
    const LONG n = InterlockedIncrement(&g_pauseUninits);
    Log("[pause] list CLEAR #%ld handler=%p rows %d -> %d (builds %ld / clears %ld)  caller=%p",
        n, self, before, PauseListRows(self), g_pauseInits, n, _ReturnAddress());
    return r;
}

// Diagnostic: the menu manager's world-change pass, sub_ABA440 (X360 sub_82A24800). It runs on
// the world manager's world-changed signal (sub_894BD0 case 2 -> F382E8+84) and is the only caller
// of handler Uninit (+0xC4). Logs, per MenuComponent, whether its page's world (page+116) matches
// the new world.
static const uintptr_t ADDR_MENU_WORLD_PASS = EXE(0x00ABA440);
static const uint32_t  VT_PAUSE_MAIN_HANDLER = EXE(0x00D54478);

extern "C" void __cdecl OnMenuWorldPass(uint8_t* mgr) {
    __try {
        const uint32_t top = reinterpret_cast<uint32_t (__cdecl*)()>(EXE(0x0084D8D0))();
        uint8_t** list = *reinterpret_cast<uint8_t***>(mgr + 188);
        const uint32_t n = *reinterpret_cast<uint32_t*>(mgr + 192) & 0x3FFF;
        Log("[pause] menu world pass: world top=%08X (mgr+132 was %08X), %u handler(s), InterfaceManager=%08X", top,
            *reinterpret_cast<uint32_t*>(mgr + 132), n, *reinterpret_cast<uint32_t*>(EXE(0x00F3819C)));
        for (uint32_t i = 0; list && i < n && i < 64; ++i) {
            uint8_t* h = list[i];
            if (!h || IsBadReadPtr(h, 16)) continue;
            uint8_t* page = *reinterpret_cast<uint8_t**>(h + 8);
            const uint32_t pageWorld = (page && !IsBadReadPtr(page, 120)) ? *reinterpret_cast<uint32_t*>(page + 116) : 0;
            const uint32_t vt = *reinterpret_cast<uint32_t*>(h);
            Log("[pause]   handler %p vt=%08X page=%p pageWorld=%08X -> %s%s", h, vt, page, pageWorld,
                (page && pageWorld == top) ? "WILL UNINIT (clear)" : "skipped",
                vt == VT_PAUSE_MAIN_HANDLER ? "   <-- MAIN PAUSE MENU" : "");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[pause] menu world pass: probe faulted"); }
}

static const uintptr_t kExeABA447 = EXE(0x00ABA447);
__declspec(naked) void MenuWorldPassHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call OnMenuWorldPass
        add  esp, 4
        popfd
        popad
        push ecx                 // displaced prologue: 51 53 55 56 57 8B F9
        push ebx
        push ebp
        push esi
        push edi
        mov  edi, ecx
        push kExeABA447
        ret
    }
}

// Diagnostic: main pause handler (MainPauseMenuHandler_m, vtable 0xD54478) activate/deactivate.
// The activation counter is the byte at +101. Slot 13 (sub_6AD150) runs on 0 -> 1: it creates a
// new page object at +0x74 and builds the list (sub_ABC630). Slot 15 (sub_6FD670 -> sub_ABC710)
// runs when the counter drops back to 0 and clears through the page object at +0x74.
static const uintptr_t VT_MAINPAUSE_SLOT13 = EXE(0x00D544AC);   // -> sub_6AD150
static const uintptr_t VT_MAINPAUSE_SLOT15 = EXE(0x00D544B4);   // -> sub_6FD670 (jmp sub_ABC710)
static const uintptr_t ADDR_MAINPAUSE_ACTIVATE   = EXE(0x006AD150);
static const uintptr_t ADDR_MAINPAUSE_DEACTIVATE = EXE(0x006FD670);

static void PausePageState(uint8_t* h, uint8_t** page, uint8_t** list, int* counter) {
    *page = nullptr; *list = nullptr; *counter = -1;
    __try {
        *counter = h[101];
        *page = *reinterpret_cast<uint8_t**>(h + 0x74);
        if (*page && !IsBadReadPtr(*page, 92)) *list = *reinterpret_cast<uint8_t**>(*page + 88);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

extern "C" int __fastcall MainPauseActivateLog(uint8_t* self, void* /*edx*/) {
    uint8_t *p0, *l0, *p1, *l1; int c0, c1;
    PausePageState(self, &p0, &l0, &c0);
    const int r = reinterpret_cast<int (__thiscall*)(uint8_t*)>(ADDR_MAINPAUSE_ACTIVATE)(self);
    PausePageState(self, &p1, &l1, &c1);
    Log("[pause] ACTIVATE handler=%p counter %d->%d page %p(list %p) -> %p(list %p)%s  caller=%p",
        self, c0, c1, p0, l0, p1, l1,
        (p0 && p1 && p0 != p1) ? (l0 ? "  <-- PAGE SWAPPED, the old page had BUILT (stale rows risk)"
                                     : "  <-- page swapped") : "",
        _ReturnAddress());
    return r;
}

extern "C" int __fastcall MainPauseDeactivateLog(uint8_t* self, void* /*edx*/) {
    uint8_t *p0, *l0, *p1, *l1; int c0, c1;
    PausePageState(self, &p0, &l0, &c0);
    const int r = reinterpret_cast<int (__thiscall*)(uint8_t*)>(ADDR_MAINPAUSE_DEACTIVATE)(self);
    PausePageState(self, &p1, &l1, &c1);
    Log("[pause] DEACTIVATE handler=%p counter %d->%d page %p(list %p)%s  caller=%p",
        self, c0, c1, p0, l0,
        !p0 ? "  <-- NO PAGE: the clear cannot run" : !l0 ? "  <-- page never built: the clear does nothing" : "",
        _ReturnAddress());
    return r;
}

// Diagnostic: InterfaceManager (0x4BC9474F, global dword_F3819C) slot 8, sub_AC44F0. Its teardown
// runs sub_AC4000 / sub_AC4230, the only passes that lower menu activation counters.
static const uintptr_t VT_IFMGR_SLOT8 = EXE(0x00D9CE20);
static const uintptr_t ADDR_IFMGR_TEARDOWN = EXE(0x00AC44F0);
extern "C" void __fastcall IfMgrTeardownLog(uint8_t* self, void* /*edx*/) {
    Log("[pause] InterfaceManager %p TEARDOWN (slot 8) begin, global=%08X  caller=%p", self,
        *reinterpret_cast<uint32_t*>(EXE(0x00F3819C)), _ReturnAddress());
    reinterpret_cast<void (__thiscall*)(uint8_t*)>(ADDR_IFMGR_TEARDOWN)(self);
    Log("[pause] InterfaceManager %p TEARDOWN end", self);
}

// Diagnostic: parent pause menu (PauseMenuHandler_m) slot 13, sub_6952C0. Resets the pause state
// machine and runs sub_ABC630 on its own page object.
static const uintptr_t VT_PAUSEPARENT_SLOT13 = EXE(0x00D56F14);
static const uintptr_t ADDR_PAUSEPARENT_ACTIVATE = EXE(0x006952C0);
extern "C" int __fastcall PauseParentActivateLog(uint8_t* self, void* /*edx*/) {
    uint8_t *p0, *l0, *p1, *l1; int c0, c1;
    PausePageState(self, &p0, &l0, &c0);
    const int r = reinterpret_cast<int (__thiscall*)(uint8_t*)>(ADDR_PAUSEPARENT_ACTIVATE)(self);
    PausePageState(self, &p1, &l1, &c1);
    Log("[pause] PARENT ACTIVATE (PauseMenuHandler_m) handler=%p counter %d->%d page %p(list %p) -> %p(list %p)  caller=%p",
        self, c0, c1, p0, l0, p1, l1, _ReturnAddress());
    return r;
}

// X360 parity: the menu world pass is run twice per world change.
//
// X360 set-current-world (sub_821FB790) calls the pass directly (0x821FBE54) and then fires the
// world-changed signal (0x821FC068), whose callback runs it again. PC sub_894BD0 dropped the direct
// call but kept the nullsub(world) after it; that call (0x8950FA, cdecl) is retargeted here.
//
// Each pass increments every per-world menu's byte activation counter. When the pause menu's
// counter wraps, the pause list is built a second time: four unlabelled "Option" rows, the first
// opening DebugMenuHandler_m. Kill switch: DLC_NO_MENU_PASS_DIRECT.
static const uintptr_t ADDR_WORLDSET_NULLSUB_CALL = EXE(0x008950FA);   // E8 -> nullsub_3 (0x00A60A60)
static const uintptr_t ADDR_NULLSUB_3             = EXE(0x00A60A60);
static LONG g_directMenuPasses = 0;

extern "C" void __cdecl WorldSetDirectMenuPass(void* /*world*/) {
    __try {
        uint8_t* mgr = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E808);   // MagmaMenuManager
        if (!mgr) return;
        const LONG n = InterlockedIncrement(&g_directMenuPasses);
        if (n <= 8) Log("[pause] set-current-world: direct menu world pass #%ld (X360 sub_82A24800 call)", n);
        reinterpret_cast<void (__thiscall*)(uint8_t*)>(ADDR_MENU_WORLD_PASS)(mgr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[pause] set-current-world: direct menu world pass FAULTED (%08X)", GetExceptionCode());
    }
}

static void PatchWorldSetDirectMenuPass() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_WORLDSET_NULLSUB_CALL);
    const int32_t want = static_cast<int32_t>(ADDR_NULLSUB_3 - (ADDR_WORLDSET_NULLSUB_CALL + 5));
    if (p[0] != 0xE8 || *reinterpret_cast<int32_t*>(p + 1) != want) {
        Log("[pause] direct menu world pass: unexpected bytes at 0x%08X -- NOT installed", ADDR_WORLDSET_NULLSUB_CALL);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    *reinterpret_cast<int32_t*>(p + 1) = static_cast<int32_t>(
        reinterpret_cast<uintptr_t>(&WorldSetDirectMenuPass) - (ADDR_WORLDSET_NULLSUB_CALL + 5));
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    Log("[pause] set-current-world now calls the menu world pass directly (X360 parity, 0x8950FA)");
}

static void PatchPauseListProbe() {
    AlertPatchSlot(VT_PAUSE_INIT_SLOT,   ADDR_PAUSE_INIT,   &PauseInitLog,   "pause list build probe (slot 38)");
    AlertPatchSlot(VT_PAUSE_UNINIT_SLOT, ADDR_PAUSE_UNINIT, &PauseUninitLog, "pause list clear probe (slot 39)");
    AlertPatchSlot(VT_MAINPAUSE_SLOT13, ADDR_MAINPAUSE_ACTIVATE,   &MainPauseActivateLog,   "main pause activate probe (slot 13)");
    AlertPatchSlot(VT_MAINPAUSE_SLOT15, ADDR_MAINPAUSE_DEACTIVATE, &MainPauseDeactivateLog, "main pause deactivate probe (slot 15)");
    AlertPatchSlot(VT_IFMGR_SLOT8, ADDR_IFMGR_TEARDOWN, &IfMgrTeardownLog, "InterfaceManager teardown probe (slot 8)");
    AlertPatchSlot(VT_PAUSEPARENT_SLOT13, ADDR_PAUSEPARENT_ACTIVATE, &PauseParentActivateLog, "parent pause activate probe (slot 13)");
    static const uint8_t kPass[7] = { 0x51, 0x53, 0x55, 0x56, 0x57, 0x8B, 0xF9 };
    if (PatchEntryJump(ADDR_MENU_WORLD_PASS, kPass, 7, &MenuWorldPassHook, "menu world-change pass probe (sub_ABA440)"))
        Log("[pause] menu world-change pass probe installed (sub_ABA440)");
}
