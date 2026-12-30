// sub_6CC200 sets [list+0x58] = 1 on activation and ignores further activations while it is set,
// which stops alerts stacking; we clear it on the way out, whatever was pressed.
static void ClearRowLatch() {
    if (g_alertList)    *(reinterpret_cast<uint8_t*>(g_alertList) + 0x58) = 0;
}
static void SetActionCode(uint32_t code) {
    if (g_alertHandler) *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(g_alertHandler) + 0x9C) = code;
}

// Alert callbacks are __cdecl: sub_AC0720 calls through a plain function pointer and cleans up.
static const uintptr_t ADDR_LOC_RESOLVE  = EXE(0x004E94A0);
static const uintptr_t ADDR_DWORD_F0E83C = EXE(0x00F0E83C);
extern void* g_menuStateLive;
volatile LONG g_loadAtTick = 0;   // deferred Epilogue "Load game", fired from MenuStateProbe
static void SaveLoadEnsureLoaded();
static void SaveLoadSetContext(int on);

static void RestoreAlertGlyphs();

// English fallback text. desc[0] is a loc key resolved by the widget, so the resolved loc objects
// are patched (MSVC std::wstring at +0x0C: pointer when capacity at +0x20 > 7, inline otherwise) and
// restored when the alert closes. They are shared with the save-overwrite prompt, which cannot be up
// at the same time; every dismissal path calls RestoreAlertText().
static const wchar_t kAlertBody[] = L"Select between the two following options, or press Back to cancel.";
static const wchar_t kAlertBtn0[] = L"New game";
static const wchar_t kAlertBtn1[] = L"Load game";

struct SavedLoc { void* obj; uint8_t bytes[24]; bool valid; };
static SavedLoc g_savedLoc[3];

static void* ResolveLoc(uintptr_t keyPtr) {
    void* mgr = *reinterpret_cast<void**>(ADDR_DWORD_F0E83C);
    if (!mgr) return nullptr;
    typedef void* (__thiscall *ResolveFn)(void* mgr, void* key);
    return reinterpret_cast<ResolveFn>(ADDR_LOC_RESOLVE)(mgr, reinterpret_cast<void*>(keyPtr));
}

static void OverrideOne(int slot, uintptr_t keyPtr, const wchar_t* text, size_t len) {
    g_savedLoc[slot].valid = false;
    void* obj = ResolveLoc(keyPtr);
    if (!obj) { Log("[dlc] alert text: slot %d unresolved", slot); return; }
    uint8_t* b = reinterpret_cast<uint8_t*>(obj);
    g_savedLoc[slot].obj = obj;
    memcpy(g_savedLoc[slot].bytes, b + 0x0C, 24);   // buffer/pointer, length, capacity
    g_savedLoc[slot].valid = true;
    *reinterpret_cast<const wchar_t**>(b + 0x0C) = text;
    *reinterpret_cast<uint32_t*>(b + 0x1C) = static_cast<uint32_t>(len);
    *reinterpret_cast<uint32_t*>(b + 0x20) = 15;    // > 7 so the string is read as a pointer
}

// Localized text, as X360 sub_826BBD88 (the Epilogue alert builder) does it:
//   body     = DLC string table index 2, "LoadOptionsString" (sub_82432410(dword_82E09858, 2)),
//              from the X360 exe -> dlc_strings.inc. U+012A is the cancel-button glyph token, mapped
//              to the player's binding by the tutorials' glyph mapper.
//   button 0 = loc key {0xBAEF29D8, 0xD16DDCB9}, the main menu's "Start Game" label (PC 0xE655E4)
//   button 1 = loc key {0xBAEF29D8, 0x00C9A377}, the main menu's "Load Game" label (PC 0xE655EC)
// The English constants above are the fallback for an empty lookup.
static const wchar_t* DlcStringFor(const char* key);   // with the tutorial fallback, below
static bool __cdecl CcCfgHas(const char* key);         // cfg lookup, defined with the helper-DLL hosts
static const uintptr_t LOC_MENU_START_GAME = EXE(0x00E655E4);
static const uintptr_t LOC_MENU_LOAD_GAME  = EXE(0x00E655EC);
static wchar_t g_alertBodyBuf[512];
static wchar_t g_alertBtnBuf[2][128];

