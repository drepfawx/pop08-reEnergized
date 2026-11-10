static void __cdecl CcLogV(const char* fmt, va_list ap) {
    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    Log("%s", buf);
}
static bool __cdecl CcGetDuellists(uint32_t* prince, uint32_t* enemy) {
    return ChargeLiveDuellists(prince, enemy);
}
static bool __cdecl CcTakeJumpPress(void) { return ChargeTakePress(); }
// chargeclash host call: the ActionBlock from the DLCBehaviorAddon whose NewDuelPack is the
// pack this actor uses. Resolved at call time because ref slots ({obj, idx, flags, uid}) stay
// null until the link phase runs.
static bool __cdecl CcGetDlcActionBlock(uint32_t duelPack, uint32_t* blockOut) {
    if (!duelPack || !blockOut) return false;
    *blockOut = 0;
    for (int i = 0; i < g_bhvAddonN; ++i) {
        uint8_t* o = g_bhvAddons[i];
        if (!o || IsBadReadPtr(o, 72)) continue;
        const uint32_t packSlot = *reinterpret_cast<uint32_t*>(o + 36);
        if (!packSlot || IsBadReadPtr(reinterpret_cast<void*>(packSlot), 4)) continue;
        if (*reinterpret_cast<uint32_t*>(packSlot) != duelPack) continue;   // not this actor's addon
        uint32_t* bd = *reinterpret_cast<uint32_t**>(o + 44);
        const uint32_t bn = (*reinterpret_cast<uint32_t*>(o + 48)) & 0x3FFF;
        if (!bd || !bn || IsBadReadPtr(bd, bn * 4)) {
            Log("[duel] GetDlcActionBlock: addon #%d matches pack %08x but has no ActionBlock",
                i, duelPack);
            return false;
        }
        for (uint32_t k = 0; k < bn; ++k) {
            const uint32_t slot = bd[k];
            if (!slot || IsBadReadPtr(reinterpret_cast<void*>(slot), 16)) continue;
            const uint32_t obj = *reinterpret_cast<uint32_t*>(slot);
            if (obj) {
                *blockOut = obj;
                Log("[duel] GetDlcActionBlock: pack %08x -> addon #%d block uid=%08x obj=%08x",
                    duelPack, i, *reinterpret_cast<uint32_t*>(slot + 12), obj);
                return true;
            }
            Log("[duel] GetDlcActionBlock: addon #%d block uid=%08x NOT LINKED YET (slot=%08x)",
                i, *reinterpret_cast<uint32_t*>(slot + 12), slot);
        }
        return false;
    }
    return false;
}

static bool __cdecl CcCfgHas(const char* key) {
    if (!key || !*key) return false;
    if (GetEnvironmentVariableA(key, nullptr, 0) != 0) return true;
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) { strcpy_s(slash + 1, MAX_PATH - (slash + 1 - path), "dlc_dll.cfg"); }
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") != 0 || !f) return false;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, key) != nullptr;
}

static bool __cdecl CcTakeAttackPress(void) { return ChargeTakeAttackPress(); }

