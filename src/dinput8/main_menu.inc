static void PatchAlertConsoleInputs() {
    AlertPatchSlot(VT_ALERT_PAGE_SLOT14,     ADDR_ALERT_PAGE_KEYDOWN,  &AlertPageKeyDown,    "P_AlertTCR input down (page slot 14)");
    AlertPatchSlot(VT_ALERT_LISTENER_SLOT9,  ADDR_ALERT_LISTENER_OK,   &AlertListenerAccept, "alert button accept (listener slot 9)");
    AlertPatchSlot(VT_ALERT_LISTENER_SLOT10, ADDR_ALERT_LISTENER_BACK, &AlertListenerBack,   "alert button back (listener slot 10)");
    for (int i = 0; i < 3; ++i) {
        char what[64];
        sprintf(what, "widget input down (slot 19, vtable %d)", i);
        AlertPatchSlot(VT_WIDGET_SLOT19[i], ADDR_WIDGET_KEYDOWN, &AlertWidgetKeyDown, what);
    }
}

extern "C" void __cdecl ShowEpilogueAlertFromRow(void* handler, void* list, void* arg0) {
    g_alertHandler = handler;
    g_alertList    = list;
    g_alertArg0    = arg0;
    __try {
        void* mgr = *reinterpret_cast<void**>(ADDR_DWORD_F0E808);
        if (!mgr) { Log("[dlc] alert: menu manager global is null"); ClearRowLatch(); SetActionCode(4); return; }

        // delegate block sub_ABFEE0 copies into desc+36: {ctx0, ctx1, param, fn}
        uint32_t delegate[4] = { 0, 0, 0, reinterpret_cast<uint32_t>(&EpilogueAlertCallback) };

        uint8_t desc[52];
        memset(desc, 0, sizeof(desc));
        typedef void* (__thiscall *MakeAlertFn)(void* out, uint32_t text, char twoBtn,
                                                void* delegate16, uint32_t b0loc, int b0code,
                                                uint32_t b1loc, int b1code);
        reinterpret_cast<MakeAlertFn>(ADDR_MAKE_ALERT)(desc, LOC_ALERT_BODY, 1, delegate,
                                                       LOC_ALERT_BTN0, ALERT_CODE_NEW_GAME,
                                                       LOC_ALERT_BTN1, ALERT_CODE_LOAD_GAME);
        // sub_AC0720's cancel press (index 2) passes desc+28, the console's desc+60
        *reinterpret_cast<int32_t*>(desc + 28) = ALERT_CODE_CANCEL;
        Log("[dlc] alert: descriptor built (mgr=%p codes new=%d load=%d cancel=%d)", mgr,
            ALERT_CODE_NEW_GAME, ALERT_CODE_LOAD_GAME, ALERT_CODE_CANCEL);
        OverrideAlertText();
        typedef int (__thiscall *ShowAlertFn)(void* mgr, void* desc, char clearStack);
        int r = reinterpret_cast<ShowAlertFn>(ADDR_SHOW_ALERT)(mgr, desc, 0);
        Log("[dlc] alert: sub_AB9DA0 returned %d", r);
        g_alertPage = AlertPageFromNode(HASH_ALERT_PAGE);   // the page the buttons live on
        g_alertInputDiag = 12;    // log any input id we do not already handle
        g_alertPadDiagLeft = 40;  // and whether the engine's button state is live while we are up
        SnapshotAlertFocus(g_alertPage);
        ApplyAlertGlyphs();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] alert: FAULTED (%08X) -- falling back to the pre-alert behaviour",
            GetExceptionCode());
        ClearRowLatch();
        SetActionCode(4);   // straight to StartDlcNewGame on the next tick, as before
    }
}

// The alert is raised from the row handler (ShowEpilogueAlertFromRow). This is the one start path
// shared by the New Game choice, the DLC_NO_EPILOGUE_ALERT path and the fault fallback.
extern "C" void __cdecl StartDlcNewGame(void* curState) {
    StartDlcNewGameNow(curState);
}

extern "C" void __cdecl StartDlcNewGameNow(void* curState) {
    uint8_t* cs  = reinterpret_cast<uint8_t*>(curState);
    void*    sm  = *reinterpret_cast<void**>(cs + 4);
    uint8_t* mgr = *reinterpret_cast<uint8_t**>(cs + 0x0C);
    Log("[dlc] start: Epilogue -> new game in the DLC world (sm=%p mgr=%p)", sm, mgr);
    if (!mgr || !sm) { Log("[dlc] start: no mgr/sm"); return; }

    // TransitionGate holds the key 11 transition below until DLCWorld is current
    g_epilogueLaunch = true;

    __try { MarkDlcWorldElement(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] start: marking threw"); }

    // mgr[0x222] gates the main menu's New Game
    Log("[dlc] start: mgr+0x222=%u", mgr[0x222]);

    // X360 starts the DLC from pregame key 0x15 (update sub_826734A0), not New Game:
    //     *(loader+60) = 1;  sub_82673028(mgr, 0);  transition(11)
    // New Game (sub_826731A0) passes 1. The prep stores the flag at mgr+548 (PC +0x21C) and the in-game
    // enter (X360 sub_8267FEF0 / PC sub_6F25B0) sets loader.enabled = (flag == 0). PC's sub_6E94E0
    // hard-wires 1, which leaves LoadRulesOnDemand books (CombatFX Rules) in the deferred queue. So:
    // enable, prep, store the console's 0.
    {
        uint32_t ctx = *reinterpret_cast<uint32_t*>(EXE(0x00F0E82C));
        if (ctx && !IsBadWritePtr(reinterpret_cast<void*>(ctx + 40), 1))
            *reinterpret_cast<uint8_t*>(ctx + 40) = 1;
    }
    g_ourNewGame = true;    // tells the hook to leave DLCWorld alone for this one call
    __try { reinterpret_cast<PrepNewGameFn>(ADDR_SUB_6E94E0)(mgr); }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_ourNewGame = false; Log("[dlc] start: sub_6E94E0 threw"); return; }
    g_ourNewGame = false;
    mgr[0x21C] = 0;         // sub_82673028(mgr, 0): DLC start is not a "from main menu" new game
    Log("[dlc] start: prep done, mgr+0x21C=0 (console DLC path), loader enabled=1");

    Log("[dlc] start: transitioning to the new-game state (key %d)", NEW_GAME_STATE_KEY);
    __try { reinterpret_cast<TransitionFn>(ADDR_SUB_93D790)(sm, NEW_GAME_STATE_KEY); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] start: transition threw"); }
}

// sub_6E97D0 (main-menu state update) entry hook. Captures `this` every tick (StartDlcNewGameNow
// needs it) and can skip the update after a deferred start.
//
//   sub_6E97D0:  push ebx / push esi / push edi / mov edi, ecx      (53 56 57 8B F9, 5 bytes)
static uintptr_t g_ret6E97D5 = EXE(0x006E97D5);
void* g_menuStateLive = nullptr;
volatile LONG g_startAtTick = 0;   // deferred DLC start, so the exit animation is visible first
// Set once the deferred start has run: the transition destroys the main-menu state, so
// sub_6E97D0's body must not run afterwards (it would read mgr[440] = NULL, AV at 0x6E9821).
volatile LONG g_skipMenuUpdate = 0;

