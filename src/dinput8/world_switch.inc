// mark PC_DLCWorld's world element as FUN_00c5c020 does (+0x29 = 1)
static bool MarkDlcWorldElement() {
    uintptr_t cm = *reinterpret_cast<uintptr_t*>(ADDR_DWORD_F38664);
    if (cm < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(cm), 0x18)) {
        Log("[dlc] start: ContentManager unavailable"); return false;
    }
    uintptr_t* entries = *reinterpret_cast<uintptr_t**>(cm + 8);
    uint32_t count = *reinterpret_cast<uint32_t*>(cm + 0xC) & 0x3FFF;
    if (!entries || count > 4096 || IsBadReadPtr(entries, count * 4)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uintptr_t entry = entries[i];
        if (entry < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(entry), 16)) continue;
        uintptr_t pkg = *reinterpret_cast<uintptr_t*>(entry);
        if (pkg < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(pkg), 0x28)) continue;
        const char* nm = *reinterpret_cast<const char* const*>(pkg + 0x10);
        if (reinterpret_cast<uintptr_t>(nm) < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(nm, 1)) continue;
        if (!strstr(nm, "DLC")) continue;
        uintptr_t* elems = *reinterpret_cast<uintptr_t**>(pkg + 0x18);
        uint32_t ec = *reinterpret_cast<uint32_t*>(pkg + 0x1C) & 0x3FFF;
        if (!elems || ec > 512 || IsBadReadPtr(elems, ec * 4)) continue;
        // Mark the package, not the element: PS3's FUN_00c5c020 writes handle->+0x29. On a
        // ContentPackage +0x28 is a flag byte (ctor sub_503D10 zeroes it); on a WorldContentElement2 it is a
        // reference pointer, and writing there corrupts it.
        uint8_t* pb = reinterpret_cast<uint8_t*>(pkg);
        uint8_t before = pb[0x29];
        pb[0x29] = 1;
        Log("[dlc] start: marked package \"%s\" %p  +0x28=%08x  +0x29 %02x -> 01",
            nm, pb, *reinterpret_cast<uint32_t*>(pb + 0x28), before);
        for (uint32_t j = 0; j < ec; ++j) {
            uintptr_t el = elems[j];
            if (el < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(el), 0x30)) continue;
            Log("[dlc] start:   element[%u]=%p vtable=%p +18=%08x +20=%08x (left untouched)",
                j, reinterpret_cast<void*>(el), *reinterpret_cast<void**>(el),
                *reinterpret_cast<uint32_t*>(el + 0x18), *reinterpret_cast<uint32_t*>(el + 0x20));
        }
        return true;
    }
    Log("[dlc] start: no DLC content package found");
    return false;
}

// The world and mission are chosen by name through CommandLineOptions (dword_F0E824).
// WinMain parses the built-in default line
//     "/world:POP0WORLD /fast /shadows:on ... /mission:pop0_root /startupmenu:on /localbigfile"
// then the process command line (or scimitar.ini [PC] COMMANDLINE). sub_4055E0 registers
// "world" -> sub_404330 and "mission" -> sub_4046F0, which store:
//     +0x798            world count (up to 10)
//     +0x79C + i*0x208  world name, 256 bytes
//     +0x9A0 + i*0x208  byte flag, (i == 0)
//     +0x450E           mission name, 256 bytes
// DataPC_DLCWorld.forge's datastream is named "DLCWorld".
static const uintptr_t ADDR_DWORD_F0E824   = EXE(0x00F0E824);   // CommandLineOptions singleton
static const uint32_t  OPT_WORLD_COUNT     = 0x798;
static const uint32_t  OPT_WORLD_NAME      = 0x79C;
static const uint32_t  OPT_WORLD_FLAG      = 0x9A0;
static const uint32_t  OPT_MISSION_NAME    = 0x450E;

static void LogWorldOptions(const char* when) {
    uint8_t* o = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E824);
    if (!o || IsBadReadPtr(o, OPT_MISSION_NAME + 0x100)) {
        Log("[dlc] world opts (%s): CommandLineOptions unavailable (%p)", when, o);
        return;
    }
    uint32_t n = *reinterpret_cast<uint32_t*>(o + OPT_WORLD_COUNT);
    Log("[dlc] world opts (%s): count=%u  world[0]=\"%.64s\"  flag=%u  mission=\"%.64s\"",
        when, n, reinterpret_cast<const char*>(o + OPT_WORLD_NAME),
        o[OPT_WORLD_FLAG], reinterpret_cast<const char*>(o + OPT_MISSION_NAME));
}

// Point the options at the DLC world, as `/world:DLCWorld` would. The options are global and
// sticky, so the retail values are restored whenever the main menu runs with no DLC launch pending.
static char     g_baseWorld[0x100]   = {0};
static char     g_baseMission[0x100] = {0};
static uint32_t g_baseWorldCount     = 0;
static uint8_t  g_baseWorldFlag      = 0;
static bool     g_baseWorldSaved     = false;

void SeedRetailBaseline() {
    if (g_baseWorldSaved) return;
    memset(g_baseWorld,   0, sizeof(g_baseWorld));
    memset(g_baseMission, 0, sizeof(g_baseMission));
    strcpy_s(g_baseWorld,   sizeof(g_baseWorld),   "POP0WORLD");
    strcpy_s(g_baseMission, sizeof(g_baseMission), "pop0_root");
    g_baseWorldCount = 1;
    g_baseWorldFlag  = 1;
    g_baseWorldSaved = true;
    Log("[dlc] world: retail baseline seeded (POP0WORLD / pop0_root)");
}

void RestoreBaseWorld() {
    if (!g_baseWorldSaved) return;
    __try {
        uint8_t* o = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E824);
        if (!o || IsBadReadPtr(o, OPT_MISSION_NAME + 0x100)) return;
        char* w = reinterpret_cast<char*>(o + OPT_WORLD_NAME);
        if (strcmp(w, g_baseWorld) == 0) return;          // already retail; stay quiet
        memcpy(o + OPT_WORLD_NAME,   g_baseWorld,   0x100);
        memcpy(o + OPT_MISSION_NAME, g_baseMission, 0x100);
        *reinterpret_cast<uint32_t*>(o + OPT_WORLD_COUNT) = g_baseWorldCount;
        o[OPT_WORLD_FLAG] = g_baseWorldFlag;
        Log("[dlc] world: restored retail launch options (world=\"%s\" mission=\"%s\")",
            g_baseWorld, g_baseMission);
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

static bool SelectDlcWorld() {
    uint8_t* o = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E824);
    if (!o || IsBadReadPtr(o, OPT_MISSION_NAME + 0x100)) return false;
    if (!g_baseWorldSaved) {
        // the retail pair is fixed (/world:POP0WORLD /mission:pop0_root); snapshotting the live values
        // would capture DLCWorld when DLC_BOOT_WORLD rewrote the command line
        memset(g_baseWorld,   0, sizeof(g_baseWorld));
        memset(g_baseMission, 0, sizeof(g_baseMission));
        strcpy_s(g_baseWorld,   sizeof(g_baseWorld),   "POP0WORLD");
        strcpy_s(g_baseMission, sizeof(g_baseMission), "pop0_root");
        g_baseWorldCount = 1;
        g_baseWorldFlag  = 1;
        g_baseWorldSaved = true;
        Log("[dlc] world: retail baseline = world=\"%s\" mission=\"%s\"",
            g_baseWorld, g_baseMission);
    }
    LogWorldOptions("before");
    memset(o + OPT_WORLD_NAME, 0, 0x100);
    strcpy_s(reinterpret_cast<char*>(o + OPT_WORLD_NAME), 0x100, "DLCWorld");
    *reinterpret_cast<uint32_t*>(o + OPT_WORLD_COUNT) = 1;
    o[OPT_WORLD_FLAG] = 1;

    // the mission root moves with the world: pop0_root -> DLC_Root
    memset(o + OPT_MISSION_NAME, 0, 0x100);
    strcpy_s(reinterpret_cast<char*>(o + OPT_MISSION_NAME), 0x100, "DLC_Root");
    LogWorldOptions("after");
    return true;
}

// clear PC_DLCWorld's world element (+0x29 = 0)
static bool UnmarkDlcWorldElement() {
    uintptr_t cm = *reinterpret_cast<uintptr_t*>(ADDR_DWORD_F38664);
    if (cm < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(cm), 0x18)) {
        return false;
    }
    uintptr_t* entries = *reinterpret_cast<uintptr_t**>(cm + 8);
    uint32_t count = *reinterpret_cast<uint32_t*>(cm + 0xC) & 0x3FFF;
    if (!entries || count > 4096 || IsBadReadPtr(entries, count * 4)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uintptr_t entry = entries[i];
        if (entry < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(entry), 16)) continue;
        uintptr_t pkg = *reinterpret_cast<uintptr_t*>(entry);
        if (pkg < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(reinterpret_cast<void*>(pkg), 0x28)) continue;
        const char* nm = *reinterpret_cast<const char* const*>(pkg + 0x10);
        if (reinterpret_cast<uintptr_t>(nm) < MIN_PLAUSIBLE_POINTER || IsBadReadPtr(nm, 1)) continue;
        if (!strstr(nm, "DLC")) continue;
        uint8_t* pb = reinterpret_cast<uint8_t*>(pkg);
        uint8_t before = pb[0x29];
        pb[0x29] = 0;
        Log("[dlc] unmark: package \"%s\" %p  +0x29 %02x -> 00", nm, pb, before);
        return true;
    }
    return false;
}

// point the options at the base game world, as retail startup does
static bool SelectBaseGameWorld() {
    uint8_t* o = *reinterpret_cast<uint8_t**>(ADDR_DWORD_F0E824);
    if (!o || IsBadReadPtr(o, OPT_MISSION_NAME + 0x100)) return false;
    LogWorldOptions("before (base)");
    memset(o + OPT_WORLD_NAME, 0, 0x100);
    strcpy_s(reinterpret_cast<char*>(o + OPT_WORLD_NAME), 0x100, "POP0WORLD");
    *reinterpret_cast<uint32_t*>(o + OPT_WORLD_COUNT) = 1;
    o[OPT_WORLD_FLAG] = 1;

    memset(o + OPT_MISSION_NAME, 0, 0x100);
    strcpy_s(reinterpret_cast<char*>(o + OPT_MISSION_NAME), 0x100, "pop0_root");
    LogWorldOptions("after (base)");
    return true;
}

