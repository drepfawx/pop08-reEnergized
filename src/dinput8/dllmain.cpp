// dinput8.dll proxy: ports the Epilogue DLC's runtime to the PC exe (Steam and GOG, see
// ../common/exe_addr.h; no ASLR, base 0x400000). Forwards DirectInput8Create to the system DLL and patches the exe in memory
// only; nothing is written to disk.
//
// The DLL is a unity build: this file holds the shared includes, globals and DllMain, and the
// #include list below pulls in one .inc per subsystem, in dependency order.
//
// Class registration: the DLC classes are registered with the engine's reflection registry
// (dword_E48380) between the built-in registrar (sub_851350) and the finalize/sort (sub_50F0B0),
// by redirecting the `call sub_50F0B0` at 0x855477 inside sub_855400 ("RegisterClasses") to
// RegisterDlcClasses, which registers ours (sub_50A2B0(ecx=&registry, descriptor)) and then calls
// the real sub_50F0B0.
//
// ClassDescriptor layout (from the exe's own compiled descriptors):
//   +0x00 FieldDesc* fieldsPtr
//   +0x04 uint16_t   fieldCount
//   +0x08 void*      extraPtr      (0: no enum extra data)
//   +0x0c uint8_t    extraCount    (0)
//   +0x20 char*      name
//   +0x24 uint32_t   parentHash
//   +0x28 uint32_t   ownHash
//   +0x2c uint32_t   objectSize
//   +0x30 uint32_t   flags
//   (+0x60 is written by the registrar)
#include <windows.h>
#include "../common/exe_addr.h"        // EXE(): engine addresses for the Steam and GOG exe
#include "../chargeclash/host_api.h"      // the rebuilt charge/clash mechanic's interface
#include "../shapeshift/host_api.h"       // the ShapeShift move (X360 move type 32)
#include "../saveload/host_api.h"         // X360 DLC save/load rules (saveload.dll)
#include "../dlcworldcomponent/host_api.h" // X360 DLCWorldComponent/DLCAddon driver (dlcworldcomponent.dll)
#include "../energize/host_api.h"          // the Energize magic plate (energize.dll)
#include <math.h>
#include <shlobj.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <intrin.h>
#include "dlc_classes.h"
#pragma comment(lib, "shell32.lib")