// Exception filter that logs the faulting instruction, registers and stack, then handles.
// A silent __except leaves the engine half-finished and crashes later somewhere unrelated.
static LONG LogSehAndHandle(EXCEPTION_POINTERS* ep, const char* what) {
    __try {
        if (ep && ep->ExceptionRecord) {
            const EXCEPTION_RECORD* r = ep->ExceptionRecord;
            const CONTEXT* c = ep->ContextRecord;
            Log("[dlc] SEH: %s -- code %08X at %08X%s", what, r->ExceptionCode,
                reinterpret_cast<uint32_t>(r->ExceptionAddress),
                (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
                    ? "" : "");
            if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
                Log("[dlc] SEH:   tried to %s %08X",
                    r->ExceptionInformation[0] == 0 ? "READ" :
                    r->ExceptionInformation[0] == 1 ? "WRITE" : "EXECUTE",
                    static_cast<uint32_t>(r->ExceptionInformation[1]));
            if (c) {
                Log("[dlc] SEH:   eip=%08X esp=%08X ebp=%08X eax=%08X ecx=%08X edx=%08X "
                    "ebx=%08X esi=%08X edi=%08X", c->Eip, c->Esp, c->Ebp, c->Eax, c->Ecx, c->Edx,
                    c->Ebx, c->Esi, c->Edi);
                const uint32_t* sp = reinterpret_cast<const uint32_t*>(c->Esp);
                if (sp && !IsBadReadPtr(sp, 40))
                    Log("[dlc] SEH:   stack: %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X",
                        sp[0], sp[1], sp[2], sp[3], sp[4], sp[5], sp[6], sp[7], sp[8], sp[9]);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    return EXCEPTION_EXECUTE_HANDLER;
}

static void EpilogueLabelTick();
extern "C" void __cdecl MenuStateProbe(void* state) {
    g_menuStateLive = state;
    __try {
        g_pregameSm  = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(state) + 4);
        g_pregameMgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(state) + 0x0C);
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    SaveLoadEnsureLoaded();
    if (PendingWorldTick(state)) {                   // a new game is waiting for its world
        InterlockedExchange(&g_skipMenuUpdate, 1);
        return;
    }
    EpilogueLabelTick();                             // late "Extras" text on the Epilogue row -> "Epilogue"
    AlertPadTick();                                  // Elika button -> Load game (no event is raised for it)
    AlertFocusTick();                                // clear the alert page's remembered button
    AlertExitTick(state);                           // alert answer -> menu exit animation -> choice
    LONG loadDue = g_loadAtTick;
    if (loadDue && static_cast<LONG>(GetTickCount()) - loadDue >= 0) {
        InterlockedExchange(&g_loadAtTick, 0);
        void* sm = nullptr;
        __try { sm = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(state) + 4); }
        __except (EXCEPTION_EXECUTE_HANDLER) { sm = nullptr; }
        if (sm) {
            SaveLoadSetContext(1);
            // X360 Bonus Content accept 3 mounts the package before Load Game (sub_8264D070)
            g_epilogueLaunch = false;
            __try { MarkDlcWorldElement(); }
            __except (LogSehAndHandle(GetExceptionInformation(), "MarkDlcWorldElement")) { }
            Log("[dlc] alert: opening Load Game (key 8) for the Epilogue (state=%p sm=%p)", state, sm);
            InterlockedExchange(&g_skipMenuUpdate, 1);   // the main-menu state is torn down
            __try { reinterpret_cast<TransitionFn>(ADDR_SUB_93D790)(sm, 8); }
            __except (LogSehAndHandle(GetExceptionInformation(), "alert Load Game transition sub_93D790(sm, 8)")) {
                Log("[dlc] alert: Load Game transition threw -- the menu is now HALF TORN DOWN; "
                    "expect a later crash in a UI destructor");
            }
            return;
        }
    }
    // Back on the main menu with no Epilogue load pending: the package is not mounted on console here,
    // so the lists show base-game saves. An Epilogue New Game in flight keeps it until the session
    // starts (key 4 -> -1).
    if (!g_loadAtTick && !g_startAtTick && !g_epilogueLaunch) SaveLoadSetContext(0);
    LONG due = g_startAtTick;
    // deferred unlatch; the world restore happens in Sub6E94E0Entry, not on a timer
    if (due && static_cast<LONG>(GetTickCount()) - due >= 0) {
        InterlockedExchange(&g_startAtTick, 0);
        Log("[dlc] alert: deferred start firing now (state=%p)", state);
        InterlockedExchange(&g_skipMenuUpdate, 1);   // consumed by the trampoline
        // X360 mounts the package before the DLC start, so its loading screen (sub_8265F710 /
        // sub_826775F8) shows PreviewGeneric + the package name; saveload mirrors "mounted" as context 1
        SaveLoadSetContext(1);
        __try { StartDlcNewGameNow(state); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert: deferred start threw"); }
        return;
    }
    static int s_logged = 0;
    static uint32_t s_lastCode = 0xFFFFFFFF, s_lastGate = 0xFFFFFFFF;
    __try {
        uint8_t* st  = reinterpret_cast<uint8_t*>(state);
        uint8_t* mgr = *reinterpret_cast<uint8_t**>(st + 0x0C);
        if (!mgr) return;
        uint8_t* h   = *reinterpret_cast<uint8_t**>(mgr + 0x1B8);
        uint32_t code = h ? *reinterpret_cast<uint32_t*>(h + 0x9C) : 0xFFFFFFFF;
        uint32_t gate = (h ? h[154] : 0xFF) | (*reinterpret_cast<uint32_t*>(mgr + 272) ? 0x100 : 0);
        if ((code == s_lastCode && gate == s_lastGate) || s_logged > 60) return;
        s_lastCode = code; s_lastGate = gate; ++s_logged;
        Log("[dlc] 6E97D0: state=%p mgr=%p h=%p code=%08X h+154=%u mgr+272=%u mgr+546=%u -> %s",
            state, mgr, h, code, h ? h[154] : 0xFF,
            *reinterpret_cast<uint32_t*>(mgr + 272), mgr[546],
            (h && h[154] && !*reinterpret_cast<uint32_t*>(mgr + 272)) ? "reads action code"
                                                                     : "SKIPS the action code");
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

__declspec(naked) void Sub6E97D0Entry() {
    __asm {
        pushad
        pushfd
        push ecx                    // `this` = the main-menu state object
        call MenuStateProbe
        add esp, 4
        popfd
        popad
        // the deferred start destroyed the state: return (__thiscall, no stack arguments)
        cmp dword ptr [g_skipMenuUpdate], 0
        jnz skip_body
        // displaced bytes
        push ebx
        push esi
        push edi
        mov edi, ecx
        jmp [g_ret6E97D5]
    skip_body:
        mov dword ptr [g_skipMenuUpdate], 0
        xor eax, eax
        ret
    }
}

static void PatchMenuStateProbe() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_SUB_6E97D0);
    // verify the five bytes before patching
    static const uint8_t expect[5] = { 0x53, 0x56, 0x57, 0x8B, 0xF9 };
    if (memcmp(at, expect, 5) != 0) {
        Log("[dlc] 6E97D0: prologue mismatch (%02X %02X %02X %02X %02X) -- NOT patching",
            at[0], at[1], at[2], at[3], at[4]);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) { Log("[dlc] 6E97D0: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub6E97D0Entry) - (ADDR_SUB_6E97D0 + 5));
    VirtualProtect(at, 5, old, &old);
    Log("[dlc] 6E97D0: entry hook installed -> %p", &Sub6E97D0Entry);
}

// sub_6CC910 (Load Game state update) entry hook, same prologue as sub_6E97D0. While a key 9
// transition is held for a world switch the screen does nothing; the load resumes once the save's
// world is current.
static const uintptr_t ADDR_SUB_6CC910 = EXE(0x006CC910);
static uintptr_t g_ret6CC915 = EXE(0x006CC915);
volatile LONG g_skipLoadGameUpdate = 0;

extern "C" void __cdecl LoadGameStateProbe(void* state) {
    __try {
        g_pregameSm  = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(state) + 4);
        g_pregameMgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(state) + 0x0C);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (PendingWorldTick(state)) InterlockedExchange(&g_skipLoadGameUpdate, 1);
}

__declspec(naked) void Sub6CC910Entry() {
    __asm {
        pushad
        pushfd
        push ecx
        call LoadGameStateProbe
        add esp, 4
        popfd
        popad
        cmp dword ptr [g_skipLoadGameUpdate], 0
        jnz skip_body
        push ebx
        push esi
        push edi
        mov edi, ecx
        jmp [g_ret6CC915]
    skip_body:
        mov dword ptr [g_skipLoadGameUpdate], 0
        xor eax, eax
        ret
    }
}

static void PatchLoadGameProbe() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_SUB_6CC910);
    static const uint8_t expect[5] = { 0x53, 0x56, 0x57, 0x8B, 0xF9 };
    if (memcmp(at, expect, 5) != 0) {
        Log("[world] 6CC910: prologue mismatch (%02X %02X %02X %02X %02X) -- NOT patching",
            at[0], at[1], at[2], at[3], at[4]);
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) { Log("[world] 6CC910: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub6CC910Entry) - (ADDR_SUB_6CC910 + 5));
    VirtualProtect(at, 5, old, &old);
    Log("[world] 6CC910: Load Game entry hook installed -> %p", &Sub6CC910Entry);
}

// sub_6C5B30 (key 5 update, X360 sub_826432B0) entry hook: key 0x17's wait (see Leaving the
// Epilogue). PendingWorldTick resumes the exit once POP0WORLD is current.
static const uintptr_t ADDR_SUB_6C5B30 = EXE(0x006C5B30);
static uintptr_t g_ret6C5B36 = EXE(0x006C5B36);
volatile LONG g_skipLeaveUpdate = 0;

extern "C" void __cdecl LeaveSessionStateProbe(void* state) {
    __try {
        g_pregameSm  = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(state) + 4);
        g_pregameMgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(state) + 0x0C);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (PendingWorldTick(state)) InterlockedExchange(&g_skipLeaveUpdate, 1);
}

__declspec(naked) void Sub6C5B30Entry() {
    __asm {
        pushad
        pushfd
        push ecx
        call LeaveSessionStateProbe
        add esp, 4
        popfd
        popad
        cmp dword ptr [g_skipLeaveUpdate], 0
        jnz skip_body
        push esi                        // 56
        mov  esi, ecx                   // 8B F1
        mov  eax, [esi+0Ch]             // 8B 46 0C
        jmp  [g_ret6C5B36]
    skip_body:
        mov dword ptr [g_skipLeaveUpdate], 0
        ret
    }
}

static void PatchLeaveSessionProbe() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_SUB_6C5B30);
    static const uint8_t expect[6] = { 0x56, 0x8B, 0xF1, 0x8B, 0x46, 0x0C };
    if (memcmp(at, expect, 6) != 0) {
        Log("[world] 6C5B30: prologue mismatch -- NOT patching (Epilogue quit keeps DLCWorld current)");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) { Log("[world] 6C5B30: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub6C5B30Entry) - (ADDR_SUB_6C5B30 + 5));
    at[5] = 0x90;
    VirtualProtect(at, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Log("[world] 6C5B30: key 5 entry hook installed -> %p (X360 key 0x17 world switch)", &Sub6C5B30Entry);
}

// Load-save finish guard (sub_6E98F0, key 9 update). After LoadFromFile (mgr+546 == 1 &&
// sub_8DB630) it calls sub_6E9470, which reads sub_6C83E0()+332 unchecked (the current world's
// checkpoint component, 0xC3A56A2A; X360 sub_82672F18 is the same). With no current world: log and
// skip this tick; the update retries next tick.
static const uintptr_t ADDR_LOADSAVE_FINISH = EXE(0x006E99FF);   // 8B 4E 0C  E8 69 FA FF FF
static uintptr_t g_loadSaveFinishCall = EXE(0x006E9A07);
static uintptr_t g_loadSaveFinishSkip = EXE(0x006E9A11);

extern "C" bool __cdecl LoadSaveFinishReady() {
    uint32_t comp = 0;
    __try { comp = reinterpret_cast<uint32_t (__cdecl*)()>(EXE(0x006C83E0))(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { comp = 0; }
    static DWORD s_last = 0;
    static int   s_n = 0;
    DWORD now = GetTickCount();
    if (!comp && (s_n < 3 || now - s_last >= 2000)) {
        ++s_n; s_last = now;
        InterlockedExchange(&g_logFlushNow, 1);
        Log("[world] save loaded but the current world has no checkpoint component (sub_6C83E0 == 0) "
            "-- holding the load-save state instead of faulting in sub_6E9470; current=%08x",
            CurrentWorldUid());
        WorldReady(CurrentWorldUid(), true);
        InterlockedExchange(&g_logFlushNow, 0);
    } else if (comp && s_n) {
        Log("[world] checkpoint component present again (%08x) -- load-save state continues", comp);
        s_n = 0;
    }
    return comp != 0;
}

static const uintptr_t kExe6E9470 = EXE(0x006E9470);
__declspec(naked) void LoadSaveFinishStub() {
    __asm {
        pushad
        pushfd
        call LoadSaveFinishReady
        test al, al
        jz   not_ready
        popfd
        popad
        mov  ecx, [esi+0Ch]           // displaced
        mov  eax, kExe6E9470
        call eax                      // sub_6E9470(mgr)
        jmp  [g_loadSaveFinishCall]   // -> push 0Bh / sub_93D790
    not_ready:
        popfd
        popad
        jmp  [g_loadSaveFinishSkip]   // function epilogue, as the engine's own not-yet branch
    }
}

static void PatchLoadSaveFinishGuard() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_LOADSAVE_FINISH);
    static const uint8_t expect[8] = { 0x8B, 0x4E, 0x0C, 0xE8, 0x69, 0xFA, 0xFF, 0xFF };
    if (memcmp(at, expect, 8) != 0) {
        Log("[world] 6E99FF: bytes mismatch -- load-save finish guard NOT installed");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 8, PAGE_EXECUTE_READWRITE, &old)) { Log("[world] 6E99FF: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&LoadSaveFinishStub) - (ADDR_LOADSAVE_FINISH + 5));
    at[5] = 0x90; at[6] = 0x90; at[7] = 0x90;
    VirtualProtect(at, 8, old, &old);
    Log("[world] 6E99FF: load-save finish guard installed -> %p", &LoadSaveFinishStub);
}

// main-menu state object, captured every tick

extern "C" void __cdecl MenuUpdateProbe(void* state, uint32_t code) {
    static uint32_t s_last = 0xFFFFFFFF;
    static int      s_count = 0;
    if (code == s_last || s_count > 40) return;
    s_last = code; ++s_count;
    __try {
        uint8_t* st  = reinterpret_cast<uint8_t*>(state);
        uint8_t* mgr = *reinterpret_cast<uint8_t**>(st + 0x0C);
        uint8_t* h   = mgr ? *reinterpret_cast<uint8_t**>(mgr + 0x1B8) : nullptr;
        Log("[dlc] menuupdate: code=%u state=%p mgr=%p handler=%p h+154=%u mgr+272=%u mgr+546=%u",
            code, state, mgr, h,
            h   ? h[154] : 0xFF,
            mgr ? *reinterpret_cast<uint32_t*>(mgr + 272) : 0xFFFFFFFF,
            mgr ? mgr[546] : 0xFF);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] menuupdate: probe faulted"); }
}

__declspec(naked) void MainMenuUpdateHook() {
    __asm {
        pushad
        push eax                        // the action code
        push edi                        // the main-menu state object
        call MenuUpdateProbe
        add esp, 8
        popad

        cmp eax, 4
        jne original_case3
        // consume action code 4 and go to the DLC state (key 20)
        mov ecx, [edi+0x0C]                 // mgr
        test ecx, ecx
        jz do_transition
        mov ecx, [ecx+0x1B8]                // handler
        test ecx, ecx
        jz do_transition
        // Consume with a sentinel, never 0: 0 with mgr[0x222] set is the retail New Game path
        // (sub_6E94E0 + key 11 at 0x6E9853). 0x7F hits no case, so the menu idles under the alert.
        mov dword ptr [ecx+0x9C], ACTION_CODE_NONE   // never 0: see the macro's comment
    do_transition:
        // EnterDlcState already transitions; a second sub_93D790(sm, 20) would exit and re-enter our
        // state (prev = current; current = lookup; prev->exit; new->enter) and lose the page.
        push edi
        call StartDlcNewGame                // Epilogue -> straight into a new DLC-world game
        add esp, 4
        pop edi
        pop esi
        pop ebx
        ret

    original_case3:
        cmp eax, 3
        jnz not_case3
        mov ecx, [edi+4]
        push 0x0A
        mov eax, ADDR_SUB_93D790
        call eax
        pop edi
        pop esi
        pop ebx
        ret

    not_case3:
        jmp [g_resume6E97D0]                // jumps to 0x6E9895 (attract mode check / default)
    }
}

// Diagnostic: main-menu item structure. sub_6CC200 reads the focused item from [this+0x50] and its
// index from the word at item+0xB8. Logs the controller and focused item on focus change.
static const uintptr_t ADDR_SUB_6CC200 = EXE(0x006CC200);
static const uintptr_t ADDR_SUB_6CC200_RESUME = EXE(0x006CC205);  // past `push ebx; mov ebx,[esp+8]`
static uintptr_t g_resume6CC200 = ADDR_SUB_6CC200_RESUME;
static void* g_lastFocusedItem = nullptr;

// the list widget, so a poller can watch selection (sub_6CC200 runs only on activation)
static void* volatile g_menuWidget = nullptr;

extern "C" void __cdecl LogMenuInput(void* self) {
    if (!self || IsBadReadPtr(self, 0x60)) return;
    uint8_t* s = reinterpret_cast<uint8_t*>(self);
    void* item = *reinterpret_cast<void**>(s + 0x50);
    g_menuWidget = item;
    if (item == g_lastFocusedItem) return;
    g_lastFocusedItem = item;

    const uint32_t* w = reinterpret_cast<const uint32_t*>(s);
    Log("[dlc] menu ctrl=%p focused item=%p", self, item);
    for (int k = 0; k < 0x60; k += 16) {
        Log("[dlc]    ctrl+%02x: %08x %08x %08x %08x", k, w[k/4], w[k/4+1], w[k/4+2], w[k/4+3]);
    }
    if (item && !IsBadReadPtr(item, 0xC8)) {
        const uint32_t* iw = reinterpret_cast<const uint32_t*>(item);
        int16_t idx = *reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(item) + 0xB8);
        Log("[dlc]    item index=%d", idx);
        for (int k = 0; k < 0xC8; k += 16) {
            Log("[dlc]    item+%02x: %08x %08x %08x %08x", k, iw[k/4], iw[k/4+1], iw[k/4+2], iw[k/4+3]);
        }
    }
}

__declspec(naked) void MenuInputHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call LogMenuInput
        add esp, 4
        popfd
        popad
        push ebx                    // the original five prologue bytes
        mov ebx, [esp+8]
        jmp [g_resume6CC200]
    }
}

// Diagnostic: selection (+0xB8) and entry count. The entry list is a vector on the widget:
//     begin = [widget+0x80], end = [widget+0x84], stride 84 -> count = (end - begin) / 84
// ([widget+0x88] = capacity end, sub_59FB30 = count). sub_C26FA0 treats a non-zero byte at
// entry+0x44 as not selectable.
static const uint32_t MENU_ENTRY_STRIDE = 84;
static bool g_dumpEntries = false;

static void DumpMenuEntries(void* w) {
    uint8_t* b = reinterpret_cast<uint8_t*>(w);
    uint8_t* begin = *reinterpret_cast<uint8_t**>(b + 0x80);
    uint8_t* end   = *reinterpret_cast<uint8_t**>(b + 0x84);
    uint8_t* cap   = *reinterpret_cast<uint8_t**>(b + 0x88);
    if (!begin || !end || IsBadReadPtr(begin, static_cast<UINT>(end - begin))) return;
    uint32_t count = static_cast<uint32_t>((end - begin) / MENU_ENTRY_STRIDE);
    Log("[dlc] menu entries: begin=%p end=%p cap=%p count=%u capacity=%u",
        begin, end, cap, count, static_cast<uint32_t>((cap - begin) / MENU_ENTRY_STRIDE));
    // each entry embeds an MSVC wstring; report every 4-aligned offset that reads as a label
    for (uint32_t i = 0; i < count && i < 8; ++i) {
        uint8_t* e = begin + i * MENU_ENTRY_STRIDE;
        Log("[dlc]   entry[%u] @%p  disabled(+44)=%u", i, e, e[0x44]);
        for (uint32_t off = 0; off + 8 <= MENU_ENTRY_STRIDE; off += 4) {
            uint32_t len = *reinterpret_cast<uint32_t*>(e + off + 0x10);
            uint32_t cap = *reinterpret_cast<uint32_t*>(e + off + 0x14);
            if (len == 0 || len > 200 || cap < len || cap > 4096) continue;
            const wchar_t* s = (cap <= 7) ? reinterpret_cast<const wchar_t*>(e + off)
                                          : *reinterpret_cast<const wchar_t**>(e + off);
            if (!s || IsBadReadPtr(s, (len + 1) * 2)) continue;
            char buf[256];
            uint32_t n = 0;
            for (; n < len && n < sizeof(buf) - 1; ++n) {
                wchar_t c = s[n];
                buf[n] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
            }
            buf[n] = 0;
            if (n && s[len] == 0) {
                Log("[dlc]     wstring @+%02x len=%u cap=%u %s -> \"%s\"",
                    off, len, cap, (cap <= 7) ? "inline" : "heap", buf);
            }
        }
        const uint32_t* w32 = reinterpret_cast<const uint32_t*>(e);
        for (uint32_t k = 0; k < MENU_ENTRY_STRIDE; k += 16) {
            uint32_t n = (MENU_ENTRY_STRIDE - k) / 4;
            if (n >= 4) Log("[dlc]     +%02x: %08x %08x %08x %08x", k, w32[k/4], w32[k/4+1], w32[k/4+2], w32[k/4+3]);
            else if (n == 3) Log("[dlc]     +%02x: %08x %08x %08x", k, w32[k/4], w32[k/4+1], w32[k/4+2]);
            else if (n == 2) Log("[dlc]     +%02x: %08x %08x", k, w32[k/4], w32[k/4+1]);
            else if (n == 1) Log("[dlc]     +%02x: %08x", k, w32[k/4]);
        }
    }
}

// Old approach: insert the entry after the build by cloning. Off (g_insertItem); the entry is added
// during the build instead (AddEpilogueThenQuit). Entry layout: MSVC wstring at +0x04 (16-byte
// union, inline while capacity <= 7), length +0x14, capacity +0x18, not-selectable byte +0x44.
static bool g_insertItem = false;
static bool g_itemInserted = false;

static const wchar_t* const BONUS_LABEL = L"Epilogue";

// the engine's wstring: buffer union at +0x04 (inline while capacity < 8), length +0x14,
// capacity +0x18
struct EngineWString {
    uint32_t header;        // +0x00
    const wchar_t* ptr;     // +0x04  (start of the 16-byte union)
    uint32_t pad[3];        // +0x08..+0x13
    uint32_t length;        // +0x14
    uint32_t capacity;      // +0x18
};

// sub_C2D030 = the list's AddItem: assigns a temp wstring (sub_6AC4F0, std::wstring::assign),
// push_backs it into the vector at list+0x7C, and sub_C270D0 creates the last entry's visual object
// (entry+0x4C)
typedef int (__thiscall* AddItemFn)(void* list, const EngineWString* src, int a2);
static const uintptr_t ADDR_SUB_C2D030 = EXE(0x00C2D030);

static void InsertBonusContentEntry(void* w) {
    uint8_t* b = reinterpret_cast<uint8_t*>(w);
    uint8_t* begin = *reinterpret_cast<uint8_t**>(b + 0x80);
    uint8_t* end   = *reinterpret_cast<uint8_t**>(b + 0x84);
    uint8_t* cap   = *reinterpret_cast<uint8_t**>(b + 0x88);
    if (!begin || !end || !cap) return;
    uint32_t count    = static_cast<uint32_t>((end - begin) / MENU_ENTRY_STRIDE);
    uint32_t capacity = static_cast<uint32_t>((cap - begin) / MENU_ENTRY_STRIDE);
    if (count != 5) return;                       // not the main menu, or already done
    if (capacity < 6) {
        Log("[dlc] menu insert: capacity %u < 6, cannot append in place", capacity);
        g_itemInserted = true;                     // don't retry forever
        return;
    }

    // sub_6AC4F0 only reads the source, so a static literal works; capacity >= 8 = pointer form
    uint32_t labelLen = 0;
    while (BONUS_LABEL[labelLen]) ++labelLen;
    EngineWString src = {};
    src.ptr = BONUS_LABEL;
    src.length = labelLen;
    src.capacity = 15;

    reinterpret_cast<AddItemFn>(ADDR_SUB_C2D030)(w, &src, 0);

    uint8_t* newEnd = *reinterpret_cast<uint8_t**>(b + 0x84);
    uint32_t newCount = static_cast<uint32_t>((newEnd - begin) / MENU_ENTRY_STRIDE);
    if (newCount != 6) {
        Log("[dlc] menu insert: AddItem did not append (count still %u)", newCount);
        g_itemInserted = true;
        return;
    }

    // swap the last two entries' data, leaving each visual with the slot it was built for
    uint8_t* e4 = begin + 4 * MENU_ENTRY_STRIDE;
    uint8_t* e5 = begin + 5 * MENU_ENTRY_STRIDE;
    uint8_t tmp[MENU_ENTRY_STRIDE];
    memcpy(tmp, e4, MENU_ENTRY_STRIDE);
    memcpy(e4, e5, MENU_ENTRY_STRIDE);
    memcpy(e5, tmp, MENU_ENTRY_STRIDE);
    uint32_t vis4 = *reinterpret_cast<uint32_t*>(e4 + 0x4C);
    *reinterpret_cast<uint32_t*>(e4 + 0x4C) = *reinterpret_cast<uint32_t*>(e5 + 0x4C);
    *reinterpret_cast<uint32_t*>(e5 + 0x4C) = vis4;

    e4[0x44] = 0;                                  // selectable

    // index 4 Bonus Content, 5 Quit
    g_jumpTable[4] = reinterpret_cast<uintptr_t>(&MenuCase5_BonusContent);
    g_jumpTable[5] = EXE(0x006CC2BE);                   // the original Quit case

    g_itemInserted = true;
    Log("[dlc] menu insert: added \"%S\" via AddItem, swapped to index 4 (count now 6)", BONUS_LABEL);
}

// Diagnostic: binding chain of a handler. sub_ABF790 walks handler+0x0C -> {object, refcount,
// flags, uid} -> descriptor; page name at descriptor+0x0C, page id at descriptor+0x70.
static void DumpHandlerBinding(const char* tag, void* h) {
    if (!h || IsBadReadPtr(h, 0x30)) { Log("[dlc] chain %-7s: handler unusable (%p)", tag, h); return; }
    uint8_t* hb = reinterpret_cast<uint8_t*>(h);
    uint8_t* holder = *reinterpret_cast<uint8_t**>(hb + 0x0C);
    Log("[dlc] chain %-7s: handler=%p  +0x0C=%p  +0x10=%p  +0x14=%p  +0x50=%p", tag, h, holder,
        *reinterpret_cast<void**>(hb + 0x10), *reinterpret_cast<void**>(hb + 0x14),
        *reinterpret_cast<void**>(hb + 0x50));
    if (!holder || IsBadReadPtr(holder, 16)) { Log("[dlc] chain %-7s:   holder unreadable", tag); return; }
    uint32_t rc = *reinterpret_cast<uint32_t*>(holder + 4);
    uint32_t fl = *reinterpret_cast<uint32_t*>(holder + 8);
    uint32_t uid = *reinterpret_cast<uint32_t*>(holder + 12);
    uint8_t* desc = (fl & 0x10000000) ? *reinterpret_cast<uint8_t**>(holder) : nullptr;
    Log("[dlc] chain %-7s:   holder{obj=%p rc=%u flags=%08x uid=%08x} desc=%p",
        tag, *reinterpret_cast<void**>(holder), rc, fl, uid, desc);
    if (!desc || IsBadReadPtr(desc, 0x74)) return;
    const char* nm = *reinterpret_cast<const char* const*>(desc + 0x0C);
    const char* dn = nullptr;
    uintptr_t dvt = *reinterpret_cast<uintptr_t*>(desc);
    if (dvt >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(dvt), 0x18)) {
        typedef uintptr_t(__thiscall* GetDescFn)(void*);
        GetDescFn g = reinterpret_cast<GetDescFn>(*reinterpret_cast<uintptr_t*>(dvt + 20));
        __try { dn = DescriptorName(g(desc)); } __except (EXCEPTION_EXECUTE_HANDLER) { dn = nullptr; }
    }
    Log("[dlc] chain %-7s:   desc class=%s pageName=\"%s\" pageId=%08x", tag,
        dn ? dn : "<unknown>",
        (nm && !IsBadReadPtr(nm, 1)) ? nm : "<null>",
        *reinterpret_cast<uint32_t*>(desc + 0x70));
}

// Diagnostic: the handler object (168 bytes), then the listeners of its four event DArrays
// ({ptr, packed}, count in the low 14 bits; listener slot 9 (+0x24) is the callback)
static void DumpHandlerEvents(const char* tag, void* h) {
    if (!h || IsBadReadPtr(h, 0xA8)) return;
    uint8_t* hb = reinterpret_cast<uint8_t*>(h);
    for (uint32_t off = 0x38; off <= 0x50; off += 8) {
        uint32_t* arr = *reinterpret_cast<uint32_t**>(hb + off);
        uint32_t packed = *reinterpret_cast<uint32_t*>(hb + off + 4);
        uint32_t n = packed & 0x3FFF;
        Log("[dlc] events %-8s +%02x: ptr=%p count=%u", tag, off, arr, n);
        if (!arr || n > 16 || IsBadReadPtr(arr, n * 4)) continue;
        for (uint32_t i = 0; i < n; ++i) {
            uint8_t* ls = reinterpret_cast<uint8_t*>(arr[i]);
            if (!ls || IsBadReadPtr(ls, 0x20)) continue;
            void** lvt = *reinterpret_cast<void***>(ls);
            void* cb = (lvt && !IsBadReadPtr(lvt, 0x2C)) ? lvt[9] : nullptr;
            Log("[dlc] events %-8s     [%u] obj=%p vtable=%p slot9=%p  +04=%08x +08=%08x +0C=%08x",
                tag, i, ls, lvt, cb,
                *reinterpret_cast<uint32_t*>(ls + 4),
                *reinterpret_cast<uint32_t*>(ls + 8),
                *reinterpret_cast<uint32_t*>(ls + 0x0C));
        }
    }
}

static void DumpHandlerRaw(const char* tag, void* h) {
    if (!h || IsBadReadPtr(h, 0xA8)) { Log("[dlc] raw %-8s: unusable", tag); return; }
    const uint32_t* w = reinterpret_cast<const uint32_t*>(h);
    for (int k = 0; k < 0xA8; k += 16) {
        Log("[dlc] raw %-8s +%02x: %08x %08x %08x %08x", tag, k,
            w[k / 4], w[k / 4 + 1], w[k / 4 + 2], w[k / 4 + 3]);
    }
}

// Bonus Content list populate. PS3 fills it in FUN_0050D218, a method of a page class (ctor
// FUN_004F4600, vtable 0x012F1398) that PC lacks; PC's DLC Init slot is the bare default sub_ABF790.
// OptionsMenuHandler::Init (0x6A87E0) shows the missing tail: sub_C2D430(root, <elementHash>), then
// a cast via vtable[2](obj, &dword_FA08A4). The DLC element hash is unknown, so the page's children
// are cast-tested; the one that casts is the list.
static const uintptr_t ADDR_SUB_ABF2A0   = EXE(0x00ABF2A0);   // GetChildElement(container, n)
static const uintptr_t ADDR_DWORD_FA08A4 = EXE(0x00FA08A4);   // the list widget's runtime type token
static const uintptr_t ADDR_SUB_C2CBE0   = EXE(0x00C2CBE0);   // list clear

typedef void* (__cdecl*    GetChildFn)(void* container, int index);   // sub_ABF2A0
typedef void* (__thiscall* CastToFn)(void* obj, const void* typeToken);
typedef void  (__thiscall* ListClearFn)(void* list);

static void* FindDlcListWidget(uint8_t* hb) {
    // the root is the page the activator brought up, not a handler field
    (void)hb;
    // prefer the page's bound root (page+0x14), else the last activation
    void* root = nullptr;
    if (g_dlcPage && !IsBadReadPtr(g_dlcPage, 0x18))
        root = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(g_dlcPage) + 0x14);
    if (!root) root = g_activatedPage;
    Log("[dlc] populate: page root = %p (page+0x14=%p, activator=%p)", root,
        (g_dlcPage && !IsBadReadPtr(g_dlcPage, 0x18))
            ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(g_dlcPage) + 0x14) : nullptr,
        g_activatedPage);
    Log("[dlc] populate: movie root (handler+0x14) = %p", root);
    if (!root || IsBadReadPtr(root, 4)) return nullptr;

    for (uint32_t i = 0; i < 32; ++i) {
        void* elem = nullptr;
        __try {
            elem = reinterpret_cast<GetChildFn>(ADDR_SUB_ABF2A0)(root, static_cast<int>(i));
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] populate: child[%u] threw", i); break; }
        if (!elem || IsBadReadPtr(elem, 0x10)) continue;
        void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(elem) + 0x0C);
        if (!obj || IsBadReadPtr(obj, 4)) continue;
        void** ovt = *reinterpret_cast<void***>(obj);
        if (!ovt || IsBadReadPtr(ovt, 0x0C)) continue;
        void* asList = nullptr;
        __try {
            asList = reinterpret_cast<CastToFn>(ovt[2])(
                obj, reinterpret_cast<const void*>(ADDR_DWORD_FA08A4));
        } __except (EXCEPTION_EXECUTE_HANDLER) { asList = nullptr; }
        Log("[dlc] populate:   child[%u] elem=%p obj=%p cast=%p", i, elem, obj, asList);
        if (asList) {
            // Bit 0 of element+0x20 is the enabled/visible flag. Every page build sets it on the list's
            // element, e.g. sub_700ED0 (a slider page's slot-24 build):
            //     v8 = sub_C2D430(page[20], <hash>);
            //     *(BYTE*)(v8 + 32) |= 1u;
            //     v9 = *(DWORD*)(v8 + 12);
            //     page[80] = v9->vtable[2](v9, &dword_FA08A4);
            // The main menu's build sub_6D93D0 does the same, and sub_6CC200 tests it. PC's DLC page build
            // (the generic sub_ABF790) does none of this per-screen binding.
            uint8_t* ee = reinterpret_cast<uint8_t*>(elem);
            if (!IsBadReadPtr(ee, 0x21)) {
                uint8_t before = ee[0x20];
                ee[0x20] = static_cast<uint8_t>(before | 1);
                Log("[dlc] populate:   elem+0x20 enable bit: %02x -> %02x", before, ee[0x20]);
            }
            g_dlcList = asList;
            return asList;
        }
    }

    Log("[dlc] populate: no child of the page answered the list cast");
    return nullptr;
}