// chargeclash host call: the GoDuelDataAddon an entity fights with (console reads it from
// GoDuelData+96, which PC lacks). Same lookup as the per-difficulty weak states.
static uint8_t* WeakStateAddonFor(void* entity);
static uint32_t __cdecl CcGetDuelDataAddon(uint32_t entity) {
    uint8_t* a = nullptr;
    __try { a = WeakStateAddonFor(reinterpret_cast<void*>(entity)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { a = nullptr; }
    return reinterpret_cast<uint32_t>(a);
}

static ChargeClashHost g_ccHost = {
    sizeof(ChargeClashHost), CHARGECLASH_ABI_VERSION,
    &CcLogV, &CcGetDuellists, &CcTakeJumpPress, &CcCfgHas,
    &CcGetDlcActionBlock, &CcTakeAttackPress, &CcGetDuelDataAddon, g_fmDlcBytes
};

static void ChargeClashHostTickImpl() {
    if (!g_ccTried) {
        g_ccTried = true;
        char cfgPath[MAX_PATH];
        GetModuleFileNameA(nullptr, cfgPath, MAX_PATH);
        char* sl = strrchr(cfgPath, '\\');
        if (sl) strcpy_s(sl + 1, MAX_PATH - (sl + 1 - cfgPath), "dlc_dll.cfg");
        char dllPath[MAX_PATH];
        g_ccModule = LoadHelperDll("chargeclash.dll", dllPath);
        if (!g_ccModule) {
            Log("[cc] LoadLibrary(\"%s\") FAILED (%lu)", dllPath, GetLastError());
            return;
        }
        ChargeClashInitFn init =
            reinterpret_cast<ChargeClashInitFn>(GetProcAddress(g_ccModule, "ChargeClashInit"));
        g_ccTick = reinterpret_cast<ChargeClashTickFn>(
            GetProcAddress(g_ccModule, "ChargeClashTick"));
        if (!init || !g_ccTick) {
            Log("[cc] chargeclash.dll is missing its exports -- init=%p tick=%p", init, g_ccTick);
            g_ccTick = nullptr; return;
        }
        if (!init(&g_ccHost)) { Log("[cc] ChargeClashInit refused"); g_ccTick = nullptr; return; }
        g_ccEnabled = true;
        Log("[cc] chargeclash.dll loaded from %s -- the rebuilt mechanic is driving", dllPath);
    }
    if (g_ccEnabled && g_ccTick) {
        __try { g_ccTick(); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[cc] ChargeClashTick FAULTED %08X -- disabling", GetExceptionCode());
            g_ccEnabled = false;
        }
    }
}

// The helper DLLs install their own hooks when they are loaded. They load when the Epilogue is entered, and the
// bytes they change in the exe are recorded as a group (epilogue_mode.inc), so leaving the Epilogue takes them out.
static void ChargeClashHostTick() {
    if (!g_epilogueOn) return;   // chargeclash.dll hooks the duel/camera code: loaded only when the Epilogue is entered
    const bool first = !g_ccTried;
    if (first) epm::Begin("Helper:chargeclash.dll");
    ChargeClashHostTickImpl();
    if (first) epm::End(true);
}

// shapeshift.dll host side. The DLL installs its own hooks and ticks inside the fight manager;
// the host loads it, passes the host table and a heartbeat. Kill switch: DLC_NO_SHAPESHIFT.
static HMODULE          g_ssModule = nullptr;
static ShapeShiftTickFn g_ssTick   = nullptr;
static bool             g_ssTried  = false;

static bool __cdecl SsDlcWorldLoaded(void) { return g_dlcWorldComponentSeen; }

static uint8_t* __cdecl SsDuelAddonFor(uint32_t entity);   // defined with the weak-state addon lookup

static ShapeShiftHost g_ssHost = {
    sizeof(ShapeShiftHost), SHAPESHIFT_ABI_VERSION,
    &CcLogV, &CcCfgHas, &CcGetDlcActionBlock, g_fmDlcBytes, &SsDlcWorldLoaded, &SsDuelAddonFor
};

static void ShapeShiftHostTickImpl() {
    if (!g_ssTried) {
        g_ssTried = true;
        if (CcCfgHas("DLC_NO_SHAPESHIFT")) { Log("[ss] DLC_NO_SHAPESHIFT: shapeshift.dll NOT loaded"); return; }
        char dllPath[MAX_PATH];
        g_ssModule = LoadHelperDll("shapeshift.dll", dllPath);
        if (!g_ssModule) { Log("[ss] LoadLibrary(\"%s\") FAILED (%lu)", dllPath, GetLastError()); return; }
        ShapeShiftInitFn init =
            reinterpret_cast<ShapeShiftInitFn>(GetProcAddress(g_ssModule, "ShapeShiftInit"));
        g_ssTick = reinterpret_cast<ShapeShiftTickFn>(GetProcAddress(g_ssModule, "ShapeShiftTick"));
        if (!init || !g_ssTick) {
            Log("[ss] shapeshift.dll is missing its exports -- init=%p tick=%p", init, g_ssTick);
            g_ssTick = nullptr; return;
        }
        if (!init(&g_ssHost)) { Log("[ss] ShapeShiftInit refused"); g_ssTick = nullptr; return; }
        Log("[ss] shapeshift.dll loaded from %s", dllPath);
    }
    if (g_ssTick) {
        __try { g_ssTick(); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[ss] ShapeShiftTick FAULTED %08X -- disabling", GetExceptionCode());
            g_ssTick = nullptr;
        }
    }
}
static void ShapeShiftHostTick() {
    if (!g_epilogueOn) return;
    const bool first = !g_ssTried;
    if (first) epm::Begin("Helper:shapeshift.dll");
    ShapeShiftHostTickImpl();
    if (first) epm::End(true);
}


// saveload.dll host side. Loaded on the first main-menu tick (so the Load Game list is covered);
// the host also tells it when the Epilogue's Load Game is open. Kill switch: DLC_NO_SAVELOAD.
static HMODULE                     g_slModule = nullptr;
static bool                        g_slTried  = false;
static SaveLoadSetDlcMenuContextFn g_slSetCtx = nullptr;
static SaveLoadTickFn              g_slTick   = nullptr;

static bool __cdecl SlSelectDlcWorld(void)  { return SelectDlcWorld(); }
static bool __cdecl SlMarkDlcElement(void)  { return MarkDlcWorldElement(); }
static bool __cdecl SlSelectBaseWorld(void) { return SelectBaseGameWorld(); }
static bool __cdecl SlUnmarkDlcElement(void){ return UnmarkDlcWorldElement(); }
static void* __cdecl SlDlcWorldComponentVtable(void) { return g_dlcWorldComponentVtable; }
static const wchar_t* __cdecl SlDlcDisplayName(void) { return DlcDisplayName(); }

static SaveLoadHost g_slHost = {
    sizeof(SaveLoadHost), SAVELOAD_ABI_VERSION,
    &CcLogV, &CcCfgHas, &SlSelectDlcWorld, &SlMarkDlcElement, &SlSelectBaseWorld, &SlUnmarkDlcElement,
    &SlDlcWorldComponentVtable, &SlDlcDisplayName
};

static void SaveLoadEnsureLoaded() {
    if (g_slTried) return;
    g_slTried = true;
    if (CcCfgHas("DLC_NO_SAVELOAD")) { Log("[sl] DLC_NO_SAVELOAD: saveload.dll NOT loaded"); return; }
    char dllPath[MAX_PATH];
    g_slModule = LoadHelperDll("saveload.dll", dllPath);
    if (!g_slModule) { Log("[sl] LoadLibrary(\"%s\") FAILED (%lu)", dllPath, GetLastError()); return; }
    SaveLoadInitFn init = reinterpret_cast<SaveLoadInitFn>(GetProcAddress(g_slModule, "SaveLoadInit"));
    g_slSetCtx = reinterpret_cast<SaveLoadSetDlcMenuContextFn>(
        GetProcAddress(g_slModule, "SaveLoadSetDlcMenuContext"));
    if (!init || !g_slSetCtx) {
        Log("[sl] saveload.dll is missing its exports -- init=%p setctx=%p", init, g_slSetCtx);
        g_slSetCtx = nullptr; return;
    }
    if (!init(&g_slHost)) { Log("[sl] SaveLoadInit refused"); g_slSetCtx = nullptr; return; }
    g_slTick = reinterpret_cast<SaveLoadTickFn>(GetProcAddress(g_slModule, "SaveLoadTick"));
    Log("[sl] saveload.dll loaded from %s (tick=%p)", dllPath, g_slTick);
}

// Game thread only: saveload caches whether the current world has a DLCWorldComponent here,
// because its hooks also run on the save worker thread.
static void SaveLoadHostTick() {
    SaveLoadEnsureLoaded();
    if (!g_slTick) return;
    __try { g_slTick(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[sl] SaveLoadTick FAULTED %08X -- disabling", GetExceptionCode());
        g_slTick = nullptr;
    }
}

static void SaveLoadSetContext(int on) {
    if (g_slSetCtx) g_slSetCtx(on);
}

// dlcworldcomponent.dll host side: the DLCWorldComponent / DLCAddon driver. Loaded from
// RegisterDlcClasses once registration is done, because it patches the vtable rows built there.
// Kill switch: DLC_NO_DWC.
static HMODULE g_dwcModule = nullptr;
static bool    g_dwcTried  = false;

static void** __cdecl DwcClassVtable(uint32_t classHash) {
    return static_cast<void**>(LookupClassVtable(classHash));
}

static void __cdecl DwcBehaviorAddonEvent(void* addonObj, int slot);   // with DUEL PACK LIFECYCLE

static DwcHost g_dwcHost = {
    sizeof(DwcHost), DWC_ABI_VERSION, &CcLogV, &CcCfgHas, &DwcClassVtable, &DwcBehaviorAddonEvent
};

static void DwcEnsureLoaded() {
    if (g_dwcTried) return;
    g_dwcTried = true;
    if (CcCfgHas("DLC_NO_DWC")) { Log("[dwc] DLC_NO_DWC: dlcworldcomponent.dll NOT loaded"); return; }
    char dllPath[MAX_PATH];
    g_dwcModule = LoadHelperDll("dlcworldcomponent.dll", dllPath);
    if (!g_dwcModule) { Log("[dwc] LoadLibrary(\"%s\") FAILED (%lu)", dllPath, GetLastError()); return; }
    DwcInitFn init = reinterpret_cast<DwcInitFn>(GetProcAddress(g_dwcModule, "DwcInit"));
    if (!init) { Log("[dwc] dlcworldcomponent.dll is missing DwcInit"); return; }
    bool ok = false;
    __try { ok = init(&g_dwcHost); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[dwc] DwcInit FAULTED %08X", GetExceptionCode()); }
    Log("[dwc] dlcworldcomponent.dll loaded from %s -- init %s", dllPath, ok ? "ok" : "REFUSED");
}

static void ChargeInputTick() {
    PadProbeTick();
    ChargeSampleInput();                          // chargeclash reads the sticky flag this sets
    InterlockedExchange(&g_chargeOwnsJump, 0);    // console does not suppress input
}



// energize.dll host side: the Energize magic plate. Loaded on the first main-loop tick (not from
// DllMain, where LoadLibrary is unsafe); it installs its own hooks in EnergizeInit. Kill switch:
// DLC_NO_ENERGIZE_DLL. The plate behaviour itself is opt-in inside the DLL (DLC_ENERGIZE).
static EnergizeTickFn       g_enTick  = nullptr;
static EnergizeTickFn       g_enFrameTick = nullptr;   // optional export; the wall cycle, every frame
static EnergizeWorldResetFn g_enReset = nullptr;
static bool                 g_enTried = false;

static bool  __cdecl EnCfgHas(const char* key)              { return CfgHas(key); }
static float __cdecl EnCfgFloat(const char* key, float dflt) { return CfgFloat(key, dflt); }

static EnergizeHost g_enHost = {
    sizeof(EnergizeHost), ENERGIZE_ABI_VERSION,
    &CcLogV, &EnCfgHas, &EnCfgFloat, &g_energizeObjectVtable
};

static void EnergizeHostTickImpl() {
    if (!g_enTried) {
        g_enTried = true;
        if (CfgHas("DLC_NO_ENERGIZE_DLL")) { Log("[dlc] DLC_NO_ENERGIZE_DLL: energize.dll NOT loaded"); return; }
        char dllPath[MAX_PATH];
        HMODULE m = LoadHelperDll("energize.dll", dllPath);
        if (!m) { Log("[dlc] LoadLibrary(\"%s\") FAILED (%lu)", dllPath, GetLastError()); return; }
        EnergizeInitFn init = reinterpret_cast<EnergizeInitFn>(GetProcAddress(m, "EnergizeInit"));
        g_enTick  = reinterpret_cast<EnergizeTickFn>(GetProcAddress(m, "EnergizeTick"));
        g_enReset = reinterpret_cast<EnergizeWorldResetFn>(GetProcAddress(m, "EnergizeWorldReset"));
        g_enFrameTick = reinterpret_cast<EnergizeTickFn>(GetProcAddress(m, "EnergizeFrameTick"));
        if (!init || !g_enTick || !g_enReset) {
            Log("[dlc] energize.dll is missing its exports -- init=%p tick=%p reset=%p", init, g_enTick, g_enReset);
            g_enTick = nullptr; g_enReset = nullptr; return;
        }
        if (!init(&g_enHost)) { Log("[dlc] EnergizeInit refused"); g_enTick = nullptr; g_enReset = nullptr; return; }
        Log("[dlc] energize.dll loaded from %s", dllPath);
    }
    if (g_enTick) {
        __try { g_enTick(); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] EnergizeTick FAULTED %08X -- disabling", GetExceptionCode());
            g_enTick = nullptr;
        }
    }
}
static void EnergizeHostTick() {
    if (!g_epilogueOn) return;   // energize.dll is loaded when the Epilogue is entered
    const bool first = !g_enTried;
    if (first) epm::Begin("Helper:energize.dll");
    EnergizeHostTickImpl();
    if (first) epm::End(true);
}


// every PeekMessageA pass: the energize wall timers run per frame, as on console
static void EnergizeHostFrameTick() {
    if (!g_enFrameTick || !g_epilogueOn) return;
    __try { g_enFrameTick(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] EnergizeFrameTick FAULTED %08X -- disabling", GetExceptionCode());
        g_enFrameTick = nullptr;
    }
}

static void EnergizeHostWorldReset() {
    if (g_enReset) __try { g_enReset(); } __except (EXCEPTION_EXECUTE_HANDLER) { }
}