// copy a resolved loc object's text (MSVC wstring at +0x0C, inline below capacity 8)
static bool CopyLocText(uintptr_t keyPtr, wchar_t* out, size_t cap) {
    out[0] = 0;
    __try {
        uint8_t* b = reinterpret_cast<uint8_t*>(ResolveLoc(keyPtr));
        if (!b) return false;
        const uint32_t len = *reinterpret_cast<uint32_t*>(b + 0x1C);
        const uint32_t c   = *reinterpret_cast<uint32_t*>(b + 0x20);
        const wchar_t* t = c >= 8 ? *reinterpret_cast<const wchar_t**>(b + 0x0C)
                                  : reinterpret_cast<const wchar_t*>(b + 0x0C);
        if (!t || len == 0 || len >= cap) return false;
        memcpy(out, t, len * sizeof(wchar_t)); out[len] = 0;
        return wcscmp(out, L"NAME_ERROR") != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
}

static const wchar_t* LocalizedAlertBody() {
    const wchar_t* raw = DlcStringFor("LoadOptionsString");
    if (!raw) return nullptr;
    const wchar_t* shown = raw;
    if (!CcCfgHas("DLC_ALERT_NO_GLYPHS")) __try {
        void* glyphs = reinterpret_cast<void* (__cdecl*)()>(EXE(0x0083FFC0))();
        if (glyphs) {
            const wchar_t* m = reinterpret_cast<const wchar_t* (__thiscall*)(void*, const wchar_t*)>(EXE(0x00879670))(glyphs, raw);
            if (m && *m) shown = m;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { shown = raw; }
    wcsncpy_s(g_alertBodyBuf, shown, _TRUNCATE);
    return g_alertBodyBuf;
}

static void OverrideAlertText() {
    __try {
        const wchar_t* body = LocalizedAlertBody();
        const wchar_t* b0 = CopyLocText(LOC_MENU_START_GAME, g_alertBtnBuf[0], 128) ? g_alertBtnBuf[0] : kAlertBtn0;
        const wchar_t* b1 = CopyLocText(LOC_MENU_LOAD_GAME,  g_alertBtnBuf[1], 128) ? g_alertBtnBuf[1] : kAlertBtn1;
        if (!body) body = kAlertBody;
        OverrideOne(0, LOC_ALERT_BODY, body, wcslen(body));
        OverrideOne(1, LOC_ALERT_BTN0, b0, wcslen(b0));
        OverrideOne(2, LOC_ALERT_BTN1, b1, wcslen(b1));
        Log("[dlc] alert text: overridden body=\"%S\" buttons=\"%S\" / \"%S\"", body, b0, b1);
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert text: override threw"); }
}

static void RestoreAlertText() {
    RestoreAlertGlyphs();
    __try {
        for (int i = 0; i < 3; ++i) {
            if (!g_savedLoc[i].valid) continue;
            memcpy(reinterpret_cast<uint8_t*>(g_savedLoc[i].obj) + 0x0C, g_savedLoc[i].bytes, 24);
            g_savedLoc[i].valid = false;
        }
        Log("[dlc] alert text: restored");
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert text: restore threw"); }
}

// Deferred: the press that answers the alert is still travelling through the menu, so clearing
// the latch inside the callback re-activates the Epilogue row and pushes a new alert.
static void* DerefRefSlot(void* slotValue);   // defined further down
void RestoreBaseWorld();
void SeedRetailBaseline();
static volatile LONG g_unlatchAtTick = 0;
extern volatile LONG g_startAtTick;
extern volatile LONG g_alertChoice;
static DWORD g_alertChoiceTick = 0;    // when the alert was answered
static bool  g_alertExitKicked = false;
static DWORD g_alertExitTick   = 0;    // when the exit animation was started
static const DWORD ALERT_READY_TIMEOUT_MS = 5000;    // menu never became activatable
static const DWORD ALERT_EXIT_TIMEOUT_MS  = 10000;   // exit never reported done
static DWORD g_alertLastDiag = 0;

// Main-menu tick (MenuStateProbe) while an alert answer is pending. Replays a retail row
// activation (sub_6CC200) on the main-menu page, so the choice leaves the menu like the menu's own rows.
//
//   page = g_alertList, vt 0xD5B6A0: +0x0C ref to the handler node X, +0x58 activation latch
//   X    = handler node, vt 0xD59DA0: +0x98 word out-label, +0x9A armed, +0x9C action code, event
//          lists +0x10 deactivate / +0x14 selection / +0x18 activate / +0x38 accept / +0x40 back,
//          +0x74 page element whose +0x14 is the root timeline sub_ABC770 measures against
//   root = timeline: +0x10 word frame length, +0x34 time, +0x3C playing (vt[7] = sub_C369D0)
//
//  1. Wait for what sub_6CC200 / sub_6CCDB0 require: an empty alert stack (sub_ABF1C0:
//     dword_F0E808+128; sub_AC0720 clears +129 last), and the root not playing with its frame below
//     90 (the idle section). A kick into a still-playing root does nothing.
//  2. def_6CC27F: latch, X+0x9A = 1, sub_68DDE0(root, label+1, 1), root->vt[7](1,0),
//     sub_ABC770(X, X+0x38). Accept markers raise menu events 7/8/9 -> sub_6C5770 sets the menu
//     camera entity (0xC3A4B72A) +308 = 1/2/3, the background camera move.
//  3. sub_6C5770 keeps 18 event sources at mgr+172 with pending flags at mgr+244; the main-menu enter
//     (sub_6E96D0) arms source #7 (mgr+200 -> mgr+272 = 1). Its event 3/4/5/6 clears mgr+272, and
//     sub_6E97D0 transitions once X+0x9A && !mgr+272. The choice fires on that tick; the action code
//     stays ACTION_CODE_NONE so the retail switch cannot start the base game.
static uint8_t* AlertMenuRoot(uint8_t* x) {
    if (!x || IsBadReadPtr(x, 0xA0)) return nullptr;
    uint8_t* element = *reinterpret_cast<uint8_t**>(x + 0x74);
    if (!element || IsBadReadPtr(element, 0x18)) return nullptr;
    uint8_t* root = *reinterpret_cast<uint8_t**>(element + 0x14);
    if (!root || IsBadReadPtr(root, 0x40)) return nullptr;
    const uint32_t vt = *reinterpret_cast<uint32_t*>(root);
    return (vt >= 0x00400000u && vt < 0x00F80000u) ? root : nullptr;
}

static uint32_t AlertRootFrame(uint8_t* root) {
    const uint16_t len = *reinterpret_cast<uint16_t*>(root + 0x10);
    return len ? *reinterpret_cast<uint32_t*>(root + 0x34) / len : 0;
}

// read-only: sub_ABC770 fires entry e when (!e[2] || e[2] <= frame) && (e[4] < e[3] || !e[3])
static void AlertDumpAcceptList(uint8_t* x, uint8_t* root, const char* when) {
    __try {
        const uint32_t* list = reinterpret_cast<uint32_t*>(x + 0x38);
        const uint32_t n = list[1] & 0x3FFF;
        Log("[dlc] alert: accept list %s: %u entries, root frame=%u playing=%u", when, n,
            AlertRootFrame(root), root[0x3C]);
        const uint32_t* const* entries = reinterpret_cast<const uint32_t* const*>(list[0]);
        for (uint32_t i = 0; i < n && i < 12; ++i) {
            const uint32_t* e = entries[i];
            if (!e || IsBadReadPtr(e, 20)) { Log("[dlc] alert:   [%u] %p unreadable", i, e); continue; }
            Log("[dlc] alert:   [%u] %p vt=%08X frame=%u max=%u fired=%u", i, e, e[0], e[2], e[3], e[4]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert: accept list %s unreadable", when); }
}

static void AlertFireChoice(LONG choice, DWORD now) {
    InterlockedExchange(&g_alertChoice, 0);
    g_alertExitKicked = false;
    const LONG dueNow = static_cast<LONG>(now ? now : 1);   // non-zero "due now" for MenuStateProbe
    if (choice == 1) InterlockedExchange(&g_startAtTick, dueNow);
    else             InterlockedExchange(&g_loadAtTick, dueNow);
}

static void AlertExitTick(void* state) {
    const LONG choice = g_alertChoice;
    if (!choice) return;
    const DWORD now = GetTickCount();
    const char* what = choice == 1 ? "New Game" : "Load Game";
    uint8_t* mgr = nullptr;
    uint8_t* x = nullptr;
    uint8_t* root = nullptr;
    __try {
        mgr = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(state) + 0x0C);
        uint8_t* page = reinterpret_cast<uint8_t*>(g_alertList);
        x = page ? reinterpret_cast<uint8_t*>(DerefRefSlot(*reinterpret_cast<void**>(page + 0x0C))) : nullptr;
        root = AlertMenuRoot(x);
    } __except (EXCEPTION_EXECUTE_HANDLER) { x = nullptr; root = nullptr; }

    if (!g_alertExitKicked) {
        bool alertUp = true, playing = true;
        uint32_t frame = 0xFFFFFFFFu;
        __try {
            uint8_t* reg = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E808);
            alertUp = !reg || reg[128] || reg[129];
            if (root) { playing = root[0x3C] != 0; frame = AlertRootFrame(root); }
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
        if (alertUp || !root || playing || frame >= 90) {
            if (now - g_alertChoiceTick < ALERT_READY_TIMEOUT_MS) {
                if (now - g_alertLastDiag >= 500) {
                    g_alertLastDiag = now;
                    Log("[dlc] alert: %s waiting for the menu (alertUp=%d X=%p root=%p playing=%d frame=%u)",
                        what, alertUp ? 1 : 0, x, root, playing ? 1 : 0, frame);
                }
                return;
            }
            Log("[dlc] alert: menu never became activatable (alertUp=%d root=%p playing=%d frame=%u) -- %s without the exit",
                alertUp ? 1 : 0, root, playing ? 1 : 0, frame, what);
            AlertFireChoice(choice, now);
            return;
        }
        g_alertExitKicked = true;
        g_alertExitTick = now;
        g_alertLastDiag = now;
        __try {
            uint8_t* page = reinterpret_cast<uint8_t*>(g_alertList);
            // def_6CC27F opens with this, and it ends the exit: sub_416710 pushes command 6 into every queue on
            // dword_F0E820's broadcaster, including mgr+200 (source #7), whose event 6 clears mgr+272.
            //   mov ecx, dword_F0E820 / call sub_4015B0 / test eax / jz
            //   mov ecx, dword_F0E820 / call sub_4015B0 / mov ecx, eax / call sub_416710
            {
                typedef void* (__thiscall *GetQueuesFn)(void* self);
                void* hub = *reinterpret_cast<void**>(EXE(0x00F0E820));
                void* queues = hub ? reinterpret_cast<GetQueuesFn>(EXE(0x004015B0))(hub) : nullptr;
                if (queues) reinterpret_cast<void (__thiscall*)(void*)>(EXE(0x00416710))(queues);
                Log("[dlc] alert: command 6 broadcast (hub=%p queues=%p)", hub, queues);
            }
            page[0x58] = 1;
            const uint32_t label = *reinterpret_cast<uint16_t*>(x + 0x98) + 1u;
            x[0x9A] = 1;
            reinterpret_cast<int (__thiscall*)(void*, uint32_t, int)>(EXE(0x0068DDE0))(root, label, 1);
            void** rvt = *reinterpret_cast<void***>(root);
            reinterpret_cast<void (__thiscall*)(void*, int, int)>(rvt[7])(root, 1, 0);
            AlertDumpAcceptList(x, root, "before");
            reinterpret_cast<int (__thiscall*)(void*, void*)>(EXE(0x00ABC770))(x, x + 0x38);
            AlertDumpAcceptList(x, root, "after");
            Log("[dlc] alert: %s -> menu exit started %u ms after the answer (X=%p mgr+440=%p root=%p label=%u "
                "arg0=%p mgr+272=%u mgr+544=%u)", what, now - g_alertChoiceTick, x,
                *reinterpret_cast<void**>(mgr + 440), root, label, g_alertArg0,
                *reinterpret_cast<uint32_t*>(mgr + 272), mgr[544]);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] alert: menu exit threw -- %s without the exit", what);
            AlertFireChoice(choice, now);
        }
        return;
    }

    bool gate = false;
    uint32_t pending = 0xFFFFFFFFu;
    __try {
        pending = *reinterpret_cast<uint32_t*>(mgr + 272);
        gate = x && x[0x9A] && pending == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { gate = false; }
    if (!gate) {
        if (now - g_alertLastDiag >= 500) {
            g_alertLastDiag = now;
            __try {
                Log("[dlc] alert: %s exit running %u ms (root frame=%u playing=%u X+9A=%u mgr+272=%u)", what,
                    now - g_alertExitTick, root ? AlertRootFrame(root) : 0, root ? root[0x3C] : 0,
                    x ? x[0x9A] : 0, pending);
            } __except (EXCEPTION_EXECUTE_HANDLER) { }
        }
        if (now - g_alertExitTick < ALERT_EXIT_TIMEOUT_MS) return;
        Log("[dlc] alert: menu exit TIMED OUT after %u ms (mgr+272=%u) -> %s", now - g_alertExitTick, pending, what);
    } else {
        Log("[dlc] alert: menu exit finished after %u ms -> %s", now - g_alertExitTick, what);
    }
    AlertFireChoice(choice, now);
}

static void __cdecl EpilogueAlertCallback(void* ctx, int param, int code) {
    (void)ctx; (void)param;
    Log("[dlc] alert: callback fired, code=%d", code);
    if (code == ALERT_CODE_NEW_GAME) {
        // Only record the choice. sub_AC0720 runs this callback before it finishes closing the alert, then
        // resets the menu page's clocks (sub_ABC310) and clears dword_F0E808+129, which would cancel an exit
        // animation started here. AlertExitTick runs the row activation's tail once the alert is gone.
        RestoreAlertText();
        Log("[dlc] alert: NEW GAME chosen -> exit animation queued");
        SetActionCode(ACTION_CODE_NONE);
        g_alertChoiceTick = GetTickCount();
        g_alertExitKicked = false;
        InterlockedExchange(&g_alertChoice, 1);
    } else if (code == ALERT_CODE_LOAD_GAME) {
        // X360: Load goes to the Load Game state with the DLC package mounted, so only its saves are
        // listed (sub_82676B58 -> sub_829BEB40); saveload.dll does the filtering. Sequenced like New Game.
        RestoreAlertText();
        Log("[dlc] alert: LOAD GAME chosen -> exit animation queued");
        SetActionCode(ACTION_CODE_NONE);
        g_alertChoiceTick = GetTickCount();
        g_alertExitKicked = false;
        InterlockedExchange(&g_alertChoice, 2);
    } else {
        // ALERT_CODE_CANCEL (B / Back); anything else closes the alert too
        RestoreAlertText();
        Log("[dlc] alert: CANCEL (code=%d) -> closing, staying on the menu", code);
        SetActionCode(ACTION_CODE_NONE);
        InterlockedExchange(&g_unlatchAtTick, static_cast<LONG>(GetTickCount() + 400));
    }
}

// Per-button inputs and glyphs. X360 sub_826BBD88 builds the alert with sub_82A264B0, the
// descriptor variant with one input per button plus a cancel input:
//     button 0   code 0 (New game)    input 0x200 (A)
//     button 1   code 3 (Load game)   input 0x202 (X)
//     cancel     desc+60 = 4 (non-zero enables it, and is the code)   input 0x201 (B)
// (sub_82A22838: A 0x200, B 0x201, X 0x202, Y 0x203; arrows are VK 37..40.) The Bonus Content update
// sub_8264D070 turns 0/3 into key 0x15 / key 8. Here the second button is Y (Elika) and cancel has
// no icon; the body text names it. sub_82A26C78 (button listener slot 13) matches the raw event id
// and presses through sub_82A269F0(page, 0/1/2) -> delegate(code).
//
// PC events carry the same ids (A 0x200, B 0x201 in the event's first dword):
//   listener slot  9 sub_AC0900  accept on that button  -> sub_AC0720(page, own index)
//   listener slot 10 sub_AC0930  back on that button    -> sub_AC0720(page, 1)
//   widget slot 19 sub_C39A70    input down (vt 0xDDB930 / 0xDDC308 / 0xDDC380)
//   page slots 14/15 sub_ABF160/sub_ABF1C0  input down/up, __thiscall(page, root, event), retn 8
// sub_AC0720 keeps the cancel path: index 2 needs desc+24 (twoBtn | 0xFF << 8) and passes desc+28
// (the console's desc+60).
static const uintptr_t ADDR_ALERT_PRESS         = EXE(0x00AC0720);   // __thiscall(page, uint8 index), retn 4
static const uintptr_t ADDR_ALERT_PAGE_KEYDOWN  = EXE(0x00ABF160);   // page slot 14
static const uintptr_t ADDR_ALERT_LISTENER_OK   = EXE(0x00AC0900);   // listener slot 9
static const uintptr_t ADDR_ALERT_LISTENER_BACK = EXE(0x00AC0930);   // listener slot 10
static const uintptr_t ADDR_WIDGET_KEYDOWN      = EXE(0x00C39A70);   // widget slot 19 (three classes)
static const uintptr_t VT_ALERT_PAGE_SLOT14     = EXE(0x00D9BB68);   // off_D9BB30 + 14*4
static const uintptr_t VT_ALERT_LISTENER_SLOT9  = EXE(0x00D9BB04);   // off_D9BAE0 +  9*4
static const uintptr_t VT_ALERT_LISTENER_SLOT10 = EXE(0x00D9BB08);   // off_D9BAE0 + 10*4
static const uintptr_t VT_WIDGET_SLOT19[3]      = { EXE(0x00DDB97C), EXE(0x00DDC354), EXE(0x00DDC3CC) };
static const uintptr_t ADDR_PAGE_NODE_BY_HASH   = EXE(0x00AB99D0);   // __stdcall(class name hash)
static const uintptr_t ADDR_FIND_MAPSPEC        = EXE(0x00C2D340);   // __cdecl(set, name); set -> ecx of sub_C51710
static const uint32_t  HASH_ALERT_PAGE          = 0x8D2ACE5Eu;  // CRC32("TCRMenuHandler_m")

// the console's input ids, which PC events carry verbatim
static const uint32_t ALERT_INPUT_A = 0x200, ALERT_INPUT_B = 0x201, ALERT_INPUT_X = 0x202, ALERT_INPUT_Y = 0x203;
static const int ALERT_PRESS_CANCEL = 2;

static uint8_t* g_alertPage = nullptr;   // captured when the alert is shown
static int      g_alertInputDiag = 0;    // remaining diagnostic lines

static uint8_t* AlertPageFromNode(uint32_t hash) {
    typedef void* (__stdcall *PageNodeFn)(uint32_t hash);
    uint8_t* node = nullptr;
    __try { node = reinterpret_cast<uint8_t*>(reinterpret_cast<PageNodeFn>(ADDR_PAGE_NODE_BY_HASH)(hash)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    if (!node || IsBadReadPtr(node, 0x78)) return nullptr;
    uint8_t* page = *reinterpret_cast<uint8_t**>(node + 0x74);
    return (page && !IsBadReadPtr(page, 0x48)) ? page : nullptr;
}

// sub_AC0720's view of the stack: 52-byte entries at page+64, count page+68 & 0x3FFF
static uint8_t* AlertTopDescriptor(uint8_t* page) {
    if (!page || IsBadReadPtr(page, 0x48)) return nullptr;
    const uint32_t count = *reinterpret_cast<uint32_t*>(page + 68) & 0x3FFF;
    uint8_t* entries = *reinterpret_cast<uint8_t**>(page + 64);
    if (!count || !entries || IsBadReadPtr(entries, 52 * count)) return nullptr;
    return entries + 52 * (count - 1);
}

static bool AlertDescriptorIsOurs(uint8_t* desc) {
    return desc && *reinterpret_cast<uint32_t*>(desc + 48) == reinterpret_cast<uint32_t>(&EpilogueAlertCallback);
}

static uint32_t AlertEventInput(void* event) {
    if (!event || IsBadReadPtr(event, 4)) return 0;
    return *reinterpret_cast<uint32_t*>(event);
}

// A -> New game, Y -> Load game, B -> cancel, X -> nothing
static const int ALERT_INPUT_IGNORE = -2;
static int AlertIndexForInput(void* event) {
    const uint32_t id = AlertEventInput(event);
    if (id == ALERT_INPUT_A) return 0;
    if (id == ALERT_INPUT_Y) return 1;
    if (id == ALERT_INPUT_X) return ALERT_INPUT_IGNORE;   // neither load game nor the retail button default
    if (id == ALERT_INPUT_B) return ALERT_PRESS_CANCEL;
    if (id && g_alertInputDiag > 0) {
        --g_alertInputDiag;
        Log("[dlc] alert input: unmatched id %08X", id);
    }
    return -1;
}

static const char* AlertIndexName(int index) {
    return index == 0 ? "New game" : index == 1 ? "Load game" : "cancel";
}

static void AlertPress(uint8_t* page, int index) {
    reinterpret_cast<void (__thiscall*)(uint8_t*, uint8_t)>(ADDR_ALERT_PRESS)(page, static_cast<uint8_t>(index));
}

// is our alert on top? (page captured at show time)
static uint8_t* AlertOurPage() {
    uint8_t* page = g_alertPage;
    if (!page) return nullptr;
    uint8_t* top = nullptr;
    __try { top = AlertTopDescriptor(page); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return AlertDescriptorIsOurs(top) ? page : nullptr;
}

// Elika never arrives as a menu event: the menu input layer only raises ids for the actions it
// binds (A 0x200, B 0x201, arrows 0x25/0x26/0x28). The pad's Y is in the engine's per-device button
// bytes (device+0x20 live, +0x10 previous); the keyboard Elika key only exists in the gameplay
// mapping (PadGameplayMappingDown).
static bool     PadAnyDown(int button);             // defined with the pad block, further down
static uint32_t PadDeviceTable(uint32_t* countOut);
static uint32_t PadDevice(uint32_t idx);
static const int PAD_BUTTON_ELIKA = 2;              // Pad::PadButton::Button3 (Elika / Y / E)

static bool  g_alertElikaDown   = false;   // our own edge: the engine's +0x10 previous may be stale here
// Back: the menu mapping raises B (0x201) only for its own keys, so a keyboard Back binding never
// reaches the alert; read it through the gameplay mapping. Back is Button4 (index 3);
// DLC_ALERT_BACK_BUTTON=<0..16> overrides it.
static int   g_alertBackButton  = 3;   // log-confirmed: the Back binding (R) reports Button4, index 3
static bool  g_alertBackDown    = false;
static uint32_t g_alertHeldMask = 0;       // diagnostic: gameplay-mapping buttons held
static DWORD g_alertPadDiagAt   = 0;
static int   g_alertPadDiagLeft = 0;       // armed when the alert is shown

// Keyboard keys through the gameplay mapping. The pad update sub_530D00 copies live to previous,
// then for each button i
//     live[i] = sub_504F20(mgr+0x0C, i, *(pad+0x58C), pad+0x580) >= 0.5      (mgr = *(F0E804+4))
// where *(pad+0x58C) picks a mapping from mgr+0x14. While menus are up sub_AB9900 switches controller
// 0 to the menu mapping (sub_531130(0, sub_51F180(0)) = mgr+0xCC) and back to the gameplay one
// (sub_51F180(1) = mgr+0xD0) afterwards. The menu mapping has no keyboard key for the pad's Y, so the
// button is also evaluated through the gameplay mapping, as sub_530D00 would in game.
static const uintptr_t ADDR_PAD_EVAL = EXE(0x00504F20);   // __thiscall(mgr+0x0C, button, mapId, ctx) -> float, retn 0Ch

static bool PadGameplayMappingDown(int button) {
    uint32_t root = *reinterpret_cast<uint32_t*>(EXE(0x00F0E804));   // ADDR_INPUT_ROOT, defined further down
    if (!root || IsBadReadPtr(reinterpret_cast<void*>(root), 8)) return false;
    uint32_t mgr = *reinterpret_cast<uint32_t*>(root + 4);
    if (!mgr || IsBadReadPtr(reinterpret_cast<void*>(mgr), 0xD4)) return false;
    const uint32_t mapId = *reinterpret_cast<uint32_t*>(mgr + 0xD0);        // sub_51F180(1)
    if (mapId == 0xFFFFFFFFu) return false;
    const uint32_t pad = PadDevice(*reinterpret_cast<uint8_t*>(mgr + 60));   // controller 0's pad (sub_531130)
    if (!pad || IsBadReadPtr(reinterpret_cast<void*>(pad), 0x590)) return false;
    typedef float (__thiscall *PadEvalFn)(uint32_t, uint32_t, uint32_t, uint32_t);
    return reinterpret_cast<PadEvalFn>(ADDR_PAD_EVAL)(mgr + 0x0C, button, mapId, pad + 0x580) >= 0.5f;
}

// called from MenuStateProbe, once per menu tick while the alert is up
static void AlertPadTick() {
    uint8_t* page = AlertOurPage();
    if (!page) { g_alertElikaDown = false; g_alertBackDown = false; g_alertHeldMask = 0; return; }
    bool down = false;
    __try { down = PadAnyDown(PAD_BUTTON_ELIKA) || PadGameplayMappingDown(PAD_BUTTON_ELIKA); }
    __except (EXCEPTION_EXECUTE_HANDLER) { down = false; }

    // Diagnostic: sample the engine's button state with the raw key state beside it
    const DWORD now = GetTickCount();
    if (g_alertPadDiagLeft > 0 && now - g_alertPadDiagAt >= 250) {
        g_alertPadDiagAt = now;
        --g_alertPadDiagLeft;
        char buf[256]; buf[0] = 0;
        __try {
            uint32_t count = 0;
            const uint32_t table = PadDeviceTable(&count);
            for (uint32_t d = 0; table && d < count && d < 4; ++d) {
                const uint32_t dev = PadDevice(d);
                if (!dev) continue;
                uint16_t live = 0, prev = 0;
                for (int b = 0; b < 16; ++b) {
                    if (*reinterpret_cast<uint8_t*>(dev + 0x20 + b)) live |= static_cast<uint16_t>(1u << b);
                    if (*reinterpret_cast<uint8_t*>(dev + 0x10 + b)) prev |= static_cast<uint16_t>(1u << b);
                }
                char one[48];
                sprintf(one, "d%u live=%04X prev=%04X  ", d, live, prev);
                strncat_s(buf, sizeof(buf), one, _TRUNCATE);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
        Log("[dlc] alert pad: %sE=%d Y=%d", buf,
            (GetAsyncKeyState('E') & 0x8000) ? 1 : 0, (GetAsyncKeyState('Y') & 0x8000) ? 1 : 0);
    }

    // gameplay-mapping buttons held (names the index of the pressed key)
    uint32_t held = 0;
    __try {
        for (int b = 0; b < 17; ++b)
            if (PadGameplayMappingDown(b)) held |= 1u << b;
    } __except (EXCEPTION_EXECUTE_HANDLER) { held = 0; }
    if (held != g_alertHeldMask) {
        Log("[dlc] alert pad: gameplay-mapping buttons held = %05X (back watches index %d)", held, g_alertBackButton);
        g_alertHeldMask = held;
    }

    bool back = false;
    // Keyboard only: Button4 is also the pad's X, which must do nothing here. The pad shows up in the
    // device bytes and the keyboard never does, so a press the device bytes also report is ignored.
    __try { back = PadGameplayMappingDown(g_alertBackButton) && !PadAnyDown(g_alertBackButton); }
    __except (EXCEPTION_EXECUTE_HANDLER) { back = false; }
    const bool backEdge = back && !g_alertBackDown;
    g_alertBackDown = back;

    const bool edge = down && !g_alertElikaDown;
    g_alertElikaDown = down;
    if (backEdge && !edge) {
        Log("[dlc] alert: Back button (pad index %d) -> cancel", g_alertBackButton);
        page[24] = 0;
        AlertPress(page, ALERT_PRESS_CANCEL);
        return;
    }
    if (!edge) return;
    Log("[dlc] alert: Elika button (Button3) -> Load game");
    page[24] = 0;   // sub_ABF160's back latch: the page is closing
    AlertPress(page, 1);
}

// widget slot 19 (sub_C39A70): __thiscall(widget, a1, input, event), retn 0Ch
extern "C" char __fastcall AlertWidgetKeyDown(void* widget, void* /*edx*/, void* a1, void* input, void* event) {
    uint8_t* page = AlertOurPage();
    int index = -1;
    if (page) {
        __try { index = AlertIndexForInput(input); }
        __except (EXCEPTION_EXECUTE_HANDLER) { index = -1; }
    }
    if (index == ALERT_INPUT_IGNORE) return 1;
    if (index < 0)
        return reinterpret_cast<char (__thiscall*)(void*, void*, void*, void*)>(ADDR_WIDGET_KEYDOWN)(widget, a1, input, event);
    Log("[dlc] alert: input %08X on a button -> %s", AlertEventInput(input), AlertIndexName(index));
    page[24] = 0;   // sub_ABF160's back latch: the page is closing, sub_ABF1C0 must not act on the up
    AlertPress(page, index);
    return 1;
}

// page slot 14 (sub_ABF160): __thiscall(page, root, event), retn 8
extern "C" char __fastcall AlertPageKeyDown(uint8_t* page, void* /*edx*/, void* root, void* event) {
    int index = -1;
    __try {
        uint8_t* menus = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E808);
        if (page && menus && !menus[128] && AlertDescriptorIsOurs(AlertTopDescriptor(page)))
            index = AlertIndexForInput(event);
    } __except (EXCEPTION_EXECUTE_HANDLER) { index = -1; }
    if (index == ALERT_INPUT_IGNORE) return 1;
    if (index < 0)
        return reinterpret_cast<char (__thiscall*)(uint8_t*, void*, void*)>(ADDR_ALERT_PAGE_KEYDOWN)(page, root, event);
    Log("[dlc] alert: input %08X on the page -> %s", AlertEventInput(event), AlertIndexName(index));
    page[24] = 0;
    AlertPress(page, index);
    return 1;
}

extern "C" char __fastcall AlertListenerAccept(uint8_t* listener, void* /*edx*/, void* arg) {
    bool empty = false;
    __try {
        uint8_t* page = *reinterpret_cast<uint8_t**>(listener + 12);
        empty = page && !AlertTopDescriptor(page);
    } __except (EXCEPTION_EXECUTE_HANDLER) { empty = false; }
    if (empty) return 0;
    return reinterpret_cast<char (__thiscall*)(uint8_t*, void*)>(ADDR_ALERT_LISTENER_OK)(listener, arg);
}

extern "C" char __fastcall AlertListenerBack(uint8_t* listener, void* /*edx*/, void* arg) {
    uint8_t* page = nullptr;
    int action = 0;   // 0 retail, 1 swallow (empty stack), 2 cancel ours
    __try {
        page = *reinterpret_cast<uint8_t**>(listener + 12);
        if (page) {
            uint8_t* top = AlertTopDescriptor(page);
            action = !top ? 1 : AlertDescriptorIsOurs(top) ? 2 : 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { action = 0; }
    if (action == 1) return 0;
    if (action == 2) {
        Log("[dlc] alert: back on a button -> cancel");
        AlertPress(page, ALERT_PRESS_CANCEL);
        return 0;
    }
    return reinterpret_cast<char (__thiscall*)(uint8_t*, void*)>(ADDR_ALERT_LISTENER_BACK)(listener, arg);
}

// Focus. The GUI remembers each container's focused child per controller: container = element
// +0x34 (sub_C2E740), records are 60-byte entries at +84..+88 (+0 controller, +4 element); sub_C323D0
// reads, sub_C33B10 sets, sub_C33F00 clears. sub_C41DD0 restores the remembered child when a page
// gains focus. P_AlertTCR is shared by every TCR alert, so a focus left on button 1 would make the
// in-game quit alert (sub_69C0A0 case 3) default to "No"; clearing it alone leaves no button
// focused. Our alert unfocuses its button the retail way (sub_C33F00, as sub_6EDD40 does) and puts
// back the child the page remembered before.
static const uintptr_t ADDR_GUI_CLEAR_FOCUS = EXE(0x00C33F00);   // __thiscall(scope, uint8 controller), retn 4
static const int ALERT_FOCUS_MAX = 8;
static uint8_t*  g_alertFocusScope = nullptr;
static uint8_t*  g_alertFocusBtn[2] = { nullptr, nullptr };
static uint8_t   g_alertFocusCtrl[ALERT_FOCUS_MAX];
static uint32_t  g_alertFocusBefore[ALERT_FOCUS_MAX];
static int       g_alertFocusN = 0;
static bool      g_alertFocusPending = false;

static void SnapshotAlertFocus(uint8_t* page) {
    g_alertFocusScope = nullptr;
    g_alertFocusN = 0;
    g_alertFocusPending = false;
    if (!page) return;
    __try {
        g_alertFocusBtn[0] = *reinterpret_cast<uint8_t**>(page + 40);
        g_alertFocusBtn[1] = *reinterpret_cast<uint8_t**>(page + 44);
        uint8_t* scope = *reinterpret_cast<uint8_t**>(page + 20);
        if (!scope || IsBadReadPtr(scope, 92)) { Log("[dlc] alert focus: no page root (page+20=%p)", scope); return; }
        uint8_t* it  = *reinterpret_cast<uint8_t**>(scope + 84);
        uint8_t* end = *reinterpret_cast<uint8_t**>(scope + 88);
        if ((it || end) && (!it || end < it || (end - it) % 60 || end - it > 60 * ALERT_FOCUS_MAX ||
                            IsBadReadPtr(it, end - it))) {
            Log("[dlc] alert focus: page root %p has no focus records (+84=%p +88=%p)", scope, it, end);
            return;
        }
        for (; it && it < end && g_alertFocusN < ALERT_FOCUS_MAX; it += 60) {
            g_alertFocusCtrl[g_alertFocusN]   = it[0];
            g_alertFocusBefore[g_alertFocusN] = *reinterpret_cast<uint32_t*>(it + 4);
            Log("[dlc] alert focus: before, controller %u -> %08X", it[0], g_alertFocusBefore[g_alertFocusN]);
            ++g_alertFocusN;
        }
        g_alertFocusScope = scope;
        Log("[dlc] alert focus: page root %p, buttons %p / %p (+34=%08X), %d record(s)", scope,
            g_alertFocusBtn[0], g_alertFocusBtn[1],
            g_alertFocusBtn[0] ? *reinterpret_cast<uint32_t*>(g_alertFocusBtn[0] + 0x34) : 0, g_alertFocusN);
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_alertFocusScope = nullptr; Log("[dlc] alert focus: snapshot threw"); }
}

// called from MenuStateProbe: the alert is gone and no button is mid-dispatch
static void AlertFocusTick() {
    if (!g_alertFocusPending) return;
    g_alertFocusPending = false;
    uint8_t* scope = g_alertFocusScope;
    g_alertFocusScope = nullptr;
    if (!scope) return;
    uint8_t  ctrl[ALERT_FOCUS_MAX];
    uint32_t before[ALERT_FOCUS_MAX];
    int n = 0;
    __try {
        uint8_t* it  = *reinterpret_cast<uint8_t**>(scope + 84);
        uint8_t* end = *reinterpret_cast<uint8_t**>(scope + 88);
        if (it && (end < it || (end - it) % 60 || IsBadReadPtr(it, end - it))) {
            Log("[dlc] alert focus: page root %p records unreadable (+84=%p +88=%p)", scope, it, end);
            return;
        }
        for (; it && it < end && n < ALERT_FOCUS_MAX; it += 60) {
            const uint32_t now = *reinterpret_cast<uint32_t*>(it + 4);
            uint32_t was = 0;
            for (int i = 0; i < g_alertFocusN; ++i)
                if (g_alertFocusCtrl[i] == it[0]) was = g_alertFocusBefore[i];
            if (now == was) continue;   // our alert left it as it was
            Log("[dlc] alert focus: controller %u left on %08X, was %08X -- restoring", it[0], now, was);
            ctrl[n] = it[0];
            before[n++] = was;
        }
        for (int i = 0; i < n; ++i) {
            reinterpret_cast<void (__thiscall*)(uint8_t*, uint8_t)>(ADDR_GUI_CLEAR_FOCUS)(scope, ctrl[i]);
            if (!before[i]) continue;
            it  = *reinterpret_cast<uint8_t**>(scope + 84);
            end = *reinterpret_cast<uint8_t**>(scope + 88);
            for (; it && it < end; it += 60)
                if (it[0] == ctrl[i]) *reinterpret_cast<uint32_t*>(it + 4) = before[i];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert focus: restore threw"); }
}

// Glyphs. The alert page's init sub_AC0240 resolves the two button elements into page+40/+44 and
// casts their text components (dword_FA1344) into page+48/+52. The console writes its button glyph
// into that component (sub_82A25FD0 stores Control_button_N at +68; PC's has the same layout,
// sub_C3BC10 / sub_82A53268: +88 text, +72..+76).
// The default icons come from sub_694CD0 -> sub_6904C0 (ControlSchemeButton enum 0xE6DDBC:
// 0 Head, 1 Weapon, 2 Hand, 3 Leg -> "Button_1/3/4/2"); those are not registered in the menus,
// but PC_button_a/y_MapSpec are, in the page's set at page+16 (sub_C2D340: CRC32 of the name):
//     New game -> PC_button_a_MapSpec (A)      Load game -> PC_button_y_MapSpec (Y, Elika)
// Back has no icon. The components are used directly; sub_ABF2A0 is not valid on these elements.
struct AlertGlyphSave { uint32_t* slot; uint32_t before; };
static AlertGlyphSave g_alertGlyphSave[2];
static int            g_alertGlyphSaved = 0;

static uint32_t AlertResolveSpec(uint32_t set, const char* name) {
    if (!set) return 0;
    __try {
        typedef uint32_t (__cdecl *FindSpecFn)(uint32_t set, const char* name);
        return reinterpret_cast<FindSpecFn>(ADDR_FIND_MAPSPEC)(set, name);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static void AlertSetButtonGlyph(uint8_t* component, uint32_t want, const char* what) {
    if (!component || IsBadReadPtr(component, 0x48) || !want) return;
    uint32_t* slot = reinterpret_cast<uint32_t*>(component + 0x44);   // the console's +68
    if (IsBadWritePtr(slot, 4)) return;
    Log("[dlc] alert glyphs: %s component=%p +44=%08X -> %08X", what, component, *slot, want);
    if (*slot == want || g_alertGlyphSaved >= 2) return;
    DWORD old = 0;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return;
    g_alertGlyphSave[g_alertGlyphSaved].slot   = slot;
    g_alertGlyphSave[g_alertGlyphSaved].before = *slot;
    ++g_alertGlyphSaved;
    *slot = want;
    VirtualProtect(slot, 4, old, &old);
}

static void ApplyAlertGlyphs() {
    g_alertGlyphSaved = 0;
    __try {
        uint8_t* page = g_alertPage;
        if (!page) { Log("[dlc] alert glyphs: no alert page"); return; }
        const uint32_t set = *reinterpret_cast<uint32_t*>(page + 16);
        const uint32_t specA = AlertResolveSpec(set, "PC_button_a_MapSpec");
        const uint32_t specY = AlertResolveSpec(set, "PC_button_y_MapSpec");
        Log("[dlc] alert glyphs: page=%p set=%08X a=%08X y=%08X", page, set, specA, specY);
        AlertSetButtonGlyph(*reinterpret_cast<uint8_t**>(page + 48), specA, "new game");
        AlertSetButtonGlyph(*reinterpret_cast<uint8_t**>(page + 52), specY, "load game");
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] alert glyphs: faulted"); }
}

static void RestoreAlertGlyphs() {
    __try {
        for (int i = 0; i < g_alertGlyphSaved; ++i) {
            uint32_t* slot = g_alertGlyphSave[i].slot;
            if (!slot || IsBadWritePtr(slot, 4)) continue;
            DWORD old = 0;
            if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) continue;
            *slot = g_alertGlyphSave[i].before;
            VirtualProtect(slot, 4, old, &old);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    g_alertGlyphSaved = 0;
    g_alertPage = nullptr;
    if (g_alertFocusScope) g_alertFocusPending = true;   // every dismissal path comes through here
}

static void AlertPatchSlot(uintptr_t at, uintptr_t expect, void* to, const char* what) {
    uintptr_t* slot = reinterpret_cast<uintptr_t*>(at);
    if (*slot != expect) { Log("[dlc] alert: %s holds %08X, expected %08X -- NOT installed", what, *slot, expect); return; }
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &old)) { Log("[dlc] alert: %s VirtualProtect failed", what); return; }
    *slot = reinterpret_cast<uintptr_t>(to);
    VirtualProtect(slot, sizeof(*slot), old, &old);
    Log("[dlc] alert: %s -> %p", what, to);
}

// Diagnostic, read-only: pause-menu list build / clear (issue #25, the console "Option" rows).
// The main pause page's Init (vtable 0xD544A0 slot 38, sub_6A5780) appends four rows labelled 0..3;
// its Uninit (slot 39, sub_68E530) is the only thing that empties the list (this+88). An Init without
// the matching Uninit leaves 8 rows: 4..7 unlabelled ("Option"), row 4 opening DebugMenuHandler_m
// (pause state 4). The wrappers only log.
static const uintptr_t VT_PAUSE_INIT_SLOT   = EXE(0x00D54538);   // -> sub_6A5780
static const uintptr_t VT_PAUSE_UNINIT_SLOT = EXE(0x00D5453C);   // -> sub_68E530
static const uintptr_t ADDR_PAUSE_INIT      = EXE(0x006A5780);
static const uintptr_t ADDR_PAUSE_UNINIT    = EXE(0x0068E530);
static LONG g_pauseInits = 0, g_pauseUninits = 0;