static void AddListRow(void* list, const wchar_t* text, uintptr_t payload, const char* what) {
    uint32_t n = 0;
    while (text[n]) ++n;
    EngineWString src = {};
    src.ptr = text;
    src.length = n;
    src.capacity = 15;                             // >= 8 selects the pointer form of the union
    int row = -1;
    __try {
        row = reinterpret_cast<AddItemFn>(ADDR_SUB_C2D030)(list, &src, static_cast<int>(payload));
    } __except (EXCEPTION_EXECUTE_HANDLER) { row = -1; }
    Log("[dlc] populate:   %s -> row %d (payload %08x)", what, row, payload);
}

static void PopulateDlcList(void* handler) {
    uint8_t* hb = reinterpret_cast<uint8_t*>(handler);
    void* list = FindDlcListWidget(hb);
    if (!list) { Log("[dlc] populate: no list widget found -- nothing to fill"); return; }

    __try { reinterpret_cast<ListClearFn>(ADDR_SUB_C2CBE0)(list); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] populate: clear threw"); return; }

    // Rows come from the DLC ContentPackage's elements (pkg+0x18, count pkg+0x1C low 14 bits). PS3 goes
    // through FUN_004E5F70 -> FUN_004DD348 (mutex + class filter); walking the array is equivalent.
    uint32_t added = 0;
    uintptr_t cm = *reinterpret_cast<uintptr_t*>(ADDR_DWORD_F38664);
    if (cm >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(reinterpret_cast<void*>(cm), 0x18)) {
        uintptr_t* entries = *reinterpret_cast<uintptr_t**>(cm + 8);
        uint32_t count = *reinterpret_cast<uint32_t*>(cm + 0xC) & 0x3FFF;
        if (entries && count <= 4096 && !IsBadReadPtr(entries, count * 4)) {
            for (uint32_t i = 0; i < count; ++i) {
                uintptr_t entry = entries[i];
                if (entry < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(entry), 16)) continue;
                uintptr_t pkg = *reinterpret_cast<uintptr_t*>(entry);
                if (pkg < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(pkg), 0x28)) continue;
                const char* pkgName = *reinterpret_cast<const char* const*>(pkg + 0x10);
                if (reinterpret_cast<uintptr_t>(pkgName) < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(pkgName, 1)) continue;
                if (strcmp(pkgName, "PC_DLCWorld") != 0) continue;          // only the DLCWorld package
                uintptr_t* elems = *reinterpret_cast<uintptr_t**>(pkg + 0x18);
                uint32_t ecount = *reinterpret_cast<uint32_t*>(pkg + 0x1C) & 0x3FFF;
                Log("[dlc] populate: package \"%s\" elements=%p count=%u", pkgName, elems, ecount);
                if (!elems || ecount > 512 || IsBadReadPtr(elems, ecount * 4)) continue;
                for (uint32_t j = 0; j < ecount; ++j) {
                    if (elems[j] < MIN_PLAUSIBLE_POINTER) continue;
                    AddListRow(list, BONUS_LABEL, elems[j], "content element");
                    ++added;
                    break; // exactly 1 row for Epilogue
                }
                break;
            }
        }
    }

    Log("[dlc] populate: done, %u content row(s)  (h+0x54 event count = %08x)",
        added, *reinterpret_cast<uint32_t*>(hb + 0x54));
}