// Runtime world switch: POP0WORLD for New Game, DLCWorld for the Epilogue.
//
// PC only loaded a world at boot (sub_407150). The console switches at runtime from the pregame:
//
//   X360 Bonus Content (key 0x14) -> mount content -> key 0x15:
//     enter  sub_82667F10 : loading screen (0xC0BA7B20), sub_826678B0(mgr, worldUid, ..)
//              sub_826678B0: if (current world uid != worldUid) sub_821E3888(worldUid, name, 0)
//                            -> sub_821D8440(worldMgr, uid, &handle, name, 0) = command 3, change world
//     update sub_826734A0 : pump the world commands until a world is current, then loader on,
//                           sub_82444330(worldList), prep(0), key 11 (new game) or key 9 (load)
//   X360 Load Game (key 8, sub_8264C548): a save with the package mounted goes through key 0x15
//   X360 key 0x17 (sub_82667B18): unmount, sub_826678B0(mgr, 0xBDF9C023 = POP0WORLD, -1), wait, menu
//
//   PC twins: sub_87AEF0(uid, &handle, 0) -> sub_87AC20(worldMgr dword_F382E8, .., 3); executor
//   sub_894BD0 case 3 unloads the current world and posts 7 (async load) + 2 (make current); the main
//   loop runs the queue every frame (sub_896C60 -> sub_895C50). Current world = sub_910730() =
//   sub_84D8D0() = last of worldMgr+72/+76; the loading enter sub_6D9C10 dereferences it unchecked.
//
// PC has no key 0x15, so the pregame transition hook holds a transition to key 11 (new game) or
// key 9 (load) whose world is not current, posts the change, shows the loading screen and skips the
// requesting state's update until the world is current; then it repeats the console's prep and lets
// the transition through. Deviation: the console pumps the world queue in its update; PC leaves it
// to its frame loop, because a blocking pump cannot see references the main thread resolves
// (sub_50C520).
static const uintptr_t ADDR_WORLD_MGR_PTR     = EXE(0x00F382E8);   // X360 dword_82E08710
static const uintptr_t ADDR_RELEASE_REF_5104A0 = EXE(0x005104A0);  // __thiscall(refMgr, handle) (+8 count)
static const uintptr_t ADDR_REF_MGR           = EXE(0x00E483B0);
static const uintptr_t ADDR_FIND_HANDLER      = EXE(0x00AB99D0);   // __stdcall(classHash)
static const uint32_t  HASH_LOADING_SCREEN    = 0xC0BA7B20u;  // PreGameLoadingScreenMenuHandler_m
static const uint32_t  HASH_LOAD_GAME_SCREEN  = 0xA8963292u;  // the Load Game handler (sub_6C6110)
static const uint32_t  WORLD_UID_POP0         = 0xBDF9C023u;
static const uint32_t  WORLD_UID_DLC          = 0x60AE0000u;
static const uint32_t  LOAD_SAVE_STATE_KEY    = 9;
static const uint32_t  IN_GAME_STATE_KEY      = 4;
static const uint32_t  LEAVE_SESSION_STATE_KEY = 5;           // X360 key 5 (sub_826432B0), PC sub_6C5B30
static const uint32_t  TITLE_STATE_KEY        = 2;

static void SaveLoadSetContext(int on);
static void DlcSessionWorldReset();
static void ResetPerWorldState(const char* why);   // defined with the world-epoch block
extern bool g_ourNewGame;
bool     g_epilogueLaunch = false;   // the pending new game is the Epilogue's
volatile LONG g_alertChoice = 0;     // alert answer waiting for the menu's exit animation: 1 New, 2 Load
bool     g_noWorldSwitch  = false;   // DLC_NO_WORLD_SWITCH
bool     g_sessionInGame  = false;   // pregame reached key 4 (in game); false on new game / load / menu
void*    g_pregameSm      = nullptr; // pregame state machine (state+4 of any pregame state)
uint8_t* g_pregameMgr     = nullptr; // pregame manager       (state+0x0C)

static uint32_t CurrentWorldUid() {
    __try {
        uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_WORLD_MGR_PTR);
        if (!mgr) return 0;
        uint32_t* h = *reinterpret_cast<uint32_t**>(mgr + 64);
        if (!h || IsBadReadPtr(h, 16)) return 0;
        return h[3];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// the console's test (sub_82181460: worldMgr+76 != 0) on PC: the current-world handle is this world,
// resolved, and on top of sub_910730's stack
static bool WorldReady(uint32_t uid, bool verbose = false) {
    __try {
        uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_WORLD_MGR_PTR);
        if (!mgr) return false;
        uint32_t* h = *reinterpret_cast<uint32_t**>(mgr + 64);
        uint32_t arr = *reinterpret_cast<uint32_t*>(mgr + 72);
        uint32_t n   = *reinterpret_cast<uint32_t*>(mgr + 76) & 0x3FFF;
        uint32_t top = (arr && n && !IsBadReadPtr(reinterpret_cast<void*>(arr), n * 4))
                     ? *reinterpret_cast<uint32_t*>(arr + 4 * (n - 1)) : 0;
        bool hok = h && !IsBadReadPtr(h, 16);
        if (verbose)
            Log("[world]   current handle=%p uid=%08x flags=%08x obj=%08x | stack n=%u top=%08x",
                h, hok ? h[3] : 0, hok ? h[2] : 0, hok ? h[0] : 0, n, top);
        if (!hok || h[3] != uid || !(h[2] & 0x10000000u) || !h[0]) return false;
        return top != 0 && top == h[0];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The load uses PC's boot sequence (sub_407150, non-flag path), not command 3: command 3's async
// load loses the race with its own delayed make-current (null world on the stack) and the world's
// dependent units never stream in. So post what boot posts:
//     sub_87AEB0(uid, 0, 1)      type 4: load the world (sub_516810) and register it (type 0)
//     sub_87AE90(&handle, 1)     type 2: make it current, byte 1 = unload the previous world
// The main loop executes the queue next frame (sub_896C60 -> sub_895C50).
//
// Player options across the switch: they live in the current world's POPPlayer (0x6944B2DE,
// PopGamePlayManager+352) and in the globals its setters write. Every world ships its own default
// POPPlayer, and the game's apply (sub_6D05B0, X360 sub_8265AF18) pushes it over the player's.
// The console keeps options in the profile, not the world. So the current POPPlayer's option block
// (+8..+75) is remembered every tick; after one of our switches it is written into the new
// POPPlayer, committed with sub_6C0B30 and applied with sub_6D05B0. DLC_NO_OPTIONS_CARRY disables it.
static bool     g_optionsCarryPending = false;     // set by PostWorldChange
static bool     g_noOptionsCarry = false;
static uint8_t  g_optBlock[76 - 8];
static uint32_t g_optFrom = 0;                     // POPPlayer the block was read from
static uint32_t g_optLastPP = 0;

static uint32_t CurrentPopPlayer() {
    // current world's PopGamePlayManager (sub_6C83E0) -> +352 POPPlayer handle
    const uint32_t gm = reinterpret_cast<uint32_t (__cdecl*)()>(EXE(0x006C83E0))();
    if (!gm) return 0;
    const uint32_t* h = *reinterpret_cast<uint32_t**>(gm + 352);
    if (!h || IsBadReadPtr(h, 12) || !(h[2] & 0x10000000u) || !h[0]) return 0;
    return h[0];
}

static void OptionsCarryTick() {
    if (g_noOptionsCarry) return;
    const uint32_t uid = CurrentWorldUid();
    if (!uid || !WorldReady(uid)) return;
    __try {
        const uint32_t pp = CurrentPopPlayer();
        if (!pp || IsBadWritePtr(reinterpret_cast<void*>(pp), 76)) return;
        if (pp != g_optLastPP) {
            g_optLastPP = pp;
            if (g_optionsCarryPending && g_optFrom) {   // the old world is gone by now: its address may be reused
                g_optionsCarryPending = false;
                uint8_t* p = reinterpret_cast<uint8_t*>(pp);
                const uint8_t tutBefore = p[57], invHBefore = p[62], invVBefore = p[74];
                memcpy(p + 8, g_optBlock, sizeof g_optBlock);
                reinterpret_cast<void (__thiscall*)(void*)>(EXE(0x006C0B30))(p);   // commit live -> stored
                reinterpret_cast<void (__thiscall*)(void*)>(EXE(0x006D05B0))(p);   // apply to the engine
                Log("[options] world %08x: POPPlayer %08x took the player's options from %08x "
                    "(tutorials %u -> %u, invert %u/%u -> %u/%u)", uid, pp, g_optFrom,
                    tutBefore, p[57], invHBefore, invVBefore, p[62], p[74]);
            } else {
                g_optionsCarryPending = false;
            }
        }
        memcpy(g_optBlock, reinterpret_cast<uint8_t*>(pp) + 8, sizeof g_optBlock);
        g_optFrom = pp;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 3) Log("[options] carry tick FAULTED (%08X)", GetExceptionCode());
    }
}

static void PostWorldChange(uint32_t uid) {
    typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
    typedef void      (__thiscall *ReleaseFn)(void* refMgr, uint32_t* handle);
    DlcSessionWorldReset();   // before the new world deserializes and records its addons
    g_optionsCarryPending = true;   // its POPPlayer will deserialize the world's default options
    g_optLastPP = 0;                // the next ready POPPlayer is the new world's (address may repeat)
    __try {
        uint32_t* h = reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(reinterpret_cast<void*>(ADDR_REF_MGR), uid, 0);
        reinterpret_cast<void (__cdecl*)(uint32_t, int, int)>(EXE(0x0087AEB0))(uid, 0, 1);
        reinterpret_cast<void (__cdecl*)(uint32_t**, char)>(EXE(0x0087AE90))(&h, 1);
        if (h && (InterlockedDecrement(reinterpret_cast<LONG*>(h + 2)) & 0xE0FFFFFF) == 0)
            reinterpret_cast<ReleaseFn>(ADDR_RELEASE_REF_5104A0)(reinterpret_cast<void*>(ADDR_REF_MGR), h);
        Log("[world] world load posted (boot sequence: load + make current, unload previous): %08x -> %08x",
            CurrentWorldUid(), uid);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] posting the world load FAULTED (%08X)", GetExceptionCode());
    }
}

// Step 1, in command 3's order (sub_894BD0 case 3 runs a type 2 with the null handle and byte 1
// before queueing the load): make no world current and unload the previous one (case 2 ->
// sub_93B660 + type 9). Loading DLCWorld while POP0WORLD is resident left DLC_Root, the mission
// items and the rule books unresolved. dword_E484CC holds the engine's null handle (uid 0).
static const uintptr_t ADDR_NULL_HANDLE_VAR = EXE(0x00E484CC);
static const uintptr_t ADDR_EXEC_FRAME      = EXE(0x00E44FC0);   // command executor frame counter
static bool g_switchLoadFirst = true;                       // load the new world, then drop the old (cfg DLC_SWITCH_UNLOAD_FIRST = old order)

static void PostWorldUnload() {
    __try {
        uint32_t before = CurrentWorldUid();
        reinterpret_cast<void (__cdecl*)(uint32_t**, char)>(EXE(0x0087AE90))(
            reinterpret_cast<uint32_t**>(ADDR_NULL_HANDLE_VAR), 1);
        Log("[world] world unload posted (command 3 step 1: null world current, unload previous): %08x", before);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] posting the world unload FAULTED (%08X)", GetExceptionCode());
    }
}