static HMODULE g_realDinput8 = nullptr;
typedef HRESULT(WINAPI* DirectInput8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
static DirectInput8Create_t g_realDirectInput8Create = nullptr;

typedef void*(__thiscall* RegisterClassFn)(void* registry, void* descriptor);
typedef void*(__thiscall* FinalizeRegistryFn)(void* registry);

static void Log(const char* fmt, ...);
static void LogFlushNow();

// dlc_dll.cfg, read once in DllMain. Keys are matched as whole lines: trim, skip blanks and '#'
// comments, compare the token exactly (a trailing '=' or whitespace allowed). An env var of the same
// name also counts.
static char g_cfg[512] = {0};

static bool CfgHas(const char* v) {
    if (GetEnvironmentVariableA(v, nullptr, 0) != 0) return true;
    size_t vlen = strlen(v);
    const char* p = g_cfg;
    while (p && *p) {
        while (*p == 0x20 || *p == 0x09 || *p == 0x0D || *p == 0x0A) ++p;
        if (!*p) break;
        const char* eol = p;
        while (*eol && *eol != 0x0D && *eol != 0x0A) ++eol;
        size_t len = static_cast<size_t>(eol - p);
        while (len && (p[len - 1] == 0x20 || p[len - 1] == 0x09)) --len;
        if (len && *p != 0x23 && len >= vlen && strncmp(p, v, vlen) == 0 &&
            (len == vlen || p[vlen] == 0x3D || p[vlen] == 0x20 || p[vlen] == 0x09)) {
            return true;
        }
        p = eol;
    }
    return false;
}

// the number after `KEY=`, for tuning values
static float CfgFloat(const char* v, float dflt) {
    char buf[64];
    if (GetEnvironmentVariableA(v, buf, sizeof(buf)) != 0) return (float)atof(buf);
    size_t vlen = strlen(v);
    const char* p = g_cfg;
    while (p && *p) {
        while (*p == 0x20 || *p == 0x09 || *p == 0x0D || *p == 0x0A) ++p;
        if (!*p) break;
        const char* eol = p;
        while (*eol && *eol != 0x0D && *eol != 0x0A) ++eol;
        if (*p != 0x23 && (size_t)(eol - p) > vlen && strncmp(p, v, vlen) == 0 && p[vlen] == 0x3D) {
            size_t n = (size_t)(eol - p) - vlen - 1;
            if (n >= sizeof(buf)) n = sizeof(buf) - 1;
            memcpy(buf, p + vlen + 1, n); buf[n] = 0;
            return (float)atof(buf);
        }
        p = eol;
    }
    return dflt;
}
// The charge/clash mechanic runs in chargeclash.dll; the charge helpers left here serve its host API.
static bool g_ccEnabled = false;   // true once chargeclash.dll is actually loaded and initialised

static const uintptr_t ADDR_SUB_50A2B0 = EXE(0x0050A2B0);
static const uintptr_t ADDR_SUB_50F0B0 = EXE(0x0050F0B0);
static const uintptr_t ADDR_CALL_SITE  = EXE(0x00855477);   // the `call sub_50F0B0` to redirect
// sub_522AC0 is a pool/tag selector, not an allocator (its failure path returns the tag it was
// given); nothing calls it
static const uintptr_t ADDR_SUB_522AC0_DO_NOT_CALL = EXE(0x00522AC0);
static const uintptr_t ADDR_DWORD_F37420 = EXE(0x00F37420); // allocation tag global
static const uintptr_t ADDR_DWORD_F95598 = EXE(0x00F95598); // Engine/profiler singleton pointer

// "kind=1" allocation guard. A string-append path (sub_6DC4B0 -> sub_AEC050) allocates through
//     P0 = *dword_F95598; Q = *P0; VT = *Q; handler = *(VT+4)     (sub_4EECF0)
// and sub_4EECF0 forwards to the object at Q+8 (ending in the arena allocator sub_ADD170). Q is an
// intrusive list node (ctor/dtor sub_4FA1B0 / sub_4FA260, vtable 0xD3B100: +664 prev, +668 next,
// +672 head). With DLC content two things go wrong during boot:
//   * the arena's top chunk is exhausted (this+56 == 0, growth sub_ADCFA0 returns 0), so the
//     handler returns null;
//   * Q+8 is not yet populated for one nesting level and holds garbage (crash in sub_AE8C30 reading
//     0xBC).
// The static vtable slot is patched with a trampoline that skips the delegation when Q+8 is below
// 64 KB (never a valid pointer) and otherwise calls the original, falling back to our own
// allocation only when it returns null.
static const uintptr_t ADDR_Q_VTABLE_SLOT1 = EXE(0x00D3B104);  // Q's compiled vtable, slot [1]
static const uintptr_t MIN_PLAUSIBLE_POINTER = 0x10000;   // first 64KB of address space: never valid

// diagnostics only; a concurrent hit can garble a log line, not engine state
static uint32_t g_lastQ = 0;
static uint32_t g_lastResolved = 0;
static uint32_t g_lastReason = 0;
#include "dlc_folder.inc"
#include "boot_guards.inc"
#include "class_objects.inc"
#include "log.inc"
#include "epilogue_mode.inc"
#include "dlc_deserializers.inc"
#include "fx_operator.inc"
#include "dlc_events.inc"
#include "combat_hooks.inc"
#include "class_registry.inc"
#include "proxy_and_catalog.inc"
#include "bonus_content.inc"
#include "world_switch.inc"
#include "epilogue_alert.inc"
#include "pause_debug_menu.inc"
#include "main_menu.inc"
#include "controls_menu.inc"
#include "mk_materials.inc"
#include "bundle_loading.inc"
#include "duel_helpers.inc"
#include "helper_dlls.inc"
#include "graph_rules.inc"
#include "duel_packs.inc"
#include "clip_guards.inc"
#include "outro_teleport.inc"
#include "weak_states.inc"
#include "world_state.inc"
#include "localization.inc"
#include "missions.inc"
#include "engine_guards.inc"
#include "streamed_audio.inc"
#include "unload_probes.inc"
#include "lighting.inc"
#include "main_loop.inc"
#include "shaders.inc"

// Everything that writes into the exe's code. On the Steam DRM exe the code section is still
// encrypted while DllMain runs (the .bind wrapper decrypts it afterwards), so this waits for that.

static void InstallPatches() {
    g_dlcFolderOn = true;
    epm::Init();
    auto disabled = [](const char* v) -> bool { return CfgHas(v); };
    char* cfg = g_cfg;

    // PatchWorldRegistry only adds "DLCWorld" to the name->id table (SelectDlcWorld uses it).
    // DLC_BOOT_WORLD separately rewrites the default command line to boot straight into the DLC.
    BP(PatchWorldRegistry());
    BP(PatchMissionVtables());
    // DLC_MK_LOD (opt-in): request the load-on-demand uids synchronously from SetRootMission (hangs the
    // boot). The DuelPack swap is on by default: the reference already in CharacterBehaviorData is an
    // unresolved object with the same uid, and the swap replaces it with the addon's live one.
    if (disabled("DLC_NO_CLASH")) {
        g_noClash = true;
        Log("[dlc] DLC_NO_CLASH set -- EnemySpawnEvent.StartWithClash will be cleared "
            "(the old pre-charge workaround)");
    }
    if (disabled("DLC_NO_MK_DUEL")) {
        g_noMkDuel = true;
        Log("[duel] DLC_NO_MK_DUEL set -- DuelPack swap DISABLED");
    }
    if (disabled("DLC_NO_MK_STREAM")) {
        g_noMkStream = true;
        Log("[mk] DLC_NO_MK_STREAM set -- lod_dlc streaming fix DISABLED (observe only)");
    }
    if (disabled("DLC_NO_MK_MATERIAL_RESET")) {
        g_noMkMaterialReset = true;
        Log("[mkmat] DLC_NO_MK_MATERIAL_RESET set -- the King's leaked material values are NOT reset at spawn");
    }
    if (disabled("DLC_MK_LOD")) {
        g_mkLodEnabled = true;
        Log("[mk] DLC_MK_LOD set -- load-on-demand requests ENABLED (may hang the boot)");
    }
    if (disabled("DLC_NO_RULE_BOOKS")) {
        g_graphBooksEnabled = false;
        Log("[dlc] DLC_NO_RULE_BOOKS set -- GraphRuleBook load requests disabled");
    }
    if (disabled("DLC_FORCE_RULES")) {
        g_forceRuleRuntime = true;
        Log("[dlc] DLC_FORCE_RULES: RuntimeEnabled forced on every merged rule -- "
            "EnableGraphRuleExecution2's gating will have no effect");
    }
    {   // numeric overrides: DLC_CHARGE_DIST=<f> / DLC_CLASH_DIST=<f>
        const char* p = strstr(cfg, "DLC_CHARGE_DIST=");
        if (p) { g_chargeDistOverride = static_cast<float>(atof(p + 16));
                 Log("[charge] DLC_CHARGE_DIST=%.2f (overriding the authored band)",
                     g_chargeDistOverride); }
        p = strstr(cfg, "DLC_CLASH_DIST=");
        if (p) { g_clashDistOverride = static_cast<float>(atof(p + 15));
                 Log("[charge] DLC_CLASH_DIST=%.2f (overriding TriggerClashDistance)",
                     g_clashDistOverride); }
    }
    if (disabled("DLC_MERGE_CLASH_BOOKS")) {
        g_clashBooksMerge = true;
        Log("[clash] DLC_MERGE_CLASH_BOOKS set -- clash books merged into every root book (old behaviour)");
    }
    if (disabled("DLC_NO_CLASH_BOOKS")) {
        g_clashBooksEnabled = false;
        Log("[clash] DLC_NO_CLASH_BOOKS set -- level-bundle clash books will NOT be requested");
    }
    BP(PatchRuleProbes());
    Log("[cc] charge/clash engine hooks NOT installed -- the mechanic is chargeclash.dll's");
    BP(PatchPeekMessageCallSite());
    BP(PatchWindowTitle());
    BP(PatchSetRootMission());
    BP(PatchLoadBundle());
    BP(PatchLoaderBundleCallSite());
    BP(PatchCreateByUidProbe());
    BP(PatchDeserSlotProbe());
    if (AddVectoredExceptionHandler(1, &LogFlushOnAccessViolation))
        Log("[dlc] log flush-on-access-violation handler installed");
    BP(PatchReqLoad());
    BP(PatchSendEventClipGuard());
    BP(PatchClipWalkProbe());
    if (!disabled("DLC_LEAK_PROBE")) BP(PatchStackLeakProbes());
    if (!disabled("DLC_NO_WEAKSTATE_ADDON")) BP(PatchDuelWeakStateAddon());
    else Log("[weak] DLC_NO_WEAKSTATE_ADDON set: DLC enemies keep the base-game weak states (PC default)");
    if (g_logEnabled && disabled("DLC_DUEL_PROBE")) { BP(PatchDuelEventProbe()); BP(PatchQueuedCheckProbe()); }   // diagnostic: MK duel events
    BP(PatchFmResetHook());
    if (!disabled("DLC_NO_STRUGGLE_NO_ELIKA")) BP(PatchStruggleNoElika());
    else Log("[struggle] DLC_NO_STRUGGLE_NO_ELIKA set: StruggleWithoutElika not ported this run");
    if (!disabled("DLC_NO_ELIKA_NO_WEAK")) BP(PatchElikaNoWeak());
    else Log("[weak] DLC_NO_ELIKA_NO_WEAK set: ElikaDoesNotActivateWeakState not ported this run");
    if (!disabled("DLC_NO_INVULNERABLE")) BP(PatchInvulnerableEnemy());
    else Log("[invul] DLC_NO_INVULNERABLE set: InvulnerableEnemy not ported this run");
    if (!disabled("DLC_NO_CLASH_HIT_IGNORE")) BP(PatchClashHitIgnore());
    else Log("[clash] DLC_NO_CLASH_HIT_IGNORE set: DuelDamageType_Clash hits take PC's default branch");
    if (!disabled("DLC_NO_PAIRHIT_FIX")) BP(PatchPairHitStaleSwitch());
    else Log("[weak] DLC_NO_PAIRHIT_FIX set: stale pair-hit state-switch mark not cleared");
    if (!disabled("DLC_NO_ABILITYCLIP_GUARD")) BP(PatchAbilityClipGuard());
    else Log("[ability] DLC_NO_ABILITYCLIP_GUARD set: AbilitySetClip teardown guard off");
    if (!disabled("DLC_NO_FX_KEEPRUNNING")) BP(PatchFxKeepRunning());
    else Log("[fxkeep] DLC_NO_FX_KEEPRUNNING set: FX instances die when a target operator loses its target (PC default)");
    if (disabled("DLC_NO_FIELD_SEED")) {
        g_dlcFieldSeed = false;
        Log("[dlc] DLC_NO_FIELD_SEED set: DLC objects keep zeroed reference/embedded fields (old behaviour)");
    }
    BP(PatchResetCamera());
    g_keepOutroTeleport = disabled("DLC_SHAPESHIFTER4_TELEPORT");
    BP(PatchOutroTeleport());
    BP(PatchPageShowGate());
    g_noComponentDetach = disabled("DLC_NO_COMPONENT_DETACH");
    g_noUnitReload      = disabled("DLC_NO_GLOBAL_UNIT_RELOAD");
    BP(PatchLoadExitGlobalEntities());
    BP(PatchDistortionEntryGuard());
    if (disabled("DLC_SUPPRESS_HUD_IN_HOLD")) {
        g_suppressHudInHold = true;
        Log("[world] DLC_SUPPRESS_HUD_IN_HOLD set: mid-hold P_HUD activations will be suppressed");
    }
    g_mstateDumpEnabled = g_logEnabled && disabled("DLC_MISSION_STATE_DUMP");   // diagnostic, needs DLC_LOG too
    g_noKeyProbe = disabled("DLC_NO_SHADER_KEY_PROBE");
    BP(InstallShaderKeyProbe());
    if (disabled("DLC_NO_TUTORIAL_TEXT")) {
        g_noTutText = true;
        Log("[tut] DLC_NO_TUTORIAL_TEXT set: DLC tutorial prompts show the localization error");
    }
    BP(PatchTutorialText());
    if (disabled("DLC_NO_SUBTITLES")) {
        g_noSubs = true;
        Log("[subs] DLC_NO_SUBTITLES set: the DLC LocalizationPackage is not merged");
    }
    if (disabled("DLC_NO_GLYPH_FIX")) {
        g_noGlyphFix = true;
        Log("[subs] DLC_NO_GLYPH_FIX set: DLC strings keep U+2018/U+2019/U+2026, which the "
            "subtitle font draws as empty boxes");
    }
    g_alertBackButton = (int)CfgFloat("DLC_ALERT_BACK_BUTTON", (float)g_alertBackButton);
    if (g_alertBackButton < 0 || g_alertBackButton > 16) g_alertBackButton = 3;
    if (disabled("DLC_NO_OASISINFO")) {
        g_noOasis = true;
        Log("[oasis] DLC_NO_OASISINFO set: DLC ExtraOasisInfo records are not registered, so "
            "spoken DLC lines resolve no subtitle");
    }
    if (disabled("DLC_NO_HOLD_LOADSCREEN")) {
        g_holdKeepLoadScreen = false;
        Log("[world] DLC_NO_HOLD_LOADSCREEN set: the menu manager keeps whatever handler it has "
            "during a held transition (the black flash comes back)");
    }
    if (disabled("DLC_EARLY_LOADSCREEN")) {
        g_earlyLoadScreen = true;
        Log("[world] DLC_EARLY_LOADSCREEN set: the loading screen is adopted early on the "
            "save-load path too (re-enables the 2026-09-20 experiment)");
    }
    if (disabled("DLC_NO_UID_LOCK_GUARD")) {
        g_uidLockGuardRelease = false;
        Log("[dlc] DLC_NO_UID_LOCK_GUARD set: uid-map lock leaks are logged but not released");
    }
    if (disabled("DLC_NO_UID_TEARDOWN")) {
        g_dlcUidTeardown = false;
        Log("[dlc] DLC_NO_UID_TEARDOWN set: DLC class slot 8 stays a no-op (registrations are never erased)");
    }
    if (disabled("DLC_NO_UID_REGISTER")) {
        g_dlcUidRegister = false;
        Log("[dlc] DLC_NO_UID_REGISTER set: DLC objects are not registered by uid (old behaviour)");
    }
    BP(PatchGraphTreeBuild());
    BP(PatchClipListProbe());
    BP(PatchBhvTickGuard());
    BP(PatchSpawnProbes());
    if (disabled("DLC_BOOT_WORLD")) {
        Log("[dlc] boot world: DLC_BOOT_WORLD set -- the DEFAULT world is redirected to "
            "DLCWorld, so the main menu's New Game will start the Epilogue too");
        BP(PatchBootWorld());
    }

    // always on, so a run without DLC_BOOT_WORLD gives a comparable baseline
    BP(PatchBootProbes());
    BP(PatchArchiveLookup());

    if (disabled("DLC_NO_REGISTER")) {
        Log("[dlc] BISECT: class registration hook DISABLED via DLC_NO_REGISTER");
    } else if (!BGB("PatchCallSite", PatchCallSite)) {
        Log("[dlc] WARNING: class registration hook NOT installed, DLC classes will NOT be registered");
    }
    if (disabled("DLC_NO_KIND1")) {
        Log("[dlc] BISECT: kind=1 allocator fallback DISABLED via DLC_NO_KIND1");
    } else if (!BGB("PatchKind1Fallback", PatchKind1Fallback)) {
        Log("[dlc] WARNING: kind=1 allocator fallback NOT installed");
    }
    if (disabled("DLC_NO_AE8C30")) {
        Log("[dlc] BISECT: sub_AE8C30 guard DISABLED via DLC_NO_AE8C30");
    } else if (!BGB("PatchSubAE8C30", PatchSubAE8C30)) {
        Log("[dlc] WARNING: sub_AE8C30 guard NOT installed");
    }
    if (disabled("DLC_NO_STREAMED_AUDIO")) {
        Log("[dlc] BISECT: DLC streamed-audio mount DISABLED via DLC_NO_STREAMED_AUDIO");
    } else if (!BGB("PatchStreamedMount", PatchStreamedMount)) {
        Log("[dlc] WARNING: DLC streamed audio NOT mounted, DLC-only dialogue will be silent");
    }
    // Opt-in (DLC_SHUTDOWN_DEFER_OFF), kept for bisection only: changes retail teardown. The crash it
    // was written for (0x50E415) was VtableNoOpStub's arity.
    if (disabled("DLC_SHUTDOWN_DEFER_OFF")) {   // token present == opt in
        BP(PatchShutdownDeferredDelete());
    }
    // (the null-audio guard lives inside SubCB1330Hook, see PatchBootProbes)
    if (disabled("DLC_NO_SHADER_PROBE")) {
        Log("[dlc] BISECT: shader-miss probe DISABLED via DLC_NO_SHADER_PROBE");
    } else {
        BP(PatchShaderMissProbe());
    }
    g_epilogueAlert = !disabled("DLC_NO_EPILOGUE_ALERT");   // on unless switched off
    if (!g_epilogueAlert) Log("[dlc] DLC_NO_EPILOGUE_ALERT set: Epilogue starts a new game without the alert");
    // PatchNewGamePrep always installs: it restores the retail world when the menu's own New Game runs.
    // The other two only serve the alert.
    BP(PatchNewGamePrep());
    g_loadSettleMs = static_cast<uint32_t>(CfgFloat("DLC_LOAD_SETTLE_MS", static_cast<float>(g_loadSettleMs)));
    if (!disabled("DLC_NO_LOAD_SETTLE")) BP(PatchLoadGate());
    if (!disabled("DLC_NO_DLC_CREDITS")) BP(PatchDlcCredits());
    // the main-menu and Load Game entry hooks also carry the runtime world switch
    g_noWorldSwitch = disabled("DLC_NO_WORLD_SWITCH");
    g_noOptionsCarry = disabled("DLC_NO_OPTIONS_CARRY");
    if (g_noWorldSwitch) Log("[world] DLC_NO_WORLD_SWITCH set: transitions are never held");
    g_noPreloadModels = disabled("DLC_NO_PRELOAD_MODELS");
    g_noForcedReload  = disabled("DLC_NO_FORCED_RELOAD");
    if (g_noPreloadModels) Log("[world] DLC_NO_PRELOAD_MODELS set: Epilogue save loads do not preload the DLC enemy models");
    if (g_noForcedReload)  Log("[world] DLC_NO_FORCED_RELOAD set: Epilogue save loads reuse a current DLCWorld");
    g_noHoldDlcBooks = disabled("DLC_NO_HOLD_RULEBOOKS");
    if (g_noHoldDlcBooks) Log("[world] DLC_NO_HOLD_RULEBOOKS set: DLC rule books are not held across the load");
    g_switchNoBootRefMode = disabled("DLC_SWITCH_NO_BOOT_REFMODE");
    if (g_switchNoBootRefMode) Log("[world] DLC_SWITCH_NO_BOOT_REFMODE set: runtime world loads in mode 0");
    // Load first by default: unloading POP0WORLD first leaves a frame with no world, and DLCWorld's
    // synchronous load freezes the screen on it (black flash). DLC_SWITCH_UNLOAD_FIRST restores it.
    if (disabled("DLC_SWITCH_UNLOAD_FIRST")) {
        g_switchLoadFirst = false;
        Log("[world] DLC_SWITCH_UNLOAD_FIRST set: the old world unloads before the new one loads");
    }
    g_noRootRestart = disabled("DLC_NO_ROOT_RESTART");
    if (g_noRootRestart) Log("[mission] DLC_NO_ROOT_RESTART set: the base mission root is not restarted after a switch");
    g_noQuitUnload = disabled("DLC_NO_QUIT_UNLOAD");
    if (g_noQuitUnload) Log("[world] DLC_NO_QUIT_UNLOAD set: quitting the Epilogue keeps DLCWorld current");
    BP(PatchMenuStateProbe());
    BP(PatchLoadGameProbe());
    if (!g_noQuitUnload) BP(PatchLeaveSessionProbe());
    BP(PatchLoadSaveFinishGuard());
    if (g_epilogueAlert) BP(PatchAlertConsoleInputs());
    if (!disabled("DLC_NO_PAUSE_PROBE")) BP(PatchPauseListProbe());   // read-only, issue #25
    if (!disabled("DLC_NO_MENU_PASS_DIRECT")) BP(PatchWorldSetDirectMenuPass());   // X360 parity, issue #25

    g_forcePlainBank = disabled("DLC_PLAIN_SHADER_BANK");   // token present == opt in
    if (g_forcePlainBank) Log("[dlc] DLC_PLAIN_SHADER_BANK set: will force the uncompressed bank");
    BP(PatchBankOpenProbe());
    if (!disabled("DLC_NO_UNLOAD_PROBE")) {
        BP(PatchUnloadProbe());
    }
    if (disabled("DLC_CATALOG_PROBE")) {      // diagnostic, opt in: catalog/registry dumps during boot
        CloseHandle(CreateThread(nullptr, 0, CatalogProbeThread, nullptr, 0, nullptr));
    }
    if (disabled("DLC_TRACE_NESTED")) { g_traceNested = true; Log("[dlc] nested-object trace ENABLED"); }
    if (!disabled("DLC_NO_CP_HOOK")) {
        BP(PatchContentPackageCtor());
    }
    if (disabled("DLC_NO_MENU")) {
        Log("[dlc] BISECT: bonus content menu entry DISABLED via DLC_NO_MENU");
    } else if (!BGB("PatchBonusContentMenu", PatchBonusContentMenu)) {
        Log("[dlc] WARNING: bonus content menu entry NOT installed");
    }
    if (disabled("DLC_NO_MENU_PROBE")) {
        Log("[dlc] BISECT: menu item probe DISABLED via DLC_NO_MENU_PROBE");
    } else {
        BP(PatchMenuInputProbe());
        g_dumpEntries = disabled("DLC_DUMP_ENTRIES");   // same cfg/env mechanism, used as an opt-IN
        g_noPopulate = disabled("DLC_NO_POPULATE");
        g_noPageBuild = disabled("DLC_NO_PAGEBUILD");
        // superseded by PatchMainMenuBuilder; DLC_INSERT_ITEM keeps the old insertion for comparison
        g_insertItem = disabled("DLC_INSERT_ITEM");
        if (!disabled("DLC_NO_ADDITEM_PROBE")) BP(PatchAddItemProbe());
        if (!disabled("DLC_NO_PAGE_PROBE")) BP(PatchPageActivateProbe());
        if (!disabled("DLC_NO_CLOSE_PROBE")) BP(PatchMenuCloseProbe());
        if (!disabled("DLC_NO_PAGESHOW_PROBE")) BP(PatchPageShowProbe());
        if (!disabled("DLC_NO_TRANS_PROBE")) BP(PatchTransitionProbe());
        if (!disabled("DLC_NO_EVENT_PROBE")) BP(PatchMenuEventProbe());
        if (!BGB("PatchMainMenuBuilder", PatchMainMenuBuilder)) Log("[dlc] WARNING: main menu Epilogue entry NOT installed");
        CloseHandle(CreateThread(nullptr, 0, MenuWatchThread, nullptr, 0, nullptr));
    }
    // Not installed: saveload.dll ports the X360 save rules (X01..X0B codes, AUTODLC, content-key list
    // filter, world by save code) and owns the LoadFromFile call at 0x6DF654.
    (void)&PatchNameErrorString;
    (void)&PatchLoadFromFile;
    EpilogueModeFinalize();   // the base game starts vanilla; the Epilogue-only groups come on when it is entered
}

// Steam DRM: the wrapper at the .bind entry point decrypts .text and jumps to the real entry point
// (0xB076BD), whose first call, in __security_init_cookie, goes through the import slot 0xD25274
// (GetSystemTimeAsFileTime). .rdata is not encrypted, so that slot can be hooked from DllMain; its
// first call with the code decrypted installs the patches before any game code runs.
static const uintptr_t ADDR_IAT_GETSYSTEMTIMEASFILETIME = EXE(0x00D25274);
static const uintptr_t ADDR_CODE_PROBE = EXE(0x00855477);   // `call sub_50F0B0`, E8 once decrypted
typedef void (WINAPI* GetSystemTimeAsFileTime_t)(LPFILETIME);
static GetSystemTimeAsFileTime_t g_realGetSystemTimeAsFileTime = nullptr;
static volatile LONG g_patchesInstalled = 0;

static bool CodeDecrypted() {   // and it is a build we know: the call goes where it should
    __try {
        return *reinterpret_cast<volatile uint8_t*>(ADDR_CODE_PROBE) == 0xE8 &&
               ADDR_CODE_PROBE + 5 + *reinterpret_cast<volatile int32_t*>(ADDR_CODE_PROBE + 1) == ADDR_SUB_50F0B0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// A wrapped exe starts outside .text. If the code is not ours and nothing is there to decrypt it, this
// is a build we don't know.
static bool ExeIsWrapped() {
    const IMAGE_NT_HEADERS* nt = exe::Headers();
    if (!nt) return false;
    const DWORD entry = nt->OptionalHeader.AddressOfEntryPoint;
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        if (strncmp(reinterpret_cast<const char*>(s[i].Name), ".text", 8) == 0)
            return entry < s[i].VirtualAddress || entry >= s[i].VirtualAddress + s[i].Misc.VirtualSize;
    return true;
}

static void SetImportSlot(void* value) {
    void** slot = reinterpret_cast<void**>(ADDR_IAT_GETSYSTEMTIMEASFILETIME);
    DWORD old;
    if (VirtualProtect(slot, 4, PAGE_READWRITE, &old)) { *slot = value; VirtualProtect(slot, 4, old, &old); }
}

static void WINAPI DrmEntryHook(LPFILETIME ft) {
    if (CodeDecrypted() && InterlockedExchange(&g_patchesInstalled, 1) == 0) {
        SetImportSlot(reinterpret_cast<void*>(g_realGetSystemTimeAsFileTime));
        Log("[dlc] Steam DRM exe: code decrypted, installing patches");
        InstallPatches();
    }
    g_realGetSystemTimeAsFileTime(ft);
}

static bool DeferPatchesUntilDecrypted() {
    void* real = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetSystemTimeAsFileTime"));
    void* cur = *reinterpret_cast<void**>(ADDR_IAT_GETSYSTEMTIMEASFILETIME);
    if (!real || cur != real) {
        Log("[dlc] Steam DRM exe: import slot %08x is %p, not GetSystemTimeAsFileTime (%p) -- cannot defer",
            static_cast<unsigned>(ADDR_IAT_GETSYSTEMTIMEASFILETIME), cur, real);
        return false;
    }
    g_realGetSystemTimeAsFileTime = reinterpret_cast<GetSystemTimeAsFileTime_t>(real);
    SetImportSlot(reinterpret_cast<void*>(&DrmEntryHook));
    Log("[dlc] Steam DRM exe: code is encrypted, patches wait for the real entry point");
    return true;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        // Every patch can be switched off from dlc_dll.cfg next to the exe, so a crash can be
        // bisected without rebuilding. Read first: DLC_LOG decides whether anything is logged.
        if (FILE* cf = fopen("dlc_dll.cfg", "rb")) {
            size_t n = fread(g_cfg, 1, sizeof(g_cfg) - 1, cf);
            g_cfg[n] = 0;
            fclose(cf);
        }
        g_logEnabled = CfgHas("DLC_LOG");
        // Keep one previous run; before anything logs, or the open log can't be renamed. The DRM
        // exe loads this DLL twice per launch, so only a log last written over 15 s ago is a
        // previous run.
        if (g_logEnabled) {
            WIN32_FILE_ATTRIBUTE_DATA fa;
            if (GetFileAttributesExA("dlc_dll_log.txt", GetFileExInfoStandard, &fa)) {
                FILETIME nowFt; GetSystemTimeAsFileTime(&nowFt);
                const ULONGLONG now = (static_cast<ULONGLONG>(nowFt.dwHighDateTime) << 32) | nowFt.dwLowDateTime;
                const ULONGLONG wr  = (static_cast<ULONGLONG>(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime;
                if (now > wr && now - wr > 15ULL * 10000000ULL) {
                    remove("dlc_dll_log_prev.txt");
                    rename("dlc_dll_log.txt", "dlc_dll_log_prev.txt");
                }
            }
        }
        if (!CodeDecrypted() && !ExeIsWrapped()) {
            // Unknown build: every address would be wrong. Forward the input DLL and touch nothing else.
            g_logEnabled = true;
            const IMAGE_NT_HEADERS* nt = exe::Headers();
            Log("[dlc] this game exe is not supported (PE timestamp %08X, entry point %08X): the game runs without the Epilogue",
                nt ? nt->FileHeader.TimeDateStamp : 0, nt ? nt->OptionalHeader.AddressOfEntryPoint : 0);
            LoadRealDinput8();
            return TRUE;
        }
        HookMainLoop();
        Log("[dlc] game exe: %s", exe::g_isGog ? "GOG" : "Steam");
        Log("[dlc] DLL attached, module=%p", hModule);
        if (g_cfg[0]) Log("[dlc] dlc_dll.cfg: %s", g_cfg);
        if (!LoadRealDinput8()) {
            Log("[dlc] WARNING: real dinput8.dll proxy setup failed, game input WILL be broken");
        }
        auto disabled = [](const char* v) -> bool { return CfgHas(v); };
        if (!disabled("DLC_NO_DLC_FOLDER")) PatchDlcFolderImports();   // DLC forges may live in dlc/
        if (CodeDecrypted()) InstallPatches();
        else if (!DeferPatchesUntilDecrypted()) Log("[dlc] WARNING: game code unreadable, no patches installed");
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_realDinput8) FreeLibrary(g_realDinput8);
    }
    return TRUE;
}