// Diagnostic: log every AddItem with its caller. sub_C2D030's `push -1` / `push <SEH>` are
// relocatable; resume at +7.
static const uintptr_t ADDR_SUB_C2D030_RESUME = EXE(0x00C2D037);
static uintptr_t g_resumeC2D030 = ADDR_SUB_C2D030_RESUME;

extern "C" void __cdecl LogAddItem(void* list, const EngineWString* src, uintptr_t ret) {
    char buf[128] = "<?>";
    if (src && !IsBadReadPtr(src, sizeof(EngineWString))) {
        const wchar_t* s = (src->capacity < 8) ? reinterpret_cast<const wchar_t*>(&src->ptr)
                                               : src->ptr;
        uint32_t n = 0;
        if (s && !IsBadReadPtr(s, 2)) {
            for (; n < src->length && n < sizeof(buf) - 1; ++n) {
                wchar_t c = s[n];
                buf[n] = (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
            }
            buf[n] = 0;
        }
    }
    Log("[dlc] AddItem list=%p caller=%08x label=\"%s\"", list, ret, buf);
}

static const uintptr_t kExeD0D948 = EXE(0x00D0D948);
__declspec(naked) void AddItemHook() {
    __asm {
        pushad
        pushfd
        // pushad (32) + pushfd (4) below the original esp
        mov eax, [esp+36]           // return address
        mov edx, [esp+40]           // arg_0 = source wstring
        push eax
        push edx
        push ecx                    // ecx = the list
        call LogAddItem
        add esp, 12
        popfd
        popad
        push 0FFFFFFFFh             // the two original prologue instructions
        push kExeD0D948
        jmp [g_resumeC2D030]
    }
}

// The Bonus Content menu entry, added during the main menu's build. sub_6D93D0 calls AddItem five
// times:
//     0x6D94BF "Start Game"  0x6D951B "Load Game"  0x6D9572 "Options"
//     0x6D95C9 "Extras"      0x6D9620 "Quit Game"
// Repointing the last call appends our entry right before Quit, so the engine lays out all six rows
// with their own visuals. The following `push 4; call sub_59FB60` finishes the Quit row, which is
// now index 5.
static const uintptr_t ADDR_MAINMENU_QUIT_CALL = EXE(0x006D9620);   // call sub_C2D030
static const uintptr_t ADDR_MAINMENU_PUSH4     = EXE(0x006D963B);   // push 4  (6A 04)

static const wchar_t kEpilogueLabel[] = L"Epilogue";
static EngineWString g_epilogueStr;
static uintptr_t g_addItemFn = ADDR_SUB_C2D030;

// Build the label as the engine does:
//     sub_526820(fmt, ...)   sprintf into a rotating scratch buffer (labels are literal ASCII)
//     sub_C3D540(dst, ascii) widen into the wstring AddItem takes (sub_C3D1E0 sizes it)
// then free the temporary with sub_964360 if it outgrew the inline form, as sub_6D93D0 does.
typedef void* (__cdecl* MakeWStringFn)(void* dst, const char* ascii);
typedef void  (__cdecl* FreeStrBufFn)(void* buf);
static const uintptr_t ADDR_SUB_C3D540 = EXE(0x00C3D540);
static const uintptr_t ADDR_SUB_964360 = EXE(0x00964360);
static const uintptr_t ADDR_SUB_79D560 = EXE(0x0079D560);

// Each AddItem is followed by
//     vis = sub_59FB60(index);  sub_79D560(vis, <asset pair>);
// which binds the row's two Flash elements from a per-row pair of globals:
//     0 Start Game  E655E4/E655E8      1 Load Game  E655EC/E655F0
//     2 Options     E655F4/E655F8      3 Extras     E655FC/E65600
//     4 Quit Game   E65A4C/E65A50
// An unbound row shows the template's "Option". Ours reuses the Extras pair (art names, shareable).
static const uintptr_t ADDR_SUB_59FB60      = EXE(0x0059FB60);
static const uintptr_t ADDR_ASSET_PAIR_EXTRAS_A = EXE(0x00E655FC);
static const uintptr_t ADDR_ASSET_PAIR_EXTRAS_B = EXE(0x00E65600);

typedef void* (__thiscall* GetRowVisualFn)(void* list, int index);
typedef void  (__cdecl*    BindRowFn)(void* visual, uint32_t a, uint32_t b);
typedef void* (__thiscall* GetElemFn)(void* obj, void* tag);          // vtable slot 2

// our clone of a localized-string object: vtable, +0x0C wstring buffer, +0x1C length, +0x20
// capacity, +0x24 key
static const size_t LOC_OBJECT_SIZE = 0x40;
static uint8_t g_epilogueLoc[LOC_OBJECT_SIZE];
static bool    g_epilogueLocReady = false;     // g_epilogueLoc holds a clone of Extras' loc object

// our row: list, index, and the loc key of the borrowed Extras label; EpilogueApplyLabel re-reads it
// every main-menu frame
static void*    g_epiList  = nullptr;
static int      g_epiIndex = -1;
static uint32_t g_epiKey   = 0;

static void EpilogueApplyLabel(bool atBuild);
extern "C" void __cdecl AddEpilogueItem(void* list, int arg4) {
    uint8_t temp[0x1C];
    memset(temp, 0, sizeof(temp));
    reinterpret_cast<MakeWStringFn>(ADDR_SUB_C3D540)(temp, "Epilogue");
    reinterpret_cast<AddItemFn>(ADDR_SUB_C2D030)(
        list, reinterpret_cast<const EngineWString*>(temp), arg4);
    uint32_t cap = *reinterpret_cast<uint32_t*>(temp + 0x18);
    void* buf = *reinterpret_cast<void**>(temp + 0x04);
    if (cap >= 8 && buf) reinterpret_cast<FreeStrBufFn>(ADDR_SUB_964360)(buf);

    // bind the row just appended (index = count - 1, read back)
    uint8_t* b = reinterpret_cast<uint8_t*>(list);
    uint8_t* begin = *reinterpret_cast<uint8_t**>(b + 0x80);
    uint8_t* end   = *reinterpret_cast<uint8_t**>(b + 0x84);
    if (!begin || !end) { Log("[dlc] Epilogue row: no entry vector"); return; }
    int index = static_cast<int>((end - begin) / MENU_ENTRY_STRIDE) - 1;
    void* vis = reinterpret_cast<GetRowVisualFn>(ADDR_SUB_59FB60)(list, index);
    Log("[dlc] Epilogue row: index=%d visual=%p", index, vis);
    if (!vis) return;
    reinterpret_cast<BindRowFn>(ADDR_SUB_79D560)(
        vis, *reinterpret_cast<uint32_t*>(ADDR_ASSET_PAIR_EXTRAS_A),
             *reinterpret_cast<uint32_t*>(ADDR_ASSET_PAIR_EXTRAS_B));

    // The pair's second value is a localized-string id: sub_79D560 -> sub_C3BC10 stores the shared loc
    // object (key at +0x24) in the row's text elements at +0x58, so the row reads "Extras" until
    // EpilogueApplyLabel repoints it.
    g_epiList = list; g_epiIndex = index;
    g_epiKey = *reinterpret_cast<uint32_t*>(ADDR_ASSET_PAIR_EXTRAS_B);
    EpilogueApplyLabel(true);
}

// Point every text element of our row at a clone of Extras' loc object carrying the DLC display
// name (DlcDisplayName: the ContentPackage's WorldDisplayName for the current language). Done every
// main-menu frame, re-walking the row: the elements bind through sub_4E94A0(id), which returns 0
// until the localization table is loaded, and the menu can rebind them later. The clone is
// read-only, owned by this DLL, and rebuilt when the display name changes.
static void EpilogueApplyLabel(bool atBuild) {
    if (!g_epiList || g_epiIndex < 0) return;
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(g_epiList);
        if (IsBadReadPtr(b, 0x88)) { g_epiList = nullptr; return; }
        uint8_t* begin = *reinterpret_cast<uint8_t**>(b + 0x80);
        uint8_t* end   = *reinterpret_cast<uint8_t**>(b + 0x84);
        if (!begin || !end || end < begin || static_cast<int>((end - begin) / MENU_ENTRY_STRIDE) <= g_epiIndex) return;
        void* vis = reinterpret_cast<GetRowVisualFn>(ADDR_SUB_59FB60)(g_epiList, g_epiIndex);
        if (!vis || IsBadReadPtr(vis, 16)) return;
        const wchar_t* text = DlcDisplayName();
        static const wchar_t* cloneText = nullptr;
        int replaced = 0, pending = 0;
        for (int ci = 0; ci <= 6; ++ci) {
            void* child = reinterpret_cast<GetChildFn>(ADDR_SUB_ABF2A0)(vis, ci);
            if (!child || IsBadReadPtr(child, 16)) continue;
            void* obj = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(child) + 12);
            if (!obj || IsBadReadPtr(obj, 4)) continue;
            void** vt = *reinterpret_cast<void***>(obj);
            if (!vt || IsBadReadPtr(vt, 12)) continue;
            void* elem = reinterpret_cast<GetElemFn>(vt[2])(obj, reinterpret_cast<void*>(EXE(0x00FA1344)));
            if (!elem || IsBadReadPtr(elem, 0x5C)) continue;
            void** slot = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(elem) + 0x58);
            void* locObj = *slot;
            if (!locObj) { ++pending; continue; }                      // not bound yet: next frame
            if (locObj == g_epilogueLoc && cloneText == text) continue; // already ours, current text
            if (IsBadReadPtr(locObj, LOC_OBJECT_SIZE)) continue;
            if (locObj != g_epilogueLoc &&
                *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(locObj) + 0x24) != g_epiKey) continue;
            if (!g_epilogueLocReady || cloneText != text) {
                if (locObj != g_epilogueLoc) memcpy(g_epilogueLoc, locObj, LOC_OBJECT_SIZE);
                uint32_t len = static_cast<uint32_t>(wcslen(text));
                *reinterpret_cast<const wchar_t**>(g_epilogueLoc + 0x0C) = text;
                *reinterpret_cast<uint32_t*>(g_epilogueLoc + 0x1C) = len;
                *reinterpret_cast<uint32_t*>(g_epilogueLoc + 0x20) = len < 15 ? 15 : len;  // >= 8: pointer form
                g_epilogueLocReady = true; cloneText = text;
            }
            *slot = g_epilogueLoc;
            // like the game's own setters (sub_C3BC10, sub_C449E0): mark the cached text layout stale, or a
            // row already laid out as "Extras" (late bind, localization not loaded at build) keeps it
            uint16_t* layout = reinterpret_cast<uint16_t*>(reinterpret_cast<uint8_t*>(elem) + 0x48);
            layout[0] = layout[1] = layout[2] = 0xFFFF;
            ++replaced;
        }
        if (atBuild || replaced)
            Log("[dlc] Epilogue row: %s relabelled %d text element(s) -> \"%S\"%s", atBuild ? "build:" : "late:",
                replaced, text, pending ? " (some not bound yet -- retried every menu frame)" : "");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int faults = 0;
        if (faults++ < 5) Log("[dlc] Epilogue row: relabel faulted (code %08X)", GetExceptionCode());
    }
}