static uint32_t ExecFrame() {
    __try { return *reinterpret_cast<uint32_t*>(ADDR_EXEC_FRAME); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static uint32_t PendingBundleJobs() {   // sub_4EDAA0: dword_F312E0+504
    __try {
        uint32_t o = *reinterpret_cast<uint32_t*>(EXE(0x00F312E0));
        return o ? *reinterpret_cast<uint32_t*>(o + 504) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Boot's reference-manager mode. WinMain loads the boot world and runs the mission bootstrap
// (sub_4070A0) before sub_50FCE0(&dword_E483B0, 0), so the boot world binds in mode 1, where
// sub_513680 flags every loaded handle 0x10000000 at once. In mode 0 a loader-thread bind defers
// the flag to the commit (sub_50C520), and a runtime DLCWorld load left DuelPacks / DLC_Root /
// mission items unflagged (read as null). So the sync load runs in mode 1 (which also commits
// anything pending) and mode 0 returns once the world is current.
static bool g_switchNoBootRefMode = false;   // DLC_SWITCH_NO_BOOT_REFMODE
static bool g_refModeRaised = false;
static int  g_refModePrev   = 0;

static int RefMgrSetMode(int mode) {
    __try {
        int prev = reinterpret_cast<int (__thiscall*)(void*, int)>(EXE(0x0050FCE0))(
            reinterpret_cast<void*>(ADDR_REF_MGR), mode);
        Log("[world] reference manager mode %d -> %d (sub_50FCE0)", prev, mode);
        return prev;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] sub_50FCE0(%d) FAULTED (%08X)", mode, GetExceptionCode());
        return -1;
    }
}

static void RaiseBootRefMode() {
    if (g_switchNoBootRefMode || g_refModeRaised) return;
    int prev = RefMgrSetMode(1);
    if (prev < 0) return;
    g_refModePrev = prev;
    g_refModeRaised = true;
}

static void RestoreRefMode() {
    if (!g_refModeRaised) return;
    g_refModeRaised = false;
    RefMgrSetMode(g_refModePrev);
}

// Hold the five DLC rule books (DLC_Audio_Book, Voices, Combat_DLC -> SprintAttack, e2fd808a,
// DLCAchievementBook) across the load. DLCGraphAddon.Book is a load-on-demand handle with no count,
// so nothing references them after the load and the sweep (sub_50E2E0 -> sub_50C800 / sub_50C3E0)
// destroys them. At boot they survive only because sub_406EE0 requests them first. A plain counted
// handle; on-demand requests go to the wrong archive.
static const uint32_t kHeldDlcBookUids[5] = { 0xAB5D411Bu, 0xC2DA0070u, 0xB3244018u, 0xE2FD808Au, 0xE2DE000Fu };
static uint32_t* g_heldDlcBooks[5] = {};
static bool g_noHoldDlcBooks = false;   // DLC_NO_HOLD_RULEBOOKS

static void HoldDlcRuleBooks() {
    if (g_noHoldDlcBooks) return;
    typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
    for (int i = 0; i < 5; ++i) {
        if (g_heldDlcBooks[i]) continue;
        __try {
            uint32_t* h = reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(
                reinterpret_cast<void*>(ADDR_REF_MGR), kHeldDlcBookUids[i], 0);
            g_heldDlcBooks[i] = h;
            Log("[world] rule book %08x held across the world load: handle=%p obj=%08x flags=%08x",
                kHeldDlcBookUids[i], h, h ? h[0] : 0, h ? h[2] : 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[world] holding rule book %08x FAULTED (%08X)", kHeldDlcBookUids[i], GetExceptionCode());
        }
    }
}

static void ReleaseDlcRuleBooks() {
    typedef void (__thiscall *ReleaseFn)(void* refMgr, uint32_t* handle);
    int n = 0;
    for (int i = 0; i < 5; ++i) {
        uint32_t* h = g_heldDlcBooks[i];
        if (!h) continue;
        g_heldDlcBooks[i] = nullptr;
        __try {
            if ((InterlockedDecrement(reinterpret_cast<LONG*>(h + 2)) & 0xE0FFFFFF) == 0)
                reinterpret_cast<ReleaseFn>(ADDR_RELEASE_REF_5104A0)(reinterpret_cast<void*>(ADDR_REF_MGR), h);
            ++n;
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
    }
    if (n) Log("[world] released %d held DLC rule book handle(s)", n);
}

// DLC enemy models for an Epilogue save. The actor templates (DataPC_lod_dlc.forge) are requested
// on demand by the spawner; in a New Game earlier fights have loaded them, but a save at a later
// checkpoint skips those fights and the spawn fires with the template missing (no fight starts).
// So they are loaded and held during the save's loading screen. Deviation: the console streams
// them on demand. DLC_NO_PRELOAD_MODELS disables it.
static const uint32_t kPreloadModelUids[3] = { 0x65118002u /*Big_Defense*/, 0x28620445u /*Hunter*/,
                                               0x8DF08066u /*ACT_King_Cor*/ };
static uint32_t* g_heldModels[3] = {};
static bool  g_noPreloadModels = false;   // DLC_NO_PRELOAD_MODELS
static bool  g_noForcedReload  = false;   // DLC_NO_FORCED_RELOAD
static bool  g_modelsRequested = false;
static DWORD g_modelsSince     = 0;

static void HoldAndRequestDlcModels() {
    typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
    typedef char      (__cdecl *ReqFn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    for (int i = 0; i < 3; ++i) {
        const uint32_t uid = kPreloadModelUids[i];
        __try {
            if (!g_heldModels[i])
                g_heldModels[i] = reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(reinterpret_cast<void*>(ADDR_REF_MGR), uid, 0);
            uint32_t* h = g_heldModels[i];
            if (h && (h[2] & 0x10000000u) && h[0]) {
                Log("[world] DLC model %08x already resident (obj=%08x)", uid, h[0]);
                continue;
            }
            const int idx = reinterpret_cast<int (__cdecl*)(uint32_t)>(EXE(0x00915C30))(uid);   // fresh, never cached
            if (idx < 0) { Log("[world] DLC model %08x: no archive index -- not requested", uid); continue; }
            const char r = reinterpret_cast<ReqFn>(EXE(0x005167B0))(1, static_cast<uint32_t>(idx), 0, uid, EXE(0x00E484CC), 0, 0, 0);
            Log("[world] DLC model %08x requested from archive %d -> %d (handle %p)", uid, idx, r, h);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[world] DLC model %08x request FAULTED (%08X)", uid, GetExceptionCode());
        }
    }
}

static bool DlcModelsReady() {
    for (int i = 0; i < 3; ++i) {
        uint32_t* h = g_heldModels[i];
        if (!h) continue;
        __try { if (!(h[2] & 0x10000000u) || !h[0]) return false; }
        __except (EXCEPTION_EXECUTE_HANDLER) { }
    }
    return true;
}

static void ReleaseDlcModels() {
    typedef void (__thiscall *ReleaseFn)(void* refMgr, uint32_t* handle);
    int n = 0;
    for (int i = 0; i < 3; ++i) {
        uint32_t* h = g_heldModels[i];
        if (!h) continue;
        g_heldModels[i] = nullptr;
        __try {
            if ((InterlockedDecrement(reinterpret_cast<LONG*>(h + 2)) & 0xE0FFFFFF) == 0)
                reinterpret_cast<ReleaseFn>(ADDR_RELEASE_REF_5104A0)(reinterpret_cast<void*>(ADDR_REF_MGR), h);
            ++n;
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
    }
    if (n) Log("[world] released %d held DLC model handle(s)", n);
}

// X360 sub_82667F10: mgr+448 = sub_82A23F78(0xC0BA7B20); handler->vt[16](0.0, 1, 0).
// Off for save loads (cfg DLC_EARLY_LOADSCREEN): the instant show plus the engine's own transition
// shows the loading screen twice. New Game always uses it.
static bool g_earlyLoadScreen = false;  // cfg DLC_EARLY_LOADSCREEN sets it
static bool g_holdKeepLoadScreen = true;  // cfg DLC_NO_HOLD_LOADSCREEN clears it
static uint32_t g_loadingHandler = 0;   // the handler ShowLoadingScreen adopted, for the hold diag
static DWORD    g_pwtScreenLog   = 0;

// A held save load (key 9) leaves Load Game the way the key 8 exit does (sub_6C6110: mgr+0x1B8 =
// Load Game handler, handler->vt[17]) before the loading screen is shown. Otherwise the later key 8
// exit pops pages down to Load Game's (sub_ABD780 -> sub_AB9760), P_Loading with it, and the key 9
// enter (sub_6DF7E0) re-activates P_Loading, replaying its intro.
static void HideLoadGameScreen(uint8_t* mgr) {
    typedef void* (__stdcall *FindHandlerFn)(uint32_t classHash);
    typedef void  (__thiscall *HideFn)(void* self);
    __try {
        void* h = reinterpret_cast<FindHandlerFn>(ADDR_FIND_HANDLER)(HASH_LOAD_GAME_SCREEN);
        if (!h || !mgr) return;
        *reinterpret_cast<void**>(mgr + 0x1B8) = h;
        void** vt = *reinterpret_cast<void***>(h);
        reinterpret_cast<HideFn>(vt[17])(h);
        Log("[world] Load Game screen hidden before the held load (sub_6C6110, %p)", h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] hiding the Load Game screen FAULTED (%08X)", GetExceptionCode());
    }
}

static void ShowLoadingScreen(uint8_t* mgr, bool adoptAsCurrent) {
    typedef void* (__stdcall *FindHandlerFn)(uint32_t classHash);
    typedef void  (__thiscall *ShowFn)(void* self, float t, int replace, int layer);
    __try {
        void* h = reinterpret_cast<FindHandlerFn>(ADDR_FIND_HANDLER)(HASH_LOADING_SCREEN);
        if (!h) { Log("[world] loading screen handler not found"); return; }
        if (adoptAsCurrent && mgr) *reinterpret_cast<void**>(mgr + 0x1B8) = h;
        void** vt = *reinterpret_cast<void***>(h);
        reinterpret_cast<ShowFn>(vt[16])(h, 0.0f, 1, 0);
        g_loadingHandler = reinterpret_cast<uint32_t>(h);
        Log("[world] loading screen shown (%p%s, frame %u)", h, adoptAsCurrent ? ", adopted" : "",
            ExecFrame());
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] showing the loading screen FAULTED (%08X)", GetExceptionCode());
    }
}

// the picked save's name: sub_6CC910 stores handler+0xA0 into mgr+0x1C8; the load enter (sub_6DF5F0)
// reads **(char***)(mgr+0x1C8)
static const char* SelectedSaveName(uint8_t* mgr) {
    __try {
        if (!mgr) return nullptr;
        uint32_t p = *reinterpret_cast<uint32_t*>(mgr + 0x1C8);
        if (!p || IsBadReadPtr(reinterpret_cast<void*>(p), 4)) return nullptr;
        const char* nm = *reinterpret_cast<const char**>(p);
        if (!nm || IsBadStringPtrA(nm, 260)) return nullptr;
        return nm;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

struct PendingWorldTransition {
    void*    sm;
    uint8_t* mgr;
    uint32_t key;
    uint32_t world;
    bool     epilogue;
    bool     active;
    DWORD    since;
    DWORD    lastLog;
    int      phase;        // 0 = unloading the previous world, 1 = loading the new one
    uint32_t unloadFrame;  // executor frame the unload was posted on
    bool     leaving;      // X360 key 0x17: leaving the Epilogue for the menus (no loading screen)
};
static PendingWorldTransition g_pwt = {};

// Archive lookups (sub_915C30 -> sub_523E20 -> dword_F3335C's service) are only safe while a world
// is fully up: during teardown sub_518590 -> sub_509BD0 builds this = 0x50 from a NULL manager and
// faults (AV reading 0x78 at 0x449D39). Every archive call of ours is gated on this flag.
static volatile LONG g_archiveSafe = 0;

// Set when a page other than P_Loading is activated during a held transition (the new world's
// P_HUD ~600 ms into the hold displaces the loading screen). Re-asserted from PendingWorldTick, not
// from the probe, so the re-show cannot re-enter the activator.
static volatile LONG g_loadScreenDisplaced = 0;
static bool g_pwtRepaired = false;   // make-current re-posted for the current pending switch
static DWORD g_loadingWatchUntil = 0; // LoadingWatchTick logs until this tick count

// World of the save being loaded. The load state's update (sub_6E98F0, X360 sub_826732E8) goes to
// key 11 in the same world; that key 11 is not a new game and must not switch worlds.
static uint32_t g_loadSaveWorld = 0;

// Leaving the Epilogue: X360 pregame key 0x17 (records 0x8204B710 + 0x10*23).
// The console's in-game update sub_82643278 (PC sub_6C5B10) quits with
//     if (mgr+472)  -> mgr+477 ? key 0x17 : key 5          (PC: mgr+464 -> key 5, no +477 test)
// mgr+477 marks a session started from the Bonus Content package. Both keys reset the session
// (PC sub_6D9B90: sub_8462E0 + sub_840400(1) ...) and go to key 2 (mgr+468) or key 7 (menu), but 0x17
// first restores the base world:
//     enter  sub_82660D28 : clear 468/469/473/471/554, reset the session, 555 = 0
//     update sub_82668040 : once reset (554) and the world's tasks are idle (sub_82367808 = PC
//                           sub_8B9640) -> sub_82667B18: unmount, sub_826678B0(mgr, 0xBDF9C023, -1);
//                           555 = 1. Then, with POP0WORLD current and the loader idle, key 2 or 7.
//     exit   sub_8264D2F8 : clear 477/478, key 5's page cleanup (PC sub_6CC610).
// On PC entering key 5 with DLCWorld current stands in for mgr+477. Key 5's exit is held in
// TransitionGate, the world switches to POP0WORLD, and the exit resumes once it is current; key 5's
// update (sub_6C5B30) waits meanwhile. Deviations: the change is posted when key 5 asks to leave
// (mgr+465, after the reset); there is no package unmount (CM+888). DLC_NO_QUIT_UNLOAD disables it.
//
// The base mission root after switching back. At boot the mission bootstrap sub_4070A0 ->
// sub_406EE0 resolves /mission, requests its bundle and calls SetRootMission (sub_A88F30), which
// stops the current tree (vt[23]) and starts the root (vt[22]) against a loaded world. After the
// Epilogue the root comes back through DLCMissionAddon slot 13 (X360 sub_82189DB0), during the DLC
// world's unload and before POP0WORLD loads, so the base tree starts with no world and never again.
// PC's mission manager is process-global, so once POP0WORLD is current the root step runs again:
//     h = sub_513BC0(refMgr, bootRoot, 0); if (resolved) sub_A88F30(F0E86C+40, &h); release h.
// The root uid is the one recorded at boot; the bundle request is skipped (the root stays resident).
// DLC_NO_ROOT_RESTART disables it.
extern uint32_t g_bootRootUid;
static bool g_noRootRestart = false;

static void RestartBootMissionRoot(const char* why) {
    if (g_noRootRestart) return;
    if (!g_bootRootUid) { Log("[mission] %s: no boot mission root recorded -- nothing restarted", why); return; }
    typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
    typedef void      (__thiscall *ReleaseFn)(void* refMgr, uint32_t* handle);
    typedef void      (__thiscall *SetRootFn)(void* holder, uint32_t** pHandle);
    __try {
        const uint32_t mm = *reinterpret_cast<uint32_t*>(EXE(0x00F0E86C));      // MissionManager
        if (!mm) { Log("[mission] %s: no MissionManager", why); return; }
        uint32_t* h = reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(reinterpret_cast<void*>(ADDR_REF_MGR),
                                                                   g_bootRootUid, 0);
        if (h && (h[2] & 0x10000000u) && h[0]) {
            Log("[mission] %s: POP0WORLD is current -- restarting the boot mission root %08x "
                "(sub_406EE0's SetRootMission, with the world loaded)", why, g_bootRootUid);
            reinterpret_cast<SetRootFn>(EXE(0x00A88F30))(reinterpret_cast<void*>(mm + 40), &h);
        } else {
            Log("[mission] %s: boot mission root %08x is not resident -- not restarted", why, g_bootRootUid);
        }
        if (h && (InterlockedDecrement(reinterpret_cast<LONG*>(h + 2)) & 0xE0FFFFFF) == 0)
            reinterpret_cast<ReleaseFn>(ADDR_RELEASE_REF_5104A0)(reinterpret_cast<void*>(ADDR_REF_MGR), h);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[mission] %s: restarting the mission root FAULTED (%08X)", why, GetExceptionCode());
    }
}

static bool g_leaveEpilogue = false;    // our mgr+477: the session being left is the Epilogue's
static bool g_noQuitUnload  = false;    // DLC_NO_QUIT_UNLOAD

// Global scene entities across a world switch. GameBootstrap (dword_F0E868, X360 dword_82E02FF4)
// +0x18 holds the global scene entity unit (828d0377 in DataPC_lod.forge; includes the act 2 Ormazd
// portal trigger). The loading exit (PC sub_6C6230, X360 sub_82643728) adds them to the current world
// through sub_9876C0 (X360 sub_82407550) once, guarded by GameBootstrap+57. Per switch the console
// also:
//   1. clears +57 when leaving the Epilogue (X360 sub_82667B18 -> sub_823D3408);
//   2. adds them only when the current world is POP0WORLD (sub_82643728);
//   3. first detaches each entity's components from the old world (sub_82407550 ->
//      sub_821F0E90(c, el, 0)); otherwise the portal's Scene keeps a dead link and is never
//      re-activated (Scene+0xA8, slot 35 sub_8A4200; its update, slot 25 sub_8E3F40, checks it);
//   4. re-requests the unit after the switch (key 0x14 update sub_826734A0 -> sub_82444330). On PC it
//      is released (sub_9BFA40 = sub_8244EDC0) on the way back to POP0WORLD and the next loading
//      enter (sub_6D9C10 -> sub_9BA100) loads it fresh; its entities are in no world at that point.
// DLC_NO_COMPONENT_DETACH / DLC_NO_GLOBAL_UNIT_RELOAD disable 3 / 4.
static const uintptr_t ADDR_GAME_BOOTSTRAP      = EXE(0x00F0E868);
static const uintptr_t ADDR_ADD_GLOBAL_ENTITIES = EXE(0x009876C0);   // __thiscall(bootstrap)
static const uintptr_t ADDR_LOADEXIT_ADD_JMP    = EXE(0x006C62A5);   // sub_6C6230: jmp sub_9876C0
static const uintptr_t ADDR_RELEASE_GLOBAL_UNIT = EXE(0x009BFA40);   // __thiscall(bootstrap)
static bool g_noComponentDetach = false;
static bool g_noUnitReload      = false;

static void RearmGlobalSceneEntities(const char* why) {
    __try {
        uint8_t* gb = *reinterpret_cast<uint8_t**>(ADDR_GAME_BOOTSTRAP);
        if (!gb) return;
        Log("[world] %s: GameBootstrap+57 %u -> 0 (X360 sub_823D3408)", why, gb[57]);
        gb[57] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] %s: clearing GameBootstrap+57 FAULTED", why);
    }
}

static void ReleaseGlobalSceneUnit(const char* why) {
    if (g_noUnitReload) return;
    __try {
        uint8_t* gb = *reinterpret_cast<uint8_t**>(ADDR_GAME_BOOTSTRAP);
        uint32_t* h = gb ? *reinterpret_cast<uint32_t**>(gb + 0x18) : nullptr;
        if (!h) return;
        Log("[world] %s: releasing the global scene unit %08x (%s) -- the next loading enter loads it fresh "
            "(sub_9BFA40 = X360 sub_8244EDC0)", why, h[3], (h[2] & 0x10000000u) ? "resolved" : "unresolved");
        reinterpret_cast<void (__thiscall*)(void*)>(ADDR_RELEASE_GLOBAL_UNIT)(gb);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] %s: releasing the global scene unit FAULTED (%08X)", why, GetExceptionCode());
    }
}

// sub_821F0E90(c, &el, 0) for every element of c+16: c->vt[13](c), remove by value (last element
// moves into the slot), drop the list's reference. PC holds it on the handle's +8 counter (sub_45EF20;
// console +4) and drops it with sub_5104A0. A handle already at count 0 / no flags has nothing to drop.
static int DetachOneComponent(uint32_t c) {
    int n = 0;
    __try {
        uint32_t* list = reinterpret_cast<uint32_t*>(c + 16);   // {array, packed count}
        for (uint32_t i = 0; list[0] && i < (list[1] & 0x3FFF); ++i) {
            uint32_t* el = reinterpret_cast<uint32_t*>(reinterpret_cast<uint32_t*>(list[0])[i]);
            void** vt = *reinterpret_cast<void***>(c);
            reinterpret_cast<void (__thiscall*)(uint32_t)>(vt[13])(c);
            uint32_t* a = reinterpret_cast<uint32_t*>(list[0]);
            const uint32_t cnt = list[1] & 0x3FFF;
            for (uint32_t j = 0; j < cnt; ++j) {
                if (a[j] != reinterpret_cast<uint32_t>(el)) continue;
                a[j] = a[cnt - 1];
                list[1] = (list[1] & ~0x3FFFu) | (cnt - 1);
                if (el && (el[2] & 0x00FFFFFF) != 0 &&
                    (InterlockedDecrement(reinterpret_cast<LONG*>(el + 2)) & 0xE0FFFFFF) == 0)
                    reinterpret_cast<void (__thiscall*)(void*, uint32_t*)>(ADDR_RELEASE_REF_5104A0)(
                        reinterpret_cast<void*>(ADDR_REF_MGR), el);
                ++n;
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] detach: component %08x FAULTED -- left as is", c);
    }
    return n;
}

static void DetachGlobalEntityComponents(void* bootstrap) {
    __try {
        uint8_t* gb = static_cast<uint8_t*>(bootstrap);
        if (!gb || gb[57]) return;                                   // sub_9876C0 is not going to add them
        uint32_t* h = *reinterpret_cast<uint32_t**>(gb + 0x18);
        if (!h || !(h[2] & 0x10000000u) || !h[0]) return;
        const uint32_t unit = h[0];
        const uint32_t arr  = *reinterpret_cast<uint32_t*>(unit + 8);
        const uint32_t n    = *reinterpret_cast<uint32_t*>(unit + 12);
        const uint8_t* cls  = reinterpret_cast<const uint8_t*>(reinterpret_cast<uint32_t (__cdecl*)()>(EXE(0x008405B0))());
        int ents = 0, links = 0;
        for (uint32_t i = 0; arr && i < n; ++i) {
            uint32_t* eh = *reinterpret_cast<uint32_t**>(arr + 4 * i);
            if (!eh || !(eh[2] & 0x10000000u) || !eh[0]) continue;
            const uint32_t ent = eh[0];
            void** vt = *reinterpret_cast<void***>(ent);             // sub_9876C0's own class check
            const uint8_t* d = reinterpret_cast<const uint8_t*>(reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(vt[5])(ent));
            if (*reinterpret_cast<const uint16_t*>(d + 0x64) < *reinterpret_cast<const uint16_t*>(cls + 0x64) ||
                *reinterpret_cast<const uint16_t*>(d + 0x66) > *reinterpret_cast<const uint16_t*>(cls + 0x66)) continue;
            const uint32_t comps = *reinterpret_cast<uint32_t*>(ent + 128);
            const uint32_t cn    = *reinterpret_cast<uint32_t*>(ent + 132) & 0x3FFF;
            int k = 0;
            for (uint32_t ci = 0; comps && ci < cn; ++ci) {
                const uint32_t c = *reinterpret_cast<uint32_t*>(comps + 4 * ci);
                if (c) k += DetachOneComponent(c);
            }
            if (k) { ++ents; links += k; }
        }
        if (links)
            Log("[world] loading exit: detached %d stale component link(s) on %d global entities "
                "(X360 sub_82407550 -> sub_821F0E90)", links, ents);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[world] loading exit: detaching the global entities' components FAULTED (%08X)", GetExceptionCode());
    }
}

// reached by sub_6C6230's tail jump (ecx = GameBootstrap, return to sub_6C6230's caller)
extern "C" void __fastcall LoadExitAddGlobalEntities(void* bootstrap) {
    if (CurrentWorldUid() != WORLD_UID_POP0) return;                 // X360 sub_82643728
    if (!g_noComponentDetach) DetachGlobalEntityComponents(bootstrap);
    reinterpret_cast<void (__thiscall*)(void*)>(ADDR_ADD_GLOBAL_ENTITIES)(bootstrap);
}

static void PatchLoadExitGlobalEntities() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_LOADEXIT_ADD_JMP);
    int32_t rel = 0;
    memcpy(&rel, p + 1, 4);
    if (p[0] != 0xE9 || ADDR_LOADEXIT_ADD_JMP + 5 + rel != ADDR_ADD_GLOBAL_ENTITIES) {
        Log("[world] loading exit: 0x%08X is not `jmp sub_9876C0` -- global entities NOT handled", ADDR_LOADEXIT_ADD_JMP);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    const int32_t nrel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&LoadExitAddGlobalEntities) -
                                              (ADDR_LOADEXIT_ADD_JMP + 5));
    memcpy(p + 1, &nrel, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    Log("[world] loading exit: global scene entities handled per world (X360 sub_82643728 / sub_82407550)");
}

// Distortion pass cached texture entry. sub_4BF210 (X360 sub_828EA8F8) renders its pre-pass before
// refreshing this+100 (the DistortionMap's entry in the texture cache dword_F2FCC8, sub_4B0FE0 at
// 0x4BF598). X360 stores the texture address there; PC stores a heap cache entry that sub_4977E0
// dereferences. When an Epilogue session unloads that texture, the entry is freed and reused, and
// SetTexture crashes. So when the cache frees entries (sub_4A71B0 per texture id, except external
// sources (src -1), and sub_4A7280 for the whole cache) and one is the pass's +100, it is cleared;
// a null entry binds no texture and the pass refreshes +100 right after.
static const uintptr_t ADDR_DISTORTION_PASS = EXE(0x004BF210);   // sub esp,1Ch / push ebp / push esi
static const uintptr_t ADDR_TEXCACHE_REMOVE = EXE(0x004A71B0);   // sub esp,8 / push ebp / push edi
static const uintptr_t ADDR_TEXCACHE_FLUSH  = EXE(0x004A7280);   // sub esp,0Ch / push ebp / mov ebp,ecx
static const uint32_t  TEXCACHE             = EXE(0x00F2FCC8);
static uintptr_t g_retDistortionPass = ADDR_DISTORTION_PASS + 5;
static uintptr_t g_retTexcacheRemove = ADDR_TEXCACHE_REMOVE + 5;
static uintptr_t g_retTexcacheFlush  = ADDR_TEXCACHE_FLUSH + 6;
static volatile uint32_t g_distortionPass = 0;               // sub_4BF210's this

static void ClearDistortionEntry(uint32_t entry, const char* why) {
    const uint32_t dp = g_distortionPass;
    if (!dp || !entry) return;
    uint32_t* slot = reinterpret_cast<uint32_t*>(dp + 100);
    if (*slot != entry) return;
    *slot = 0;
    Log("[world] %s frees texture-cache entry %08x -- cleared from the distortion pass", why, entry);
}

extern "C" void __cdecl OnTexcacheRemove(uint32_t cache, uint32_t id) {
    __try {
        if (cache != TEXCACHE || !g_distortionPass) return;
        const uint32_t* C = reinterpret_cast<const uint32_t*>(cache);
        if (!id || id - 1 >= C[8]) return;                                     // sub_4A71B0's own bound
        if (reinterpret_cast<const uint32_t*>(C[7])[id - 1] == 0xFFFFFFFFu) return;   // not freed
        for (int k = 0; k < 4; ++k)
            ClearDistortionEntry(reinterpret_cast<const uint32_t*>(C[10 + 3 * k])[id - 1], "texture cache remove");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

extern "C" void __cdecl OnTexcacheFlush(uint32_t cache) {
    __try {
        const uint32_t dp = g_distortionPass;
        if (cache == TEXCACHE && dp) ClearDistortionEntry(*reinterpret_cast<uint32_t*>(dp + 100), "texture cache flush");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void DistortionPassHook() {
    __asm {
        mov  g_distortionPass, ecx
        sub  esp, 1Ch
        push ebp
        push esi
        jmp  [g_retDistortionPass]
    }
}

__declspec(naked) void TexcacheRemoveHook() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+28h]          // id (pushad 32 + pushfd 4, return address, arg_0)
        push ecx                          // the cache
        call OnTexcacheRemove
        add  esp, 8
        popfd
        popad
        sub  esp, 8
        push ebp
        push edi
        jmp  [g_retTexcacheRemove]
    }
}

__declspec(naked) void TexcacheFlushHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call OnTexcacheFlush
        add  esp, 4
        popfd
        popad
        sub  esp, 0Ch
        push ebp
        mov  ebp, ecx
        jmp  [g_retTexcacheFlush]
    }
}

static bool PatchEntryJump(uintptr_t at, const uint8_t* pro, int len, void* hook, const char* what) {
    uint8_t* p = reinterpret_cast<uint8_t*>(at);
    if (memcmp(p, pro, len) != 0) { Log("[world] %s: unexpected bytes at 0x%08X -- NOT installed", what, at); return false; }
    DWORD old;
    if (!VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    p[0] = 0xE9;
    *reinterpret_cast<int32_t*>(p + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (at + 5));
    for (int i = 5; i < len; ++i) p[i] = 0x90;
    VirtualProtect(p, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, len);
    return true;
}

static void PatchDistortionEntryGuard() {
    static const uint8_t kPass[5]   = { 0x83, 0xEC, 0x1C, 0x55, 0x56 };
    static const uint8_t kRemove[5] = { 0x83, 0xEC, 0x08, 0x55, 0x57 };
    static const uint8_t kFlush[6]  = { 0x83, 0xEC, 0x0C, 0x55, 0x8B, 0xE9 };
    // cache hooks first; the pass hook alone would only record a pointer
    if (!PatchEntryJump(ADDR_TEXCACHE_REMOVE, kRemove, 5, &TexcacheRemoveHook, "distortion guard (sub_4A71B0)")) return;
    if (!PatchEntryJump(ADDR_TEXCACHE_FLUSH, kFlush, 6, &TexcacheFlushHook, "distortion guard (sub_4A7280)")) return;
    if (!PatchEntryJump(ADDR_DISTORTION_PASS, kPass, 5, &DistortionPassHook, "distortion guard (sub_4BF210)")) return;
    Log("[world] distortion guard installed: the pass's cached texture-cache entry is cleared when the cache frees it");
}

// Epilogue load mute. The base game's level sounds stay silent until the white fade-in; the
// Epilogue's switch lets ambience through during the loading screen. While loading into DLCWorld the
// four mixer buses are held at -96 dB, and at pregame key 4 (fade-in) they ramp back over ~1 s.
// Mixer = *dword_F381A4 (sub_8A4E50): +0x0C bus handles[4], +0x1C per-bus skip bytes, +0x28 gains
// in dB[4]. Only the live volume changes (sub_C6F610(handle, dB)); stored gains are untouched.
// DLC_NO_LOAD_MUTE disables it.
static const uintptr_t ADDR_MIXER_PTR   = EXE(0x00F381A4);
static const uintptr_t ADDR_SOUND_ON    = EXE(0x00E9DA51);
static const uintptr_t ADDR_SET_BUS_VOL = EXE(0x00C6F610);   // cdecl(int handle, float dB)
static bool  g_noLoadMute   = false;
static int   g_loadMute     = 0;       // 0 off, 1 muted (loading), 2 ramping back
static DWORD g_loadMuteRamp = 0;       // ramp start tick
static void SetBusesDb(bool silent, float frac) {
    __try {
        if (!*reinterpret_cast<uint8_t*>(ADDR_SOUND_ON)) return;
        uint8_t* mx = *reinterpret_cast<uint8_t**>(ADDR_MIXER_PTR);
        if (!mx || IsBadReadPtr(mx, 0x38)) return;
        for (int bus = 0; bus < 4; ++bus) {
            if (mx[0x1C + bus]) continue;                        // the engine suppresses this bus itself
            int   h    = *reinterpret_cast<int*>(mx + 0x0C + 4 * bus);
            float gain = *reinterpret_cast<float*>(mx + 0x28 + 4 * bus);
            if (!h) continue;
            float db = gain;
            if (silent) db = -96.0f;
            else if (frac < 1.0f) {
                // ramp in amplitude, not dB: from silence up to the player's level
                float amp = powf(10.0f, gain / 20.0f) * frac;
                db = amp <= 0.0000158f ? -96.0f : 20.0f * log10f(amp);
                if (db < -96.0f) db = -96.0f;
            }
            reinterpret_cast<void (__cdecl*)(int, float)>(ADDR_SET_BUS_VOL)(h, db);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void LoadMuteBegin(const char* why) {
    if (g_noLoadMute) return;
    if (g_loadMute != 1) Log("[audio] load mute ON (%s)", why);
    g_loadMute = 1;
    SetBusesDb(true, 0.0f);
}
static void LoadMuteRelease(bool ramp) {
    if (!g_loadMute) return;
    if (ramp && g_loadMute == 1) { g_loadMute = 2; g_loadMuteRamp = GetTickCount(); Log("[audio] load mute: gameplay started -- ramping back in"); return; }
    if (!ramp) { g_loadMute = 0; SetBusesDb(false, 1.0f); Log("[audio] load mute OFF"); }
}
// every frame: keep the buses silent while loading (the engine may re-apply volumes), or ramp
static void LoadMuteTick() {
    if (g_loadMute == 1) { SetBusesDb(true, 0.0f); return; }
    if (g_loadMute == 2) {
        DWORD t = GetTickCount() - g_loadMuteRamp;
        if (t >= 1000) { g_loadMute = 0; SetBusesDb(false, 1.0f); Log("[audio] load mute OFF (ramp done)"); }
        else SetBusesDb(false, t / 1000.0f);
    }
}

static bool LeaveEpilogueGate(void* sm, uint32_t key) {
    const uint32_t want = WORLD_UID_POP0;
    if (g_pwt.active && g_pwt.leaving && g_pwt.key == key) {
        if (!WorldReady(want)) return false;             // still switching
        Log("[world] key 0x17: POP0WORLD current after %u ms -- leaving for key %u",
            GetTickCount() - g_pwt.since, key);
        g_pwt.active = false; g_pwt.leaving = false;
        g_leaveEpilogue = false;
        ReleaseGlobalSceneUnit("key 0x17");
        RestartBootMissionRoot("key 0x17");
        return true;
    }
    const uint32_t cur = CurrentWorldUid();
    if (cur == want && WorldReady(want)) { g_leaveEpilogue = false; return true; }
    g_modelsRequested = false;
    g_pwt.sm       = sm;
    g_pwt.mgr      = g_pregameMgr;
    g_pwt.key      = key;
    g_pwt.world    = want;
    g_pwt.epilogue = false;
    g_pwt.leaving  = true;
    g_pwt.active   = true;
    g_pwt.since    = GetTickCount();
    g_pwt.lastLog  = g_pwt.since;
    g_pwtRepaired  = false;
    Log("[world] key 0x17 (X360 sub_82668040): the Epilogue session was quit -- holding key %u and "
        "switching %08x -> POP0WORLD (sub_826678B0(mgr, 0xBDF9C023, -1))", key, cur);
    __try { UnmarkDlcWorldElement(); } __except (EXCEPTION_EXECUTE_HANDLER) { }
    ReleaseDlcRuleBooks();
    ReleaseDlcModels();
    RearmGlobalSceneEntities("key 0x17");
    if (g_switchLoadFirst || cur == 0) {
        g_pwt.phase = 1;
        RaiseBootRefMode();
        PostWorldChange(want);
    } else {
        g_pwt.phase = 0;
        g_pwt.unloadFrame = ExecFrame();
        PostWorldUnload();
    }
    return false;
}

extern DWORD g_mstateDumpAt;   // MISSION STATE SNAPSHOT (defined with MissionWatchTick)

extern "C" bool __cdecl TransitionGate(void* sm, uint32_t key) {
    if (!sm || sm != g_pregameSm) return true;          // only the pregame machine
    if (key == NEW_GAME_STATE_KEY || key == LOAD_SAVE_STATE_KEY ||
        key == static_cast<uint32_t>(MAIN_MENU_STATE_KEY))
        g_sessionInGame = false;                         // loading or back in the menus
    if (key == IN_GAME_STATE_KEY) {                      // a game session has started
        LoadMuteRelease(true);
        g_mstateDumpAt = GetTickCount() + 5000;           // MISSION STATE SNAPSHOT (diagnostic)
        g_sessionInGame = true;
        g_epilogueLaunch = false;
        g_loadSaveWorld = 0;
        SaveLoadSetContext(-1);
        return true;
    }
    if (key == LEAVE_SESSION_STATE_KEY) {                // X360 sub_82643278: +477 ? key 0x17 : key 5
        g_leaveEpilogue = !g_noWorldSwitch && !g_noQuitUnload && CurrentWorldUid() == WORLD_UID_DLC;
        if (g_leaveEpilogue)
            Log("[world] leaving the session with DLCWorld current -- key 5 takes key 0x17's world switch");
        return true;
    }
    if (key == static_cast<uint32_t>(MAIN_MENU_STATE_KEY)) {
        g_epilogueLaunch = false; g_loadSaveWorld = 0;
        LoadMuteRelease(false);
        InterlockedExchange(&g_alertChoice, 0);           // a fresh menu has no answer pending
    }
    if (g_leaveEpilogue &&
        (key == static_cast<uint32_t>(MAIN_MENU_STATE_KEY) || key == TITLE_STATE_KEY))
        return LeaveEpilogueGate(sm, key);
    if (key != NEW_GAME_STATE_KEY && key != LOAD_SAVE_STATE_KEY) return true;
    if (g_noWorldSwitch) return true;

    uint32_t want = WORLD_UID_POP0;
    if (key == NEW_GAME_STATE_KEY) {
        if (g_loadSaveWorld) {
            want = g_loadSaveWorld;                      // continuing a loaded save, not a new game
            Log("[world] transition 11 follows a save load -- staying in the save's world %08x", want);
        } else {
            want = g_epilogueLaunch ? WORLD_UID_DLC : WORLD_UID_POP0;
        }
    } else {
        const char* nm = SelectedSaveName(g_pregameMgr);
        const char* dot = nm ? strrchr(nm, '.') : nullptr;
        want = (dot && dot[1] == 'X') ? WORLD_UID_DLC : WORLD_UID_POP0;
        g_loadSaveWorld = want;
    }

    if (want == WORLD_UID_DLC) EpilogueHooks(true, "a transition to DLCWorld starts");
    if (want == WORLD_UID_DLC) LoadMuteBegin(key == NEW_GAME_STATE_KEY ? "Epilogue new game" : "Epilogue save load");
    uint32_t cur = CurrentWorldUid();
    if (g_pwt.active && !g_pwt.leaving && g_pwt.key == key && g_pwt.world == want) {
        if (!WorldReady(want)) return false;             // still switching
        Log("[world] transition %u released: world %08x is current", key, want);
        g_pwt.active = false;
        if (want == WORLD_UID_POP0) RestartBootMissionRoot("switch to POP0WORLD");
        if (want == WORLD_UID_POP0) EpilogueHooks(false, "POP0WORLD is current again");
        g_loadingWatchUntil = GetTickCount() + 180000;
        return true;
    }
    // The console (sub_826678B0) compares only the uid. On PC a DLCWorld restart can leave the handle
    // equal to `want` with no world object on the stack; the load then finishes into no world and
    // sub_6E9470 faults on sub_6C83E0() == null (0x6E948A). Same uid counts only when ready.
    InterlockedExchange(&g_logFlushNow, 1);
    Log("[world] transition %u wants %08x: current=%08x ready=%d", key, want, cur, WorldReady(want) ? 1 : 0);
    WorldReady(want, true);
    InterlockedExchange(&g_logFlushNow, 0);
    // an Epilogue save load always rebuilds DLCWorld, like a New Game. DLC_NO_FORCED_RELOAD disables it
    const bool forceReload = key == LOAD_SAVE_STATE_KEY && want == WORLD_UID_DLC && cur == want &&
                             !g_noForcedReload;
    if (forceReload) {
        Log("[world] Epilogue save load: DLCWorld is still current from an earlier session -- rebuilding it");
        ReleaseDlcRuleBooks();
        ReleaseDlcModels();
    } else if (cur == want && WorldReady(want)) {
        if (want == WORLD_UID_POP0) EpilogueHooks(false, "the base world is current -- retail behaviour");
        return true;                                     // already there -- retail behaviour
    }
    g_modelsRequested = false;

    g_pwt.sm       = sm;
    g_pwt.mgr      = g_pregameMgr;
    g_pwt.key      = key;
    g_pwt.world    = want;
    g_pwt.epilogue = g_epilogueLaunch;
    g_pwt.leaving  = false;
    g_pwt.active   = true;
    g_pwt.since    = GetTickCount();
    g_pwt.lastLog  = g_pwt.since;
    g_pwtRepaired  = false;
    Log("[world] transition %u needs world %08x (%s) but %08x is current -- holding it and switching",
        key, want, want == WORLD_UID_DLC ? "DLCWorld" : "POP0WORLD", cur);
    __try {
        if (want == WORLD_UID_DLC) MarkDlcWorldElement(); else UnmarkDlcWorldElement();
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    // Adopt the loading handler as the manager's current menu (mgr+0x1B8) on both paths; without it
    // the save-load path draws the old state with no page (black) for the ~610 ms hold. A save load
    // does the engine's key 8 exit and key 9 enter's adopt + show in one frame.
    // DLC_NO_EARLY_LOADSCREEN restores the New-Game-only behaviour.
    if (key == LOAD_SAVE_STATE_KEY) HideLoadGameScreen(g_pregameMgr);
    ShowLoadingScreen(g_pregameMgr, g_earlyLoadScreen || key == NEW_GAME_STATE_KEY ||
                                    key == LOAD_SAVE_STATE_KEY);
    if (want != WORLD_UID_DLC) { ReleaseDlcRuleBooks(); ReleaseDlcModels(); }   // let them go with DLCWorld
    if (want == WORLD_UID_POP0) {
        RearmGlobalSceneEntities("switch to POP0WORLD");
        if (cur == WORLD_UID_DLC) ReleaseGlobalSceneUnit("switch DLCWorld -> POP0WORLD");
    }
    if (g_switchLoadFirst || cur == 0) {
        g_pwt.phase = 1;
        if (want == WORLD_UID_DLC) HoldDlcRuleBooks();
        RaiseBootRefMode();
        PostWorldChange(want);
    } else {
        g_pwt.phase = 0;
        g_pwt.unloadFrame = ExecFrame();
        PostWorldUnload();
    }
    return false;
}

// Diagnostic, read-only: the loading state (key 11 update sub_6CCA60) goes in-game once the loading
// handler's +158 is set by sub_6E77A0 when sub_6CBF40 holds: on-demand queue (F0E82C+48) empty,
// sub_4EDAA0 false (F312E0+504 == 0), handler+160 countdown done, the current world's task list
// (sub_8B9640(sub_8ADBC0()), +380 sentinel) all in state 6/7/8, and F38194+52 <= 0. Logged every 2 s
// for 3 minutes after a held transition is released.

static void LoadingWatchTick() {
    if (!g_loadingWatchUntil) return;
    DWORD now = GetTickCount();
    if (now > g_loadingWatchUntil) { g_loadingWatchUntil = 0; Log("[loadwatch] stopped"); return; }
    static DWORD s_next = 0;
    if (now < s_next) return;
    s_next = now + 2000;
    __try {
        uint32_t lod  = *reinterpret_cast<uint32_t*>(EXE(0x00F0E82C));
        uint32_t defq = lod ? (*reinterpret_cast<uint32_t*>(lod + 48) & 0x3FFF) : 0xFFFF;
        uint32_t busyObj = *reinterpret_cast<uint32_t*>(EXE(0x00F312E0));
        uint32_t busy = busyObj ? *reinterpret_cast<uint32_t*>(busyObj + 504) : 0xFFFFFFFF;
        uint32_t f194 = *reinterpret_cast<uint32_t*>(EXE(0x00F38194));
        int8_t   pend = f194 ? static_cast<int8_t>(*reinterpret_cast<uint8_t*>(f194 + 52)) : 99;
        uint32_t mgr  = *reinterpret_cast<uint32_t*>(ADDR_WORLD_MGR_PTR);
        uint32_t arr  = mgr ? *reinterpret_cast<uint32_t*>(mgr + 72) : 0;
        uint32_t n    = mgr ? (*reinterpret_cast<uint32_t*>(mgr + 76) & 0x3FFF) : 0;
        uint32_t top  = (arr && n) ? *reinterpret_cast<uint32_t*>(arr + 4 * (n - 1)) : 0;
        uint32_t w40  = top ? *reinterpret_cast<uint32_t*>(top + 40) : 0;
        uint32_t w40vt = w40 ? *reinterpret_cast<uint32_t*>(w40) : 0;
        Log("[loadwatch] deferredQ=%u busy(F312E0+504)=%u F38194+52=%d | world uid=%08x top=%08x "
            "top+40=%08x vt=%08x", defq, busy, pend, CurrentWorldUid(), top, w40, w40vt);
        if (w40 && !IsBadReadPtr(reinterpret_cast<void*>(w40), 400)) {
            uint32_t sentinel = w40 + 380;
            uint32_t node = *reinterpret_cast<uint32_t*>(w40 + 384);
            int total = 0, pending = 0, nulls = 0;
            char pend8[256]; pend8[0] = 0;
            while (node && node != sentinel && total < 256 && !IsBadReadPtr(reinterpret_cast<void*>(node), 72)) {
                uint32_t task = *reinterpret_cast<uint32_t*>(node + 68);
                ++total;
                if (!task) { ++nulls; ++pending; }
                else if (!IsBadReadPtr(reinterpret_cast<void*>(task), 12)) {
                    uint32_t st = *reinterpret_cast<uint32_t*>(task + 8);
                    if (st != 6 && st != 7 && st != 8) {
                        ++pending;
                        if (strlen(pend8) < 200) {
                            char t[32]; sprintf_s(t, "%08x:%u ", task, st); strcat_s(pend8, t);
                        }
                    }
                }
                node = *reinterpret_cast<uint32_t*>(node + 4);
            }
            Log("[loadwatch]   top+40 tasks: %d total, %d not done (%d null)  %s", total, pending, nulls, pend8);
        }
        uint8_t* pm = g_pregameMgr;
        uint32_t h = pm ? *reinterpret_cast<uint32_t*>(pm + 0x1B8) : 0;
        if (h && !IsBadReadPtr(reinterpret_cast<void*>(h), 168)) {
            uint8_t* hb = reinterpret_cast<uint8_t*>(h);
            Log("[loadwatch]   handler=%08x vt=%08x +152=%.2f +156=%u +158=%u +160=%u  mgr+464=%u",
                h, *reinterpret_cast<uint32_t*>(hb), *reinterpret_cast<float*>(hb + 152),
                *reinterpret_cast<uint16_t*>(hb + 156), hb[158], *reinterpret_cast<uint32_t*>(hb + 160),
                pm[464]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[loadwatch] read faulted");
    }
}

// Called at the top of the pregame updates that can own a held transition (main menu, Load Game).
// True = skip that update this tick.
static bool PendingWorldTick(void* state) {
    if (!g_pwt.active || !state) return false;
    void* sm = nullptr;
    __try { sm = *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(state) + 4); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (sm != g_pwt.sm) return false;
    DWORD now = GetTickCount();
    // Diagnostic: during a hold, log the executor frame and the manager's current handler (mgr+0x1B8)
    // beside the adopted loading handler
    if (g_pwt.mgr && !g_pwt.leaving && now - g_pwtScreenLog >= 100) {
        g_pwtScreenLog = now;
        uint32_t cur = 0;
        __try { cur = *reinterpret_cast<uint32_t*>(g_pwt.mgr + 0x1B8); }
        __except (EXCEPTION_EXECUTE_HANDLER) { cur = 0xFFFFFFFFu; }
        if (!g_loadingHandler) {                 // read-only lookup: we may never have shown it
            typedef void* (__stdcall *FindHandlerFn)(uint32_t classHash);
            __try {
                g_loadingHandler = reinterpret_cast<uint32_t>(
                    reinterpret_cast<FindHandlerFn>(ADDR_FIND_HANDLER)(HASH_LOADING_SCREEN));
            } __except (EXCEPTION_EXECUTE_HANDLER) { g_loadingHandler = 0; }
        }
        Log("[world] hold +%4u ms  frame=%u  mgr+0x1B8=%08X  loadingHandler=%08X  %s",
            now - g_pwt.since, ExecFrame(), cur, g_loadingHandler,
            (cur && cur == g_loadingHandler) ? "loading screen IS current"
                                             : "loading screen is NOT current");
        // During the hold the manager's current handler drifts back to Load Game (whose page has already
        // exited), which draws nothing. Keep it on the loading handler. Pointer write only: re-showing the
        // page each tick re-flashes it white.
        if (g_holdKeepLoadScreen && g_loadingHandler && cur != g_loadingHandler &&
            cur != 0xFFFFFFFFu) {
            __try {
                *reinterpret_cast<uint32_t*>(g_pwt.mgr + 0x1B8) = g_loadingHandler;
                static int n = 0;
                if (n++ < 6)
                    Log("[world] hold: menu manager was drawing %08X -- pointed it at the loading "
                        "screen %08X", cur, g_loadingHandler);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[world] hold: writing mgr+0x1B8 FAULTED -- leaving it alone");
            }
        }
    }
    InterlockedExchange(&g_loadScreenDisplaced, 0);
    if (g_pwt.phase == 0) {
        // Step 2 waits as command 3 does (load at executor frame +6), plus: old world gone, no bundle job
        uint32_t cur = CurrentWorldUid(), jobs = PendingBundleJobs(), fr = ExecFrame();
        if (cur == 0 && fr >= g_pwt.unloadFrame + 6 && jobs == 0) {
            Log("[world] previous world unloaded (frame %u -> %u) -- loading %08x", g_pwt.unloadFrame, fr,
                g_pwt.world);
            g_pwt.phase = 1;
            if (g_pwt.world == WORLD_UID_DLC) HoldDlcRuleBooks();
            RaiseBootRefMode();
            PostWorldChange(g_pwt.world);
        } else if (now - g_pwt.lastLog >= 2000) {
            g_pwt.lastLog = now;
            Log("[world] waiting for the previous world to unload: current=%08x frame %u (posted %u) "
                "bundle jobs=%u (%u ms)", cur, fr, g_pwt.unloadFrame, jobs, now - g_pwt.since);
        }
        return true;
    }
    if (!WorldReady(g_pwt.world)) {
        // PC command 3 posts make-current (type 2) with a 2-tick delay, before the async load (type 7)
        // finishes, so it records the handle but pushes a NULL object; the load-complete path (type 8 ->
        // type 2) is then skipped because +64 already equals the handle. Retail only switches to resident
        // worlds and never loses this race. Once the handle resolves, finish that type 2 (sub_894BD0 case 2,
        // 0x8950D6..0x895206): store the object on the stack, add the world to the loaded list (+56) and
        // run the region/sound notify. Re-posting null-then-set does not work: unsetting drops the world's
        // only reference and unloads its dependent bundles.
        __try {
            uint32_t mgr = *reinterpret_cast<uint32_t*>(ADDR_WORLD_MGR_PTR);
            uint32_t* h  = mgr ? *reinterpret_cast<uint32_t**>(mgr + 64) : nullptr;
            uint32_t arr = mgr ? *reinterpret_cast<uint32_t*>(mgr + 72) : 0;
            uint32_t n   = mgr ? (*reinterpret_cast<uint32_t*>(mgr + 76) & 0x3FFF) : 0;
            uint32_t top = (arr && n) ? *reinterpret_cast<uint32_t*>(arr + 4 * (n - 1)) : 0;
            if (!g_pwtRepaired && h && !IsBadReadPtr(h, 16) && h[3] == g_pwt.world &&
                (h[2] & 0x10000000u) && h[0] && arr && n && top == 0) {
                g_pwtRepaired = true;
                *reinterpret_cast<uint32_t*>(arr + 4 * (n - 1)) = h[0];
                // if (sub_858600(&mgr+56, &mgr+64) == end(+56)) sub_45EF20(&mgr+56, &mgr+64, 0)
                typedef uint32_t (__cdecl    *FindFn)(void* darray, void* handleSlot);
                typedef void     (__thiscall *AddFn)(void* darray, void* handleSlot, int alloc);
                void* loaded = reinterpret_cast<void*>(mgr + 56);
                void* cur    = reinterpret_cast<void*>(mgr + 64);
                uint32_t it  = reinterpret_cast<FindFn>(EXE(0x00858600))(loaded, cur);
                uint32_t la  = *reinterpret_cast<uint32_t*>(mgr + 56);
                uint32_t ln  = *reinterpret_cast<uint32_t*>(mgr + 60) & 0x3FFF;
                bool added = false;
                if (it == la + 4 * ln) { reinterpret_cast<AddFn>(EXE(0x0045EF20))(loaded, cur, 0); added = true; }
                // sub_AC7570(dword_F3335C->vt[25](sub_910730()->+0x80))
                uint32_t world = h[0];
                uint32_t svc   = *reinterpret_cast<uint32_t*>(EXE(0x00F3335C));
                if (svc) {
                    typedef uint32_t (__thiscall *RegionFn)(void* self, uint32_t arg);
                    void** svt = *reinterpret_cast<void***>(svc);
                    uint32_t r = reinterpret_cast<RegionFn>(svt[25])(reinterpret_cast<void*>(svc),
                                     *reinterpret_cast<uint32_t*>(world + 0x80));
                    reinterpret_cast<void (__cdecl*)(uint32_t)>(EXE(0x00AC7570))(r);
                }
                // re-announce the change (case 2 ends with sub_893680(2, currentWorld)); the engine's broadcast went
                // out with a null world, leaving dword_F0E808+0x7F = 1 (pause menu without cursor or input)
                reinterpret_cast<int (__cdecl*)(int, uint32_t)>(EXE(0x00893680))(2, world);
                Log("[world] %08x loaded (obj=%08x) but the world stack top was null -- stored it, "
                    "finished make-current (%s the loaded-world list) and re-announced the world",
                    g_pwt.world, world, added ? "added to" : "already in");
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[world] make-current repair FAULTED (%08X)", GetExceptionCode());
            g_pwtRepaired = true;
        }
        if (now - g_pwt.lastLog >= 2000) {
            g_pwt.lastLog = now;
            Log("[world] waiting for %08x to become current (%u ms)", g_pwt.world, now - g_pwt.since);
            WorldReady(g_pwt.world, true);
        }
        return true;
    }
    RestoreRefMode();   // WinMain: sub_50FCE0(&dword_E483B0, 0) after the boot world, before the loop
    if (g_pwt.key == LOAD_SAVE_STATE_KEY && g_pwt.world == WORLD_UID_DLC && !g_noPreloadModels) {
        // before the save loads: the DLC enemy models (HoldAndRequestDlcModels)
        if (!g_modelsRequested) {
            g_modelsRequested = true;
            g_modelsSince = now;
            Log("[world] DLCWorld is current for an Epilogue save -- loading the DLC enemy models first");
            HoldAndRequestDlcModels();
        }
        if (!DlcModelsReady()) {
            if (now - g_modelsSince < 30000) {
                if (now - g_pwt.lastLog >= 2000) {
                    g_pwt.lastLog = now;
                    Log("[world] waiting for the DLC enemy models (%u ms)", now - g_modelsSince);
                }
                return true;
            }
            Log("[world] DLC enemy models still not resident after 30 s -- continuing without them");
        } else {
            Log("[world] DLC enemy models resident after %u ms", now - g_modelsSince);
        }
    }
    uint32_t key = g_pwt.key;
    uint8_t* mgr = g_pwt.mgr;
    bool     epi = g_pwt.epilogue;
    Log("[world] world %08x current after %u ms -- resuming transition %u", g_pwt.world,
        now - g_pwt.since, key);
    InterlockedExchange(&g_archiveSafe, 1);   // the archive service is up: our loads may run again
    if (key == NEW_GAME_STATE_KEY && mgr && !g_loadSaveWorld) {   // a loaded save is not a new game
        // X360 sub_826734A0 preps after the switch (it reads the new world's player): loader on,
        // sub_82673028(mgr, flag), key 11
        if (epi) {
            uint32_t ctx = *reinterpret_cast<uint32_t*>(EXE(0x00F0E82C));
            if (ctx && !IsBadWritePtr(reinterpret_cast<void*>(ctx + 40), 1))
                *reinterpret_cast<uint8_t*>(ctx + 40) = 1;
        }
        g_epilogueLaunch = epi;
        g_ourNewGame = epi;
        __try { reinterpret_cast<void (__thiscall*)(void*)>(EXE(0x006E94E0))(mgr); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[world] new-game prep threw"); }
        g_ourNewGame = false;
        if (epi) mgr[0x21C] = 0;
    }
    __try { reinterpret_cast<void (__thiscall*)(void*, int)>(EXE(0x0093D790))(sm, static_cast<int>(key)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[world] resumed transition threw"); }
    return true;
}

// is this an Epilogue save (.X00 / Epilogue / NAME_ERROR)?
static bool IsDlcSave(const char* source) {
    if (!source) return false;

    // filename
    if (strstr(source, "Epilogue") || strstr(source, "epilogue") ||
        strstr(source, "NAME_ERROR") || strstr(source, "name_error") ||
        strstr(source, ".X00") || strstr(source, ".x00")) {
        return true;
    }

    // the checkpoint code in the file's blob2 ends in ".X00"
    char fullPath[MAX_PATH] = {0};
    if (strchr(source, '\\') || strchr(source, '/')) {
        strcpy_s(fullPath, source);
    } else {
        char myDocs[MAX_PATH] = {0};
        if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_MYDOCUMENTS, NULL, 0, myDocs))) {
            snprintf(fullPath, sizeof(fullPath), "%s\\Prince of Persia\\Save\\%s", myDocs, source);
            if (!strstr(fullPath, ".PoPSavedGame")) {
                strcat_s(fullPath, ".PoPSavedGame");
            }
        }
    }

    if (fullPath[0]) {
        FILE* f = fopen(fullPath, "rb");
        if (f) {
            // blob2 starts at offset 0x203F
            if (fseek(f, 0x203F, SEEK_SET) == 0) {
                char buf[64] = {0};
                size_t n = fread(buf, 1, sizeof(buf) - 1, f);
                buf[n] = 0;
                if (strstr(buf, ".X00") || strstr(buf, ".x00")) {
                    fclose(f);
                    return true;
                }
            }
            fclose(f);
        }
    }

    return false;
}

static const uintptr_t ADDR_LOAD_FROM_FILE_CALL   = EXE(0x006DF654);
static const uintptr_t ADDR_LOAD_FROM_FILE_TARGET = EXE(0x008F50A0);

extern "C" void __cdecl OnPreLoadFromFile(const char* source) {
    Log("[dlc] SaveGameManager::LoadFromFile(\"%s\") intercepted", source ? source : "<null>");
    if (IsDlcSave(source)) {
        Log("[dlc] LoadFromFile: Epilogue DLC save detected! Selecting DLCWorld / DLC_Root");
        __try { SelectDlcWorld(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] LoadFromFile: SelectDlcWorld threw"); }
        __try { MarkDlcWorldElement(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] LoadFromFile: MarkDlcWorldElement threw"); }
    } else {
        Log("[dlc] LoadFromFile: Base game save detected. Ensuring POP0WORLD / pop0_root");
        __try { SelectBaseGameWorld(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] LoadFromFile: SelectBaseGameWorld threw"); }
        __try { UnmarkDlcWorldElement(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dlc] LoadFromFile: UnmarkDlcWorldElement threw"); }
    }
}

__declspec(naked) void HookLoadFromFile() {
    __asm {
        // [esp] ret to sub_6DF5F0, [esp+4] Source (char*), [esp+8] Functor1*, [esp+12] Functor2*,
        // ecx = SaveGameManager*

        push ecx                    // preserve ecx (thisPtr)
        push dword ptr [esp+8]      // push Source (was [esp+4], +4 due to push ecx)
        call OnPreLoadFromFile
        add esp, 4                  // clean up Source argument (__cdecl)
        pop ecx                     // restore ecx (thisPtr)

        // on to SaveGameManager::LoadFromFile (0x8F50A0)
        mov eax, ADDR_LOAD_FROM_FILE_TARGET
        jmp eax
    }
}

static bool PatchLoadFromFile() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_LOAD_FROM_FILE_CALL), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] PatchLoadFromFile: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_LOAD_FROM_FILE_CALL);
    if (p[0] != 0xE8) {
        Log("[dlc] PatchLoadFromFile: unexpected byte %02X at 0x%08X (expected E8)", p[0], ADDR_LOAD_FROM_FILE_CALL);
        VirtualProtect(reinterpret_cast<void*>(ADDR_LOAD_FROM_FILE_CALL), 5, oldProtect, &oldProtect);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&HookLoadFromFile) - (ADDR_LOAD_FROM_FILE_CALL + 5));
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_LOAD_FROM_FILE_CALL), 5, oldProtect, &oldProtect);
    Log("[dlc] PatchLoadFromFile: redirected call at 0x%08X to HookLoadFromFile (%p)",
        ADDR_LOAD_FROM_FILE_CALL, &HookLoadFromFile);
    return true;
}

static const uintptr_t ADDR_STR_NAME_ERROR = EXE(0x00D5AEC0);

static bool PatchNameErrorString() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_STR_NAME_ERROR), 22, PAGE_READWRITE, &oldProtect)) {
        Log("[dlc] PatchNameErrorString: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    // L"NAME_ERROR\0" (22 bytes) -> L"Epilogue\0\0" (20 bytes)
    const wchar_t* dlcTitle = L"Epilogue";
    memset(reinterpret_cast<void*>(ADDR_STR_NAME_ERROR), 0, 22);
    memcpy(reinterpret_cast<void*>(ADDR_STR_NAME_ERROR), dlcTitle, (wcslen(dlcTitle) + 1) * sizeof(wchar_t));
    VirtualProtect(reinterpret_cast<void*>(ADDR_STR_NAME_ERROR), 22, oldProtect, &oldProtect);
    Log("[dlc] PatchNameErrorString: patched 0x00D5AEC0 to L\"Epilogue\"");
    return true;
}

// Epilogue alert: "New Game" / "Load Game". The retail two-button modal:
//
//   P_AlertTCR                          page (name 0xD9BB9C, vtable 0xD9BB30)
//   sub_AC0360                          ctor, 2 button listeners
//   sub_AC0240                          init, binds widget hashes 4DAA7349 / F22E0CBD
//   sub_ABFEE0(out52, text, twoBtn, delegate, b0loc, b0code, b1loc, b1code)   build a descriptor
//   sub_AB9DA0(mgr, desc, clearStack)   show it (mgr = value of dword_F0E808)
//   sub_AC0810                          push onto the alert stack + activate the page
//   sub_AC0720(page, buttonIndex)       on press: desc.fn with the button's code
//
// 52-byte descriptor (sub_ABFEE0's stores):
//   +0  body text loc      +8  btn0 loc     +12 btn0 code
//   +24 twoButton flag     +16 btn1 loc     +20 btn1 code
//   +25 0xFF               +32 0
//   +36..+47 callback context     +48 callback fn
// dispatched as fn(&desc[36], desc[44], pressedButtonCode).
//
// sub_8A9F30's case 5 is the game's only two-button alert; its loc keys carry our text.
static const uintptr_t ADDR_MAKE_ALERT  = EXE(0x00ABFEE0);   // __thiscall(out52, ...)
static const uintptr_t ADDR_SHOW_ALERT  = EXE(0x00AB9DA0);   // __thiscall(mgr, desc, clearStack)
static const uintptr_t LOC_ALERT_BODY   = EXE(0x00EA0AB8);   // case 5's body text
static const uintptr_t LOC_ALERT_BTN0   = EXE(0x00EA0B48);   // case 5's first button
static const uintptr_t LOC_ALERT_BTN1   = EXE(0x00EA0B40);   // case 5's second button
// X360 sub_826BBD88's codes (0 -> key 0x15, 3 -> key 8)
static const int       ALERT_CODE_NEW_GAME  = 0;
static const int       ALERT_CODE_LOAD_GAME = 3;
static const int       ALERT_CODE_CANCEL    = 4;

bool         g_epilogueAlert = true;    // DLC_NO_EPILOGUE_ALERT switches it off
static void* g_alertHandler   = nullptr; // main-menu handler; +0x9C is the pending action code
static void* g_alertList      = nullptr; // the menu list; +0x58 is the "already activated" latch
static void* g_alertArg0      = nullptr; // sub_6CC200's arg_0, needed to replay the activation

// Restore the retail world where the options are consumed: both new-game paths go through
// sub_6E94E0 (retail: `if (mgr[546]) { sub_6E94E0(mgr); sub_93D790(sm, 11); }` at 0x6E9849), so
// restore there unless the call is ours.
//
//   sub_6E94E0:  push esi / mov esi, ecx / mov byte ptr [esi+21Ch], 1
//                56 8B F1 C6 86 1C 02 00 00 01   = 10 bytes, whole instructions
static const uintptr_t ADDR_SUB_6E94E0_HK = EXE(0x006E94E0);
static uintptr_t g_ret6E94EA = EXE(0x006E94EA);
bool g_ourNewGame = false;      // set only around our own sub_6E94E0 call

// Value sub_6E94E0 stores into mgr+0x21C (retail: 1). X360's prep sub_82673028(mgr, flag) gets 1
// for New Game and 0 for the DLC start (key 0x15, sub_826734A0). The in-game enter (PC sub_6F25B0 /
// X360 sub_8267FEF0) sets loader.enabled = (flag == 0); with 1 the DLC's LoadRulesOnDemand books
// (CombatFX Rules) never load.
uint8_t g_prepFlag = 1;

extern "C" void __cdecl NewGamePrepHook() {
    // the Epilogue start decides, not the world: the menu's New Game can run while DLCWorld is loaded
    const bool dlc = g_ourNewGame || g_epilogueLaunch;
    g_prepFlag = dlc ? 0 : 1;
    if (dlc) {
        uint32_t ctx = *reinterpret_cast<uint32_t*>(EXE(0x00F0E82C));
        if (ctx && !IsBadWritePtr(reinterpret_cast<void*>(ctx + 40), 1))
            *reinterpret_cast<uint8_t*>(ctx + 40) = 1;
        Log("[dlc] prep: DLC new game (ours=%d dlcWorld=%d) -> mgr+0x21C=0, loader enabled=1",
            g_ourNewGame ? 1 : 0, g_dlcWorldComponentSeen ? 1 : 0);
    }
    if (g_ourNewGame) return;   // the Epilogue launch: leave DLCWorld in place
    // seed the baseline: with DLC_BOOT_WORLD the menu's New Game can come before SelectDlcWorld
    SeedRetailBaseline();
    RestoreBaseWorld();
}

__declspec(naked) void Sub6E94E0Entry() {
    __asm {
        pushad
        pushfd
        call NewGamePrepHook
        popfd
        popad
        push esi
        mov esi, ecx
        push eax
        mov al, byte ptr [g_prepFlag]
        mov byte ptr [esi+0x21C], al
        pop eax
        jmp [g_ret6E94EA]
    }
}

// Loading-screen gate for the DLC world. The loading state's update sub_6E77A0 leaves the loading
// screen once sub_6CBF40 (called only at 0x6E7835, __thiscall, no stack args) holds: no deferred
// on-demand request (F0E82C+48), no pending bundle job (sub_4EDAA0, F312E0+504), the world's load
// tasks done and the handler's game-time minimum elapsed. The base world queues all of its loads
// before that check; the DLC requests more a few frames later (the Mourning King template, the
// DLC localization package, on-demand actors, our own queued lod_dlc requests), so the gate can pass
// with those still in flight -- reliably so under a speedhack, which shortens the game-time minimum
// but not the disk. While DLCWorld is current the gate also requires no bundle job and an empty
// request queue of ours, continuously for DLC_LOAD_SETTLE_MS of wall time (capped at 20 s).
// DLC_NO_LOAD_SETTLE disables it.
static int PendingLodRequests();     // our queued lod_dlc requests (bundle_loading.inc)
static uint32_t g_loadSettleMs   = 1000;
static DWORD    g_settleQuietAt  = 0;      // wall time the load last looked busy
static DWORD    g_settleFirstAt  = 0;      // wall time the engine's own gate first passed

typedef char (__thiscall* LoadGateFn)(void* self);
extern "C" char __fastcall LoadGateEntry(void* self, void* /*edx*/) {
    const char ok = reinterpret_cast<LoadGateFn>(EXE(0x006CBF40))(self);
    const DWORD now = GetTickCount();
    if (!ok || CurrentWorldUid() != WORLD_UID_DLC) { g_settleFirstAt = 0; return ok; }
    if (!g_settleFirstAt) { g_settleFirstAt = now; g_settleQuietAt = now; }
    const uint32_t jobs = PendingBundleJobs();
    if (jobs || PendingLodRequests()) g_settleQuietAt = now;
    if (now - g_settleFirstAt >= 20000) {
        g_settleFirstAt = 0;
        return ok;
    }
    if (now - g_settleQuietAt < g_loadSettleMs) return 0;
    g_settleFirstAt = 0;
    return ok;
}

static void PatchLoadGate() {
    uint8_t* at = reinterpret_cast<uint8_t*>(EXE(0x006E7835));
    if (at[0] != 0xE8 || static_cast<uintptr_t>(EXE(0x006E783A) + *reinterpret_cast<int32_t*>(at + 1)) != EXE(0x006CBF40)) {
        Log("[world] load gate: unexpected bytes at 0x6E7835 -- not installed"); return;
    }
    DWORD old;
    if (!VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    *reinterpret_cast<int32_t*>(at + 1) = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&LoadGateEntry) - EXE(0x006E783A));
    VirtualProtect(at, 5, old, &old);
}

static void PatchNewGamePrep() {
    uint8_t* at = reinterpret_cast<uint8_t*>(ADDR_SUB_6E94E0_HK);
    static const uint8_t expect[10] = { 0x56, 0x8B, 0xF1, 0xC6, 0x86, 0x1C, 0x02, 0x00, 0x00, 0x01 };
    if (memcmp(at, expect, 10) != 0) {
        Log("[dlc] world: sub_6E94E0 prologue mismatch -- NOT patching");
        return;
    }
    DWORD old = 0;
    if (!VirtualProtect(at, 10, PAGE_EXECUTE_READWRITE, &old)) { Log("[dlc] world: VP failed"); return; }
    at[0] = 0xE9;
    *reinterpret_cast<int32_t*>(at + 1) =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Sub6E94E0Entry) - (ADDR_SUB_6E94E0_HK + 5));
    for (int i = 5; i < 10; ++i) at[i] = 0x90;
    VirtualProtect(at, 10, old, &old);
    Log("[dlc] world: new-game prep hooked -> %p (retail New Game now restores POP0WORLD)",
        &Sub6E94E0Entry);
}

extern "C" void __cdecl StartDlcNewGameNow(void* curState);