static void EpilogueLabelTick() { EpilogueApplyLabel(false); }

// Replaces the Quit AddItem: add our entry (same list, same trailing argument), then tail-jump into
// the real AddItem for Quit. sub_C2D030 is `retn 8`, so the frame is intact for the jump.
__declspec(naked) void AddEpilogueThenQuit() {
    __asm {
        push ecx                        // save the list
        push dword ptr [esp+12]         // reuse the original call's second argument
        push ecx                        // list
        call AddEpilogueItem            // __cdecl(list, arg4)
        add esp, 8
        pop ecx                         // restore the list into ecx
        jmp [g_addItemFn]               // original Quit call, original arguments untouched
    }
}

static bool PatchMainMenuBuilder() {
    DWORD oldProtect;

    uint32_t n = 0;
    while (kEpilogueLabel[n]) ++n;
    g_epilogueStr.ptr = kEpilogueLabel;
    g_epilogueStr.length = n;
    g_epilogueStr.capacity = 15;        // >= 8 selects the pointer form; the source is only read

    uint8_t* call = reinterpret_cast<uint8_t*>(ADDR_MAINMENU_QUIT_CALL);
    if (call[0] != 0xE8) {
        Log("[dlc] main menu builder: expected a call at %08x, found %02x", ADDR_MAINMENU_QUIT_CALL, call[0]);
        return false;
    }
    int32_t curRel = *reinterpret_cast<int32_t*>(call + 1);
    if (static_cast<uintptr_t>(ADDR_MAINMENU_QUIT_CALL + 5 + curRel) != ADDR_SUB_C2D030) {
        Log("[dlc] main menu builder: call at %08x does not target AddItem", ADDR_MAINMENU_QUIT_CALL);
        return false;
    }
    if (!VirtualProtect(call, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AddEpilogueThenQuit)
                                       - (ADDR_MAINMENU_QUIT_CALL + 5));
    *reinterpret_cast<int32_t*>(call + 1) = rel;
    VirtualProtect(call, 5, oldProtect, &oldProtect);

    // `push 4` -> `push 5`: the row-finishing step must still target Quit
    uint8_t* push4 = reinterpret_cast<uint8_t*>(ADDR_MAINMENU_PUSH4);
    if (push4[0] == 0x6A && push4[1] == 0x04) {
        if (VirtualProtect(push4, 2, PAGE_EXECUTE_READWRITE, &oldProtect)) {
            push4[1] = 0x05;
            VirtualProtect(push4, 2, oldProtect, &oldProtect);
        }
    } else {
        Log("[dlc] main menu builder: unexpected push encoding %02x %02x", push4[0], push4[1]);
    }

    // Epilogue at index 4, Quit at 5
    g_jumpTable[4] = reinterpret_cast<uintptr_t>(&MenuCase5_BonusContent);
    g_jumpTable[5] = EXE(0x006CC2BE);        // the original Quit case

    Log("[dlc] main menu builder patched: \"%S\" will be added before Quit Game", kEpilogueLabel);
    return true;
}

// Diagnostic: page activations. sub_AB9BF0(this, a2, a3, pageName, a5, a6) finds the named page and
// activates it through sub_C3A7E0. (Its trailing (**dword_F95598 + 20)(P0, 4, name, ...) frees the
// temporary name.) Logs each activation with its caller.
static const uintptr_t ADDR_SUB_AB9BF0 = EXE(0x00AB9BF0);
static const uintptr_t ADDR_SUB_AB9BF0_RESUME = EXE(0x00AB9BF6);   // past push ecx/push ebx/mov ebx,[esp+14]
static uintptr_t g_resumeAB9BF0 = ADDR_SUB_AB9BF0_RESUME;

// Optional gate on the activation itself while a world transition is held (the new world's P_HUD
// replaces the loading page ~600 ms into the hold). sub_AB9BF0 activates through
// `sub_C3A7E0(page, a5, a6)` at 0xAB9C95; gating that call keeps sub_AB9BF0's tail, which frees the
// name. sub_C3A7E0 is __thiscall (ecx loaded and tested right before the pushes, retn 0Ch); the
// decompiler drops ecx. __fastcall(self, edx, ...) is the same ABI.
typedef void (__thiscall *PageShowFn)(void* self, void* page, int a5, int a6);
static const uintptr_t ADDR_PAGE_SHOW_FN  = EXE(0x00C3A7E0);
static const uintptr_t ADDR_PAGESHOW_CALL = EXE(0x00AB9C95);
static volatile LONG g_suppressPageShow = 0;
static bool g_suppressHudInHold = false;   // cfg DLC_SUPPRESS_HUD_IN_HOLD sets it (experiment, off)

extern "C" void __fastcall PageShowGate(void* self, void* /*edx*/, void* page, int a5, int a6) {
    if (InterlockedExchange(&g_suppressPageShow, 0)) {
        Log("[world] page activation SUPPRESSED while transition %u is held -- the loading screen "
            "stays up (no black frame)", g_pwt.key);
        return;
    }
    reinterpret_cast<PageShowFn>(ADDR_PAGE_SHOW_FN)(self, page, a5, a6);
}

static bool PatchPageShowGate() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_PAGESHOW_CALL);
    int32_t rel = 0;
    memcpy(&rel, p + 1, 4);
    if (p[0] != 0xE8 || ADDR_PAGESHOW_CALL + 5 + rel != ADDR_PAGE_SHOW_FN) {
        Log("[world] page-show gate: 0x%08X is not `call sub_C3A7E0` -- NOT installed",
            ADDR_PAGESHOW_CALL);
        return false;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const int32_t nrel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PageShowGate) -
                                              (ADDR_PAGESHOW_CALL + 5));
    memcpy(p + 1, &nrel, 4);
    VirtualProtect(p, 5, old, &old);
    Log("[world] page-show gate installed at 0x%08X", ADDR_PAGESHOW_CALL);
    return true;
}

extern "C" void __cdecl LogPageActivate(const char* name, uintptr_t ret) {
    char buf[64] = "<null>";
    if (name && !IsBadReadPtr(name, 1)) {
        int i = 0;
        for (; i < 63 && name[i]; ++i) buf[i] = name[i];
        buf[i] = 0;
    }
    Log("[dlc] page activate: \"%s\"  caller=%08x  (dlcState=%d)", buf, ret, g_dlcStateActive ? 1 : 0);
    // Decide per invocation and always write the flag, so a stale 1 never suppresses a later activation.
    // Suppressing P_HUD did not remove the black frame and fought our re-show, so it is off by default
    // (DLC_SUPPRESS_HUD_IN_HOLD).
    const bool hold = g_pwt.active && g_earlyLoadScreen;
    InterlockedExchange(&g_suppressPageShow,
                        (hold && g_suppressHudInHold && strcmp(buf, "P_HUD") == 0) ? 1 : 0);
    if (hold && strcmp(buf, "P_Loading") != 0)
        Log("[world] \"%s\" activated while transition %u is held (frame %u)", buf, g_pwt.key,
            ExecFrame());
}

__declspec(naked) void PageActivateHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        mov edx, [esp+48]           // arg_8 = the page name
        push eax
        push edx
        call LogPageActivate
        add esp, 8
        popfd
        popad
        push ecx                    // the six original prologue bytes
        push ebx
        mov ebx, [esp+0x14]
        jmp [g_resumeAB9BF0]
    }
}

// Diagnostic: menu Close. vtable[0x44] (0x6C1E90) is `jmp sub_ABD780`; report when it targets our
// handler.
static const uintptr_t ADDR_SUB_ABD780 = EXE(0x00ABD780);
static const uintptr_t ADDR_SUB_ABD780_RESUME = EXE(0x00ABD785);   // past push esi/mov esi,ecx/mov eax,[esi]
static uintptr_t g_resumeABD780 = ADDR_SUB_ABD780_RESUME;

extern "C" void __cdecl LogMenuClose(void* self, uintptr_t ret) {
    if (self && self == g_dlcHandler) {
        Log("[dlc] !!! Close called on the DLC handler %p from %08x", self, ret);
    }
}

__declspec(naked) void MenuCloseHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        push eax
        push ecx                    // this
        call LogMenuClose
        add esp, 8
        popfd
        popad
        push esi                    // the five original prologue bytes
        mov esi, ecx
        mov eax, [esi]
        jmp [g_resumeABD780]
    }
}

// Diagnostic: menu event listener sub_6C5770, registered by sub_6E8920 on the manager (subscribed to
// dword_F0E820+0x2C). Every menu event passes through it with the code at a2+0x10:
//     3/4/5/6 -> play the transition animation      7/8/9 -> container+0x134 = 1/2/3
// Logs each code and who raised it. (0x6C5700 is a separate Init.)
static const uintptr_t ADDR_SUB_6C5770 = EXE(0x006C5770);
static const uintptr_t ADDR_SUB_6C577A = EXE(0x006C577A);   // past the 10-byte prologue we re-execute
static uintptr_t g_resume6C5770 = ADDR_SUB_6C577A;

extern "C" void __cdecl LogMenuEvent(void* self, void* evt, uintptr_t ret, uintptr_t espAtEntry) {
    uint32_t code = 0xFFFFFFFF;
    if (evt && !IsBadReadPtr(evt, 0x18))
        code = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(evt) + 0x10);
    // the direct return is always 0x883E60 (the generic broadcaster sub_883CB0, which uses ebp as a
    // general register), so walk the raw stack for exe return addresses
    char frames[192];
    frames[0] = 0;
    int n = 0;
    uintptr_t* sp = reinterpret_cast<uintptr_t*>(espAtEntry);
    if (sp && !IsBadReadPtr(sp, 256)) {
        for (int i = 0; i < 64 && n < 5; ++i) {
            uintptr_t v = sp[i];
            if (v > 0x401000 && v < 0x00D00000) {
                char one[24];
                sprintf(one, "%08x ", v);
                strcat(frames, one);
                ++n;
            }
        }
    }
    Log("[dlc] MENU EVENT code=%u  evt=%p  stack=[ %s]  (dlcState=%d)",
        code, evt, frames, g_dlcStateActive ? 1 : 0);

    // Diagnostic, once: the world/mission the game booted with. sub_407150 resolves and loads the world
    // at startup, before the menu exists.
    {
        static bool s_loggedBoot = false;
        if (!s_loggedBoot) { s_loggedBoot = true; LogWorldOptions("BOOT"); }
    }

    // this hook fires on every screen, and the list dump self-guards per handler
    {
        uint8_t* mgr = reinterpret_cast<uint8_t*>(self);   // sub_6C5770's `this` IS the manager
        if (mgr && !IsBadReadPtr(mgr, 0x200)) {
            __try { DumpCurrentMenuList(mgr); }
            __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] MENULIST: dump threw"); }
        }
    }
}

__declspec(naked) void MenuEventHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address (always inside sub_883CB0)
        mov edx, [esp+40]           // arg_0 = the event object
        // after pushad + pushfd: +0 flags, +4 EDI, +8 ESI, +12 EBP, +16 ESP, +20 EBX, +24 EDX, +28 ECX,
        // +32 EAX
        mov ebx, [esp+28]           // ecx = the manager (sub_6C5770 is __thiscall(mgr, evt))
        lea ecx, [esp+36]           // esp as it was at function entry
        push ecx
        push eax
        push edx
        push ebx
        call LogMenuEvent
        add esp, 16
        popfd
        popad
        // displaced prologue; the cmp sets the flags the following jz needs
        push ebp
        mov ebp, ecx
        cmp byte ptr [ebp+220h], 0
        jmp [g_resume6C5770]
    }
}

static bool PatchMenuEventProbe() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_6C5770);
    if (p[0] != 0x55 || p[1] != 0x8B || p[2] != 0xE9) {
        Log("[dlc] menu event probe: unexpected prologue %02X %02X %02X", p[0], p[1], p[2]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&MenuEventHook)
                                       - (ADDR_SUB_6C5770 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] menu event probe installed at %08x", ADDR_SUB_6C5770);
    return true;
}

// Diagnostic: sub_C3A7E0, the real page activator. sub_AB9BF0 only reaches it when it finds the
// page and *(page+0x0C) is non-zero. Prologue `push -1; push <SEH>` is relocatable.
static const uintptr_t ADDR_SUB_C3A7E0 = EXE(0x00C3A7E0);
static const uintptr_t ADDR_SUB_C3A7E0_RESUME = EXE(0x00C3A7E7);
static uintptr_t g_resumeC3A7E0 = ADDR_SUB_C3A7E0_RESUME;

// sub_C3A7E0(this = page stack, a2 = page element, a3 = replace the stack, a4 = layer). It plays
// the transition as `if (*(BYTE*)(stack + 20)) sub_C334B0(page)`; a3 decides the previous page's
// branch. All four are logged.
extern "C" void __cdecl LogPageShow(void* stack, void* elem, uint32_t a3, uint32_t a4, uintptr_t ret) {
    uint32_t f20 = 0, f21 = 0, base = 0, cnt = 0;
    if (stack && !IsBadReadPtr(stack, 24)) {
        uint8_t* s = reinterpret_cast<uint8_t*>(stack);
        f20 = s[20];
        f21 = s[21];
        base = *reinterpret_cast<uint32_t*>(s + 16);
        uint32_t b = *reinterpret_cast<uint32_t*>(s + 4);
        uint32_t e = *reinterpret_cast<uint32_t*>(s + 8);
        cnt = b ? (e - b) / 8 : 0;
    }
    Log("[dlc]    -> page ACTIVATED elem=%p stack=%p a3=%u a4=%u stack{+20=%u +21=%u base=%u depth=%u} caller=%08x",
        elem, stack, a3, a4, f20, f21, base, cnt, ret);

    // Diagnostic: dump the page element for comparison against a working page
    if (elem && !IsBadReadPtr(elem, 0x80)) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(elem);
        for (int k = 0; k < 0x80; k += 16) {
            Log("[dlc]       page+%02x: %08x %08x %08x %08x",
                k, w[k / 4], w[k / 4 + 1], w[k / 4 + 2], w[k / 4 + 3]);
        }
        // the element's object and vtable identify the page class
        void* obj = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(elem) + 0x0C);
        Log("[dlc]       page obj=%p vtable=%p", obj,
            (obj && !IsBadReadPtr(obj, 4)) ? *reinterpret_cast<void* const*>(obj) : nullptr);
    }
    g_activatedPage = elem;
    // resolve the pregame container here (main thread, every activation)
    if (!g_container) {
        void* ss = reinterpret_cast<Fn910730>(ADDR_SUB_910730)();
        if (ss) g_container = reinterpret_cast<Fn91D790>(ADDR_SUB_91D790)(ss, HASH_PREGAME_CONTAINER);
        if (g_container) Log("[dlc] container resolved = %p", g_container);
    }
}

static const uintptr_t kExeD0E7C8 = EXE(0x00D0E7C8);
__declspec(naked) void PageShowHook() {
    __asm {
        pushad
        pushfd
        // after pushad+pushfd: [esp+8] = ECX (page stack), [esp+36] = return address, stack args at
        // [esp+40] (a2), [esp+44] (a3), [esp+48] (a4)
        mov eax, [esp+36]           // return address
        push eax
        mov eax, [esp+52]           // a4  (+48, shifted by the push above)
        push eax
        mov eax, [esp+52]           // a3  (+44, shifted by two pushes)
        push eax
        mov eax, [esp+52]           // a2  (+40, shifted by three pushes)
        push eax
        mov eax, [esp+24]           // ecx (+8, shifted by four pushes)
        push eax
        call LogPageShow
        add esp, 20
        popfd
        popad
        push 0FFFFFFFFh             // the two original prologue instructions
        push kExeD0E7C8
        jmp [g_resumeC3A7E0]
    }
}

static bool PatchTransitionProbe() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_93D790_HOOK);
    // sub esp,7Ch = 83 EC 7C ; push esi = 56 ; mov esi,ecx = 8B F1  -> 6 bytes, 5 displaced
    if (p[0] != 0x83 || p[1] != 0xEC || p[2] != 0x7C || p[3] != 0x56) {
        Log("[dlc] transition probe: unexpected prologue %02x %02x %02x %02x",
            p[0], p[1], p[2], p[3]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&TransitionHook)
                                       - (ADDR_SUB_93D790_HOOK + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] transition probe installed");
    return true;
}

static bool PatchPageShowProbe() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_C3A7E0);
    if (p[0] != 0x6A || p[1] != 0xFF || p[2] != 0x68) {
        Log("[dlc] page-show probe: unexpected prologue"); return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PageShowHook) - (ADDR_SUB_C3A7E0 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] page-show probe installed");
    return true;
}

static bool PatchMenuCloseProbe() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_ABD780);
    if (p[0] != 0x56 || p[1] != 0x8B || p[2] != 0xF1) {
        Log("[dlc] close probe: unexpected prologue %02x %02x %02x", p[0], p[1], p[2]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&MenuCloseHook) - (ADDR_SUB_ABD780 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] menu close probe installed");
    return true;
}

static bool PatchPageActivateProbe() {
    DWORD oldProtect;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_AB9BF0);
    if (p[0] != 0x51 || p[1] != 0x53 || p[2] != 0x8B) {
        Log("[dlc] page probe: unexpected prologue %02x %02x %02x", p[0], p[1], p[2]);
        return false;
    }
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&PageActivateHook) - (ADDR_SUB_AB9BF0 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] page activation probe installed");
    return true;
}

static bool PatchAddItemProbe() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_C2D030), 5, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_C2D030);
    if (p[0] != 0x6A || p[1] != 0xFF || p[2] != 0x68) {
        Log("[dlc] AddItem probe: unexpected prologue %02x %02x %02x", p[0], p[1], p[2]);
        VirtualProtect(p, 5, oldProtect, &oldProtect);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&AddItemHook) - (ADDR_SUB_C2D030 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[dlc] AddItem probe installed");
    return true;
}

static DWORD WINAPI MenuWatchThread(LPVOID) {
    // Diagnostic: container state. sub_6C5770 sets container+0x134 from event codes
    // 7 -> 1, 8 -> 2, 9 -> 3.
    uint32_t prevMode = 0xFFFFFFFF, prevState = 0xFFFFFFFF;

    int32_t lastSel = -12345;
    bool dumped = false;
    int postInsertDump = 0;
    for (;;) {
        if (g_container && !IsBadReadPtr(g_container, 0x140)) {
            uint8_t* ct = reinterpret_cast<uint8_t*>(g_container);
            uint32_t m = *reinterpret_cast<uint32_t*>(ct + 0x130);
            uint32_t st = *reinterpret_cast<uint32_t*>(ct + 0x134);
            if (m != prevMode || st != prevState) {
                Log("[dlc] CONTAINER mode=%u state=%u  (was mode=%u state=%u)",
                    m, st, prevMode, prevState);
                prevMode = m; prevState = st;
            }
        }

        // deferred alert unlatch (g_unlatchAtTick)
        LONG due = g_unlatchAtTick;
        if (due && static_cast<LONG>(GetTickCount()) - due >= 0) {
            InterlockedExchange(&g_unlatchAtTick, 0);
            ClearRowLatch();
            Log("[dlc] alert: row unlatched, Epilogue is selectable again");
        }

        Sleep(150);
        void* w = g_menuWidget;
        if (!w || IsBadReadPtr(w, 0xBC)) continue;
        uint8_t* b = reinterpret_cast<uint8_t*>(w);
        int16_t sel = *reinterpret_cast<int16_t*>(b + 0xB8);
        if (!dumped && g_dumpEntries) {
            dumped = true;
            __try { DumpMenuEntries(w); } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[dlc] menu entry dump threw");
            }
        }
        if (g_insertItem && !g_itemInserted) {
            __try { InsertBonusContentEntry(w); } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[dlc] menu insert threw");
                g_itemInserted = true;
            }
            // re-dump once the row exists
            postInsertDump = 30;
        }
        if (postInsertDump > 0 && --postInsertDump == 0) {
            __try { DumpMenuEntries(w); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        // Diagnostic: whether the state machine still points at our state
        if (g_stateMachine) {
            void* cur = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(g_stateMachine) + 0x3C);
            static void* lastCur = nullptr;
            static uint32_t lastUpd = 0xFFFFFFFF;
            if (cur != lastCur || g_dlcUpdateCount != lastUpd) {
                lastCur = cur;
                lastUpd = g_dlcUpdateCount;
                Log("[dlc] state machine: cur=%p (ours=%p main=%p) ourUpdates=%u suppressed=%u",
                    cur, g_dlcStateObj, g_mainStateObj, g_dlcUpdateCount, g_suppressCount);
            }
        }
        if (sel != lastSel) {
            lastSel = sel;
            uint8_t* begin = *reinterpret_cast<uint8_t**>(b + 0x80);
            uint8_t* end   = *reinterpret_cast<uint8_t**>(b + 0x84);
            uint32_t n = (begin && end) ? static_cast<uint32_t>((end - begin) / MENU_ENTRY_STRIDE) : 0;
            Log("[dlc] menu widget=%p  entries=%u  selected=%d", w, n, sel);
        }
    }
    return 0;
}

static bool PatchMenuInputProbe() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6CC200), 5, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_6CC200);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&MenuInputHook) - (ADDR_SUB_6CC200 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6CC200), 5, oldProtect, &oldProtect);
    Log("[dlc] menu item probe installed at %08x", ADDR_SUB_6CC200);
    return true;
}

static bool PatchBonusContentMenu() {
    DWORD oldProtect;

    // our copy of the switch table, with a sixth entry
    g_jumpTable[0] = EXE(0x006CC286);
    g_jumpTable[1] = EXE(0x006CC295);
    g_jumpTable[2] = EXE(0x006CC2A0);
    g_jumpTable[3] = EXE(0x006CC2AF);
    g_jumpTable[4] = EXE(0x006CC2BE);
    g_jumpTable[5] = reinterpret_cast<uintptr_t>(&MenuCase5_BonusContent);

    // check the original table before trusting the hard-coded case addresses
    const uint32_t* orig = reinterpret_cast<const uint32_t*>(ADDR_JPT_6CC27F);
    for (int i = 0; i < 5; ++i) {
        if (orig[i] != g_jumpTable[i]) {
            Log("[dlc] bonus menu: jump table mismatch at %d (%08x != %08x) -- NOT patching",
                i, orig[i], g_jumpTable[i]);
            return false;
        }
    }

    // `cmp eax, 4` -> `cmp eax, 5` (imm8 is the third byte of 83 F8 04)
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6CC200_CMP), 3, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t* cmp = reinterpret_cast<uint8_t*>(ADDR_SUB_6CC200_CMP);
    if (cmp[0] != 0x83 || cmp[1] != 0xF8 || cmp[2] != 0x04) {
        Log("[dlc] bonus menu: unexpected cmp encoding %02x %02x %02x -- NOT patching",
            cmp[0], cmp[1], cmp[2]);
        VirtualProtect(cmp, 3, oldProtect, &oldProtect);
        return false;
    }
    cmp[2] = 0x05;
    VirtualProtect(cmp, 3, oldProtect, &oldProtect);

    // repoint the table: FF 24 85 <disp32>, disp32 at +3
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6CC200_JMP), 7, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t* jm = reinterpret_cast<uint8_t*>(ADDR_SUB_6CC200_JMP);
    if (jm[0] != 0xFF || jm[1] != 0x24 || jm[2] != 0x85) {
        Log("[dlc] bonus menu: unexpected jmp encoding -- NOT patching");
        VirtualProtect(jm, 7, oldProtect, &oldProtect);
        return false;
    }
    *reinterpret_cast<uint32_t*>(jm + 3) = reinterpret_cast<uint32_t>(&g_jumpTable[0]);
    VirtualProtect(jm, 7, oldProtect, &oldProtect);
    Log("[dlc] bonus menu: switch extended to 6 cases, table -> %p", &g_jumpTable[0]);

    // sub_6E97D0 switch hook at 0x6E9882 (5 bytes: 83 F8 03 75 5A)
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6E9882), 5, PAGE_EXECUTE_READWRITE, &oldProtect))
        return false;
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_6E9882);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&MainMenuUpdateHook)
                                       - (ADDR_SUB_6E9882 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_6E9882), 5, oldProtect, &oldProtect);
    Log("[dlc] bonus menu: main-menu update switch hooked (%08x -> %p)", ADDR_SUB_6E9882, &MainMenuUpdateHook);
    return true;
}

// DLC_BOOT_WORLD: boot straight into the DLC world by rewriting the exe's default command line in
// memory. sub_407150 loads the world once from WinMain, before the menu exists. WinMain parses
//     sub_406CB0("/world:POP0WORLD ... /mission:pop0_root /startupmenu:on /localbigfile")
// then the process command line, or scimitar.ini [PC] COMMANDLINE only if that is empty.
// DllMain runs before WinMain, so patching the .rdata string equals editing the exe, without touching
// the disk. POP0WORLD -> DLCWorld and pop0_root -> DLC_Root are 9 -> 8 chars; the tail is padded with
// a space. "DLC_Root" is the DLCWorld bundle's only *_Root resource.
static const uintptr_t ADDR_DEFAULT_CMDLINE = EXE(0x00D29DB0);

// Diagnostic: archive index lookup sub_509BD0. Chain of the historic DLC_BOOT_WORLD AV at
// 0x449D39 (ECX = 0x50):
//     sub_449D30 <- sub_504FB0 <- sub_509BD0 <- sub_518590 <- sub_51C0C0 <- sub_51C9A0
// sub_509BD0 does
//     mov esi, [esp+4+arg_0]        ; archive object
//     mov eax, [esi+28h]            ; its resource index
//     lea ecx, [eax+50h]            ; the map sub_449D30 dereferences
// so ECX = 0x50 means archive+0x28 was NULL. The open routine sub_518400 copies the resolved path to
// archive+44 (OS handle +300, "game:%s" handle +304); that path is logged.
static const uintptr_t ADDR_SUB_509BD0 = EXE(0x00509BD0);
// displaced: mov ecx,[esp+arg_4] (4) + push esi (1); resume at 0x509BD5
static uintptr_t g_resume509BD0 = EXE(0x00509BD5);
