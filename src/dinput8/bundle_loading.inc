extern "C" void __cdecl LogArchiveLookup(uint8_t* archive) {
    static int nullHits = 0;
    static const char* seen[32] = {0};
    static int nSeen = 0;

    if (!archive) {
        if (nullHits++ < 4) Log("[dlc] archive lookup: NULL archive object");
        return;
    }
    void* index = *reinterpret_cast<void**>(archive + 0x28);
    const char* name = reinterpret_cast<const char*>(archive + 44);

    if (!index) {
        if (nullHits++ < 12) {
            Log("[dlc] archive lookup: NO INDEX (+0x28 == 0) obj=%p name=\"%s\" "
                "handle=%p gamehandle=%p", archive, name,
                *reinterpret_cast<void**>(archive + 300),
                *reinterpret_cast<void**>(archive + 304));
        }
        return;
    }
    // one line per distinct indexed archive
    for (int i = 0; i < nSeen; ++i) if (seen[i] == name) return;
    if (nSeen < 32) {
        seen[nSeen++] = name;
        Log("[dlc] archive lookup: ok obj=%p index=%p name=\"%s\"", archive, index, name);
    }
}

__declspec(naked) void ArchiveLookupHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+40]           // arg_0 = the archive object
        push eax
        call LogArchiveLookup
        add esp, 4
        popfd
        popad
        // displaced prologue, then resume
        mov ecx, [esp+8]
        push esi
        jmp [g_resume509BD0]
    }
}

static bool PatchArchiveLookup() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_509BD0), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] archive lookup hook: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_509BD0);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ArchiveLookupHook)
                                       - (ADDR_SUB_509BD0 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_509BD0), 5, oldProtect, &oldProtect);
    Log("[dlc] archive lookup hook: redirected %08x to %p", ADDR_SUB_509BD0, &ArchiveLookupHook);
    return true;
}

// World registry: PS3 registers "DLCWorld" -> 0x60AE0000, PC never does.
// PS3 FUN_00baa478 and PC sub_9CA650 are the same Deserialize, field for field:
//     0xFBB63E47 -> +0x08      0xEFBB8B74 -> +0x0C      0xBB96607D[] -> +0x10
//     0x830B78C0[] (8-byte elements) -> +0x1C           0x2CD00478 -> +0x18
// and the object is dword_F0E868: {const char* name, u32 id} array at +0x1C, packed count at +0x20.
// PS3 ends with one extra call, FUN_00b6f460:
//     bl  0x000df128      ; local.name = "DLCWorld"
//     lis r0,0x60ae       ; r0 = 0x60AE0000
//     stw r0,0x74(r1)     ; local.id  = 0x60AE0000
//     bl  0x00b6f2c0      ; insert {name,id} at index 0 of this+0x1C
// Without it sub_96AD80 returns 0 for "DLCWorld" and sub_407150 skips the world.
// Patched at the tail (0x9CA7E4, `pop edi/esi/ebp/ebx; retn 4`, 7 bytes) so the body runs first;
// esi is this+0x18 there (`add esi,18h` at 0x9CA7D4). The table is extended rather than the lookup
// hooked because dword_F0E868 has 48 consumers and sub_96AD80 only 3.
static const uintptr_t ADDR_REGISTRY_TAIL = EXE(0x009CA7E4);
static const uint32_t  DLCWORLD_ID        = 0x60AE0000;
static const char      kDlcWorldName[]    = "DLCWorld";

// The mission root needs the same entry. sub_406EE0 resolves /mission through
// sub_96AD80(dword_F0E868, name); on a miss it gets the null handle, requests nothing and never
// calls SetRootMission (sub_A88F30), silently: no mission graph runs. The id is the resource's
// own uid: DLC_Root (MissionItemList, typehash da431c16) = 0xD3258002, root of the DLC mission graph.
static const uint32_t  DLCROOT_ID         = 0xD3258002;
static const char      kDlcRootName[]     = "DLC_Root";

struct WorldEntry { const char* name; uint32_t id; };

// The DLC actor forge DataPC_lod_dlc.forge. sub_915C30 maps a uid to its archive index through
// this table:
//     sub_96AE00(dword_F0E868, uid) -> world name -> "_%s" -> "PC%s" -> sub_523E20
// so "lod_dlc" resolves to DataPC_lod_dlc.forge, as "DLCWorld" does to DataPC_DLCWorld.forge. The
// twelve lod_dlc bundle roots (= DLCLoadOnDemandAddon.LoadOnDemandObjects) are registered under it.
static const char kLodDlcName[] = "lod_dlc";

// everything added to the shared name->uid table
static const WorldEntry kDlcRegistryAdds[] = {
    { kDlcWorldName, DLCWORLD_ID },
    { kDlcRootName,  DLCROOT_ID  },
    { kLodDlcName,   0x8DF08066u },   // ACT_King_Cor   (the Mourning King)
    { kLodDlcName,   0x28620445u },   // Hunter
    { kLodDlcName,   0x65118002u },   // Big_Defense
    { kLodDlcName,   0x187AC005u },   // LocalizationPackage_English
    { kLodDlcName,   0x187AC006u },   // LocalizationPackage_Japanese
    { kLodDlcName,   0x187AC007u },   // LocalizationPackage_Korean
    { kLodDlcName,   0x187AC008u },   // LocalizationPackage_German
    { kLodDlcName,   0x187AC009u },   // LocalizationPackage_French
    { kLodDlcName,   0x187AC00Au },   // LocalizationPackage_Italian
    { kLodDlcName,   0x187AC00Bu },   // LocalizationPackage_Spanish
    { kLodDlcName,   0x187AC00Cu },   // LocalizationPackage_Czech
    { kLodDlcName,   0x187AC00Du },   // LocalizationPackage_Dutch
};

extern "C" void __cdecl AppendDlcWorld(uint8_t* esiAtTail) {
    static bool done = false;
    if (done) return;

    uint8_t* self = esiAtTail - 0x18;
    WorldEntry** pArr    = reinterpret_cast<WorldEntry**>(self + 0x1C);
    uint32_t*    pPacked = reinterpret_cast<uint32_t*>(self + 0x20);

    if (IsBadReadPtr(pArr, 8)) { Log("[dlc] world registry: bad object %p", self); return; }
    WorldEntry* arr    = *pArr;
    uint32_t    packed = *pPacked;
    uint32_t    count  = packed & 0x3FFF;
    uint32_t    cap    = (packed >> 14) & 0x3FFF;
    if (!arr) { Log("[dlc] world registry: null array on %p", self); return; }

    // Diagnostic: report the retail counterparts too, so a miss is visible
    const char* probe[] = { "POP0WORLD", "pop0_root", kDlcWorldName, kDlcRootName };
    for (int q = 0; q < 4; ++q) {
        uint32_t got = 0; bool hit = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (arr[i].name && !IsBadReadPtr(arr[i].name, 1) && _stricmp(arr[i].name, probe[q]) == 0) {
                got = arr[i].id; hit = true; break;
            }
        }
        Log("[dlc] name->uid table: \"%s\" %s", probe[q],
            hit ? "present" : "ABSENT");
        if (hit) Log("[dlc]      id=%08x", got);
    }

    // match on the id: the twelve lod_dlc roots share one name
    const WorldEntry* pending[_countof(kDlcRegistryAdds)];
    uint32_t npending = 0;
    for (uint32_t k = 0; k < _countof(kDlcRegistryAdds); ++k) {
        bool present = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (arr[i].id == kDlcRegistryAdds[k].id) {
                Log("[dlc] world registry: id=%08x already present (\"%s\") -- not inserting",
                    kDlcRegistryAdds[k].id,
                    (arr[i].name && !IsBadReadPtr(arr[i].name, 1)) ? arr[i].name : "?");
                present = true;
                break;
            }
        }
        if (!present) pending[npending++] = &kDlcRegistryAdds[k];
    }
    if (npending == 0) { done = true; return; }

    if (count + npending <= cap) {
        // room reserved: insert at the front, as PS3 does
        memmove(arr + npending, arr, count * sizeof(WorldEntry));
        for (uint32_t k = 0; k < npending; ++k) arr[k] = *pending[k];
        *pPacked = (packed & ~0x3FFFu) | (count + npending);
        for (uint32_t k = 0; k < npending; ++k) {
            Log("[dlc] world registry: inserted {\"%s\", %08x} in place at index %u "
                "(count %u -> %u, cap %u)", pending[k]->name, pending[k]->id, k,
                count, count + npending, cap);
        }
    } else {
        // full: move into a static table with spare capacity so the game never reallocs (frees) memory it
        // does not own
        static WorldEntry spare[2048];
        if (count + npending > 2048) {
            Log("[dlc] world registry: %u entries exceeds the spare table -- not inserting", count);
            return;
        }
        memcpy(spare + npending, arr, count * sizeof(WorldEntry));
        for (uint32_t k = 0; k < npending; ++k) spare[k] = *pending[k];
        *pArr    = spare;
        *pPacked = (2048u << 14) | (count + npending);
        for (uint32_t k = 0; k < npending; ++k) {
            Log("[dlc] world registry: relocated %u entries to %p and inserted "
                "{\"%s\", %08x} at index %u (was cap %u)",
                count, spare, pending[k]->name, pending[k]->id, k, cap);
        }
    }
    done = true;
}

// Diagnostic: mission graph. MissionItemList::Start (sub_AA72B0, slot 22) erases every item whose
// handle is unresolved:
//     if ((h[2] & 0x10000000) && h[0])  keep;  else  erase(index);
// Logging the array on entry shows dropped items. Hooked through the vtable (the 4-byte prologues
// do not fit a 5-byte jmp).
static const uintptr_t ADDR_VT_MILIST   = EXE(0x00D99E18);   // MissionItemList
static const uintptr_t ADDR_VT_MISCENE  = EXE(0x00D99F20);   // MissionItemSceneSequencer
static const uint32_t  VT_SLOT_START    = 22;           // called as vtable+88

typedef void (__thiscall* MissionStartFn)(void*);
static MissionStartFn g_origMIListStart  = nullptr;
static MissionStartFn g_origMISceneStart = nullptr;

// handle: [0] object [1] strong [2] users/flags (0x10000000 = resolved) [3] uid. Returns the uid,
// *obj when resolved.
static uint32_t HandleInfo(void* hRaw, void** objOut, bool* resolvedOut) {
    if (objOut) *objOut = nullptr;
    if (resolvedOut) *resolvedOut = false;
    uint32_t* h = reinterpret_cast<uint32_t*>(hRaw);
    if (!h || IsBadReadPtr(h, 16)) return 0;
    if (resolvedOut) *resolvedOut = (h[2] & 0x10000000u) != 0 && h[0] != 0;
    if (objOut)      *objOut      = reinterpret_cast<void*>(h[0]);
    return h[3];
}

// MissionItemSceneSequencer: MissionDataScene ref at +160, whose Entity ref is at +28. The entity
// uid names the sequencer (a7b94337 = DLC_01_SCE_CIN_Intro, b1328003 = 01_Elika_Runs).
static uint32_t SceneSeqEntityUid(void* self) {
    uint8_t* p = reinterpret_cast<uint8_t*>(self);
    if (!p || IsBadReadPtr(p + 160, 4)) return 0;
    void* ds = nullptr; bool res = false;
    HandleInfo(*reinterpret_cast<void**>(p + 160), &ds, &res);
    if (!res || !ds || IsBadReadPtr(reinterpret_cast<uint8_t*>(ds) + 28, 4)) return 0;
    return HandleInfo(*reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(ds) + 28), nullptr, nullptr);
}

extern "C" void __cdecl LogMIListStart(void* self) {
    // generous cap: the base game boots its own 25 lists before the DLC world loads
    static int n = 0;
    if (n++ > 4000) return;
    uint8_t* p = reinterpret_cast<uint8_t*>(self);
    if (!p || IsBadReadPtr(p + 156, 8)) { Log("[mission] List::Start self=%p (unreadable)", self); return; }
    void**   arr    = *reinterpret_cast<void***>(p + 156);
    uint32_t packed = *reinterpret_cast<uint32_t*>(p + 160);
    uint32_t count  = packed & 0x3FFF;
    Log("[mission] List::Start self=%p  items=%u", self, count);
    if (!arr || IsBadReadPtr(arr, count * 4)) { Log("[mission]    (item array unreadable)"); return; }
    for (uint32_t i = 0; i < count && i < 32; ++i) {
        void* obj = nullptr; bool res = false;
        uint32_t uid = HandleInfo(arr[i], &obj, &res);
        Log("[mission]    item[%u] uid=%08x %s obj=%p", i, uid,
            res ? "RESOLVED" : "*** UNRESOLVED -> WILL BE DROPPED ***", obj);
    }
}

// the six DLC_01_Entrance sequencers. MISceneSeq::Start zeroes the state at +152 (Init/Run/Finalize)
struct SeqWatch { void* self; uint32_t ent; const char* nm; int lastState; int lastPend; };
static SeqWatch g_seqWatch[8];
static uint32_t g_seqWatchN = 0;

static const struct { uint32_t ent; const char* nm; } kEntranceChain[] = {
    { 0xa7b94337, "01_Intro_CINEMATIC"  },
    { 0xb1328003, "01_Elika_Runs"       },
    { 0xe9aa8011, "01_Elika_Runs_More"  },
    { 0xc4d643dc, "01_Fight_MK_Intro"   },
    { 0xeaff053d, "01_Fight_MK_Taunts"  },
    { 0xc576c000, "01_Fight_MK_Outro"   },
};

extern "C" void __cdecl LogMISceneStart(void* self) {
    static int n = 0;
    uint32_t ent = SceneSeqEntityUid(self);
    for (uint32_t k = 0; k < _countof(kEntranceChain); ++k) {
        if (kEntranceChain[k].ent != ent) continue;
        bool known = false;
        for (uint32_t i = 0; i < g_seqWatchN; ++i)
            if (g_seqWatch[i].self == self) { known = true; break; }
        if (!known && g_seqWatchN < _countof(g_seqWatch)) {
            g_seqWatch[g_seqWatchN].self      = self;
            g_seqWatch[g_seqWatchN].ent       = ent;
            g_seqWatch[g_seqWatchN].nm        = kEntranceChain[k].nm;
            g_seqWatch[g_seqWatchN].lastState = -1;
            g_seqWatch[g_seqWatchN].lastPend  = -1;
            ++g_seqWatchN;
            // MissionItem flags (same on PS3 and PC): byte 92 bit0 IsLoadingUnit, bit1 IsMilestone, bit2
            // IsPersistent; byte93 WasEverCompleted, byte94 WasEverPlayed, byte95 IsAlwaysLoaded.
            // IsLoadingUnit makes the mission system build a MissionLoadUnit for the item.
            uint8_t* mi = reinterpret_cast<uint8_t*>(self);
            if (!IsBadReadPtr(mi + 96, 8)) {
                uint8_t f92 = mi[92];
                Log("[mission] WATCH  %-20s self=%p sceneEntity=%08x  flags92=%02x "
                    "(IsLoadingUnit=%d IsMilestone=%d IsPersistent=%d) WasEverCompleted=%d "
                    "WasEverPlayed=%d IsAlwaysLoaded=%d",
                    kEntranceChain[k].nm, self, ent, f92,
                    (f92 & 1) ? 1 : 0, (f92 & 2) ? 1 : 0, (f92 & 4) ? 1 : 0,
                    mi[93], mi[94], mi[95]);
            } else {
                Log("[mission] WATCH  %-20s self=%p sceneEntity=%08x (flags unreadable)",
                    kEntranceChain[k].nm, self, ent);
            }
        }
        break;
    }
    if (n++ > 4000) return;
    Log("[mission] SceneSeq::Start self=%p  sceneEntity=%08x", self, ent);
}

// Mourning King probe. DLCBehaviorAddon 0xb6d04083 targets one base-game object, 0x8DF08066,
// and turns it into the Mourning King by swapping its DuelPack and adding ActionBlocks
// (DLCBehaviorAddon::Apply = PS3 sub_51F1B8). Checks the target resolves on PC.
static const uint32_t UID_MK_TARGET     = 0x8DF08066;   // the base-game object to rewrite
static const uint32_t UID_MK_ADDON      = 0xB6D04083;   // DLCBehaviorAddon for the MK
static const uint32_t UID_MK_DUELPACK   = 0xB6D0435A;   // DuelPackAddon_MourningKing
static const uint32_t UID_MK_ACTIONBLK  = 0xB6D04434;   // MourningKing_Addon (ActionBlock)
static const uint32_t UID_DLC_WORLDCOMP = 0x8C450373;   // DLCWorldComponent (holds all 18 addons)

static const uint32_t UID_MK_SPAWNER    = 0x651DC001;   // DLC_01_SPAWNER_MK (entrance)
static const uint32_t UID_KING_CORRUPTED= 0x8DF08064;   // King_Corrupted (th f29157b2)

// DLCLoadOnDemandAddon, ported from the PS3 EBOOT.
//   01_Fight_MK_Intro -> scene DLC_01_SCE_MK_Fight_Intro -> DLC_01_SPAWNER_MK (NPCSpawner)
//     -> SpawnedCharacterSpecification: EntityPack King_Corrupted, TemplateEntity 0x8DF08066
// The template lives in DataPC_lod_dlc.forge (bundle ACT_King_Cor), which loads only when its
// contents are registered as on-demand. On PS3 that is DLCLoadOnDemandAddon (uid 0xa741c06c, class
// 0xBD6D533B, LoadOnDemandObjects @+8 = 12 uids), which PC cannot apply. This issues the request
// sub_406EE0 uses for the mission root, for each uid:
//     handle = sub_513BC0(&refMgr, uid, 0);                 // __thiscall
//     sub_516810(*(void**)0xE46938, *(void**)0xE4693C,      // plain globals
//                uid, &dword_E484CC, 0, 0, 0);              // __cdecl, 7 args
static const uintptr_t ADDR_REQUEST_RESOURCE = EXE(0x00516810);
static const uintptr_t ADDR_LOADCTX_A        = EXE(0x00E46938);   // sub_520240() returns this
static const uintptr_t ADDR_LOADCTX_B        = EXE(0x00E4693C);   // sub_520250() returns this
static const uintptr_t ADDR_LOAD_TAG         = EXE(0x00E484CC);

// DLCLoadOnDemandAddon 0xa741c06c -> LoadOnDemandObjects[12]
static const uint32_t kLoadOnDemand[12] = {
    0x8DF08066,   // MK TemplateEntity  (bundle ACT_King_Cor)
    0x28620445, 0x65118002,
    0x187AC005, 0x187AC006, 0x187AC007, 0x187AC008, 0x187AC009,
    0x187AC00A, 0x187AC00B, 0x187AC00C, 0x187AC00D,
};

// DLC rule books. Each DLCGraphAddon's Book is a load-on-demand handle (kind 0x1c; Graph is a plain
// uid, kind 0x12) that nothing on PC requests, so it stays empty:
//
//     ab5d411b  DLC_Audio_Book
//     c2da0070  (Voices_Graph's book)
//     b3244018  -> ... -> Combat_DLC -> SprintAttack / SprintAttack_Enemy   (the charge's rules)
//     e2fd808a
//     e2de000f  DLCAchievementBook
//
// Requested from inside sub_406EE0 (LogSetRootMission), where the streaming context is live;
// from the tick the request faults and wedges the loader. Not behind DLC_MK_LOD.
//
// Clash Instigator / Clash Defender live in every level bundle (DLC_01_BBL_Entrance_LU etc.), not in
// DLCWorld, so they are requested separately through sub_9B7FA0 and merged into the same destination.
static const uint32_t kClashBookUids[] = {
    0xD24204CEu, // DLC01_Fight (Parent Fight RuleBook)
    0xE9308072u, // Clash Instigator (GraphRuleBook)
    0xE9308071u, // Clash Defender (GraphRuleBook)
    // CameraRule uids (D2B88E6F, D2B88824, D24204CD, E935C029) do not belong here: a different layout
    // that GraphRuleBook::Evaluate crashes on ([obj+0x1C]); they go through kClashCameraUids
};

static const uint32_t kGraphBookUids[5] = {
    0xAB5D411Bu, 0xC2DA0070u, 0xB3244018u, 0xE2FD808Au, 0xE2DE000Fu,
};
// kill switch DLC_NO_RULE_BOOKS. A blocking request from inside SetRootMission once hung the boot in
// the bundle load of ab5d411b (re-entering the streaming layer); the books now go through the
// deferring loader from the tick.
static bool g_graphBooksEnabled = true;    // kill switch: dlc_dll.cfg DLC_NO_RULE_BOOKS

static bool g_lodRequested = false;
static bool g_mkLodEnabled  = false;   // OPT-IN: dlc_dll.cfg DLC_MK_LOD turns it on

static void DlcLoadOnDemandApply() {
    if (g_lodRequested) return;
    void* mgr = reinterpret_cast<void*>(EXE(0x00E483B0));          // the ref manager (its ADDRESS)
    uint32_t ctxA = *reinterpret_cast<uint32_t*>(ADDR_LOADCTX_A);
    uint32_t ctxB = *reinterpret_cast<uint32_t*>(ADDR_LOADCTX_B);
    // The streaming context globals are both 0xFFFFFFFF outside a world load, and sub_516810 faults with
    // them. Opt-in, and only with real pointers.
    if (!g_mkLodEnabled) { g_lodRequested = true; return; }
    // ctxA = 0 is what sub_406EE0 itself passes (no explicit context); only 0xFFFFFFFF is invalid
    if (ctxA == 0xFFFFFFFFu) {
        static int warned = 0;
        if (warned++ < 3)
            Log("[mk] LoadOnDemand: bad streaming context (ctxA=%08x ctxB=%08x) -- skipping",
                ctxA, ctxB);
        return;
    }
    g_lodRequested = true;
    typedef void* (__thiscall *GetHandleFn)(void* mgr, uint32_t uid, int flag);
    typedef int   (__cdecl   *RequestFn)(uint32_t a, uint32_t b, uint32_t uid,
                                         void* tag, int, int, int);
    GetHandleFn getHandle = reinterpret_cast<GetHandleFn>(ADDR_SUB_513BC0);
    RequestFn   request   = reinterpret_cast<RequestFn>(ADDR_REQUEST_RESOURCE);
    Log("[mk] LoadOnDemand: requesting %d objects (ctxA=%08x ctxB=%08x)",
        (int)_countof(kLoadOnDemand), ctxA, ctxB);
    for (uint32_t i = 0; i < _countof(kLoadOnDemand); ++i) {
        uint32_t uid = kLoadOnDemand[i];
        __try {
            void* h = getHandle(mgr, uid, 0);
            int r = request(ctxA, ctxB, uid, reinterpret_cast<void*>(ADDR_LOAD_TAG), 0, 0, 0);
            Log("[mk]   request uid=%08x handle=%p -> %d", uid, h, r);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[mk]   request uid=%08x FAULTED %08X", uid, GetExceptionCode());
        }
    }
}

static void* g_kingPack = nullptr;   // King_Corrupted ObjectPack, captured when it resolves

// Diagnostic: real bundle loads. sub_526380 is the bundle-load entry, called only from the loading
// thread's job pump (sub_51AFE0 -> sub_51AA40) for job type 0:
//     sub_526380(bundleId, job+52, job+36, job+40)
// First instruction `mov eax, dword_EE9318` is exactly 5 bytes.
static const uintptr_t ADDR_LOAD_BUNDLE = EXE(0x00526380);
static uintptr_t g_resumeLoadBundle = ADDR_LOAD_BUNDLE + 5;

static volatile uint32_t g_loaderBundleId = 0;
extern "C" void __cdecl LogLoadBundle(uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4) {
    g_loaderBundleId = a1;
    {
        // a job must not start with the uid-map lock held
        const LONG held = UidLockDepthMine();
        if (held > 0) UidLockRestore(0, "loader job start (leaked by an earlier job)", a1);
    }
    static int n = 0;
    if (n++ < 400)
        Log("[load] bundle a1=%08x a2=%08x a3=%08x a4=%08x", a1, a2, a3, a4);
}

// The job pump calls the bundle load at 0x51ABB5 (the only call site). Wrapped so the uid-map lock
// can be checked after each bundle. Loader thread only.
static const uintptr_t ADDR_LOADER_BUNDLE_CALL = EXE(0x0051ABB5);
static uintptr_t g_realLoadBundleFn = EXE(0x00526380);
static uintptr_t g_loaderCallRet = 0;
extern "C" void __cdecl LoaderBundleDone() {
    const LONG held = UidLockDepthMine();
    if (held > 0) UidLockRestore(0, "loader bundle end", g_loaderBundleId);
}
__declspec(naked) void LoaderBundleCallWrap() {
    __asm {
        pop  dword ptr [g_loaderCallRet]     // the call site's return address (0x0051ABBA)
        call dword ptr [g_realLoadBundleFn]  // args are exactly where the original call left them
        push eax
        call LoaderBundleDone
        pop  eax
        jmp  dword ptr [g_loaderCallRet]
    }
}
// Diagnostic, read-only: create-by-uid sub_536A90(hash, uid, existing) -> sub_534F70. For DLC classes,
// looks the uid up first (sub_534F20, thiscall on *0xF0E864) and logs an existing mapping.
static const uintptr_t ADDR_CREATE_BY_UID = EXE(0x00536A90);
static uintptr_t g_createByUidResume = EXE(0x00536A98);
static int g_cbuLogs = 0;
extern "C" void __cdecl CreateByUidProbe(uint32_t mgr, uint32_t hash, uint32_t uid, uint32_t existing) {
    if (!uid || !mgr || g_cbuLogs >= 60) return;
    void* ourVt = LookupClassVtable(hash);
    if (!ourVt) return;
    const LONG entry = UidLockDepthMine();
    uintptr_t old = 0;
    __try { old = reinterpret_cast<uintptr_t (__thiscall*)(uint32_t, int)>(EXE(0x00534F20))(mgr, static_cast<int>(uid)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { old = 0; }
    UidLockRestore(entry, "CreateByUidProbe", uid);
    if (!old) return;
    uint32_t vt = 0;
    __try { vt = *reinterpret_cast<uint32_t*>(old); } __except (EXCEPTION_EXECUTE_HANDLER) { vt = 0xFFFFFFFFu; }
    uint32_t vtClass = 0;
    for (int i = 0; i < g_classVtableCount; ++i)
        if (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_classVtables[i])) == vt) { vtClass = g_classHashForSlot[i]; break; }
    ++g_cbuLogs;
    Log("[uid] create-by-uid class %08X uid=%08x existingArg=%08x -> uid ALREADY MAPPED to %p vt=%08x (%s%08X)",
        hash, uid, existing, reinterpret_cast<void*>(old), vt,
        vt == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ourVt)) ? "same DLC class " :
        vtClass ? "OTHER DLC class " : "retail/unknown vtable, class ", vtClass);
}
__declspec(naked) void CreateByUidHook() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+48]              // existing
        push dword ptr [esp+48]              // uid
        push dword ptr [esp+48]              // type hash
        push ecx                             // uid-map manager (sub_536A90 is thiscall)
        call CreateByUidProbe
        add  esp, 16
        popfd
        popad
        mov  eax, [esp+0Ch]                  // displaced: 8B 44 24 0C
        mov  edx, [esp+4]                    // displaced: 8B 54 24 04
        jmp  dword ptr [g_createByUidResume]
    }
}
static bool PatchCreateByUidProbe() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CREATE_BY_UID);
    static const uint8_t kExpect[8] = { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x54, 0x24, 0x04 };
    if (memcmp(p, kExpect, 8) != 0) { Log("[uid] create-by-uid probe: bytes differ -- not installed"); return false; }
    DWORD oldProtect;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&CreateByUidHook) - (ADDR_CREATE_BY_UID + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4); p[5] = 0x90; p[6] = 0x90; p[7] = 0x90;
    VirtualProtect(p, 8, oldProtect, &oldProtect);
    Log("[uid] create-by-uid probe installed at 0x%08x", ADDR_CREATE_BY_UID);
    return true;
}

// Diagnostic, read-only: the object sub_515B50 is about to deserialize. 0x515BD1 is
// `mov ecx,[ebx] / mov edx,[ecx] / mov eax,[edx+8]` then `push esi / call eax` (slot 2); [esp+0Ch]
// uid, [esp+10h] type hash, ebx = slot. Logs null objects, DLC types without their class's vtable,
// and EnergizeObjects.
static uintptr_t g_deserSlotResume = EXE(0x00515BD8);
static int g_dsLogs = 0;
extern "C" void __cdecl DeserSlotProbe(uint32_t slot, uint32_t uid, uint32_t typeHash) {
    if (g_dsLogs >= 48) return;
    void* ourVt = LookupClassVtable(typeHash);
    uint32_t obj = 0, vt = 0, w4 = 0, fn = 0;
    __try {
        obj = *reinterpret_cast<uint32_t*>(slot);
        if (obj) { vt = *reinterpret_cast<uint32_t*>(obj); w4 = *reinterpret_cast<uint32_t*>(obj + 4);
                   if (vt) fn = *reinterpret_cast<uint32_t*>(vt + 8); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const uint32_t ourVtU = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ourVt));
    const bool trouble = !obj || (ourVt && vt != ourVtU) || typeHash == 0xCF2D0F0Au;
    if (!trouble) return;
    ++g_dsLogs;
    Log("[uid] deser slot=%08x uid=%08x type=%08X obj=%08x vt=%08x (%s) +4=%08x slot2=%08x",
        slot, uid, typeHash, obj, vt,
        !obj ? "NO OBJECT" : !ourVt ? "not a DLC type" : vt == ourVtU ? "our class vtable" : "NOT this class's vtable",
        w4, fn);
    LogFlushNow();
}
__declspec(naked) void DeserSlotHook() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp+34h]             // type hash ([esp+10h] at the hook site)
        push dword ptr [esp+34h]             // uid       ([esp+0Ch] at the hook site)
        push ebx                             // slot
        call DeserSlotProbe
        add  esp, 12
        popfd
        popad
        mov  ecx, [ebx]                      // displaced: 8B 0B
        mov  edx, [ecx]                      // displaced: 8B 11
        mov  eax, [edx+8]                    // displaced: 8B 42 08
        jmp  dword ptr [g_deserSlotResume]
    }
}
static bool PatchDeserSlotProbe() {
    uint8_t* p = reinterpret_cast<uint8_t*>(EXE(0x00515BD1));
    static const uint8_t kExpect[7] = { 0x8B, 0x0B, 0x8B, 0x11, 0x8B, 0x42, 0x08 };
    if (memcmp(p, kExpect, 7) != 0) { Log("[uid] deserialize-slot probe: bytes differ -- not installed"); return false; }
    DWORD oldProtect;
    if (!VirtualProtect(p, 7, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&DeserSlotHook) - (EXE(0x00515BD1) + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4); p[5] = 0x90; p[6] = 0x90;
    VirtualProtect(p, 7, oldProtect, &oldProtect);
    Log("[uid] deserialize-slot probe installed at 0x00515bd1");
    return true;
}

static bool PatchLoaderBundleCallSite() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_LOADER_BUNDLE_CALL);
    static const uint8_t kSteam[5] = { 0xE8, 0xC6, 0xB7, 0x00, 0x00 };
    static const uint8_t kGog[5]   = { 0xE8, 0xA6, 0xB7, 0x00, 0x00 };
    if (memcmp(p, exe::Pick(kSteam, kGog), 5) != 0) {
        Log("[uid] loader bundle call site: bytes differ (%02x %02x %02x %02x %02x) -- not patched",
            p[0], p[1], p[2], p[3], p[4]);
        return false;
    }
    DWORD oldProtect;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    const int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&LoaderBundleCallWrap) -
                                             (ADDR_LOADER_BUNDLE_CALL + 5));
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
    Log("[uid] loader bundle call site 0x%08x wrapped: uid-map lock checked after every bundle",
        ADDR_LOADER_BUNDLE_CALL);
    return true;
}

static const uintptr_t kExeEE9318 = EXE(0x00EE9318);
__declspec(naked) void LoadBundleHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+52]
        push eax
        mov  eax, [esp+52]
        push eax
        mov  eax, [esp+52]
        push eax
        mov  eax, [esp+52]
        push eax
        call LogLoadBundle
        add  esp, 16
        popfd
        popad
        mov  eax, kExeEE9318   // displaced 5-byte instruction
        jmp  [g_resumeLoadBundle]
    }
}

static void PatchLoadBundle() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_LOAD_BUNDLE);
    if (p[0] != 0xA1 || *reinterpret_cast<uint32_t*>(p + 1) != kExeEE9318) {
        Log("[load] bundle hook: unexpected bytes (%02x %02x %02x %02x %02x) -- not patching",
            p[0], p[1], p[2], p[3], p[4]);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[load] bundle hook: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&LoadBundleHook)
                                       - (ADDR_LOAD_BUNDLE + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, old, &old);
    Log("[load] bundle hook: redirected %08x to %p", ADDR_LOAD_BUNDLE, &LoadBundleHook);
}

// Bundle-load request side. The API that enqueues a job:
//
//   char __cdecl sub_5167B0(A0, A1, A2, A3, A4, A5, A6, A7)
//     -> sub_516650(ecx = dword_F312E0 /*LoadingThread*/, A0..A7)
//          job = sub_4F2520(0)                       // pop a free job
//          sub_516530(ecx = job, A0..A7)             // fill it in
//          InterlockedAdd(LoadingThread + 0x1F8, 1)  // pending counter
//          (*(dword_F3335C + 128))(mgr, A1, A3, A0)  // tell the archive manager
//          sub_4F25B0(ecx = LoadingThread, job)      // enqueue
//
// sub_516530:
//     job+0  = sub_513B60(&dword_E483B0, A3, 0)   via sub_42C7E0   (resource for uid A3)
//     job+24 = 0                                  (job type 0 = bundle load)
//     job+8  = *A4        job+12 = A7
//     job+16 = A5 (completion callback)           job+28 = A6 (callback userdata)
//     job+36 = A1         job+40 = A2             job+52 = A0
// The pump calls sub_526380(*(job[0]+12), job+52, job+36, job+40): a1 = A3 (bundle root uid),
// a2 = A0, a3 = A1, a4 = A2.
//
// Retail call site (sub_894BD0 case 7):
//     v27 = byte_F45146 ? sub_915C30(uid) : -1;
//     sub_5167B0(0, v27, sub_520250(), uid, &dword_E484CC, sub_87AF10, ctx20, 0);
// A1 is the archive index resolved from the uid through dword_F0E868 ("PC_<world>"); an unregistered
// uid gives "PC_Unknown". Displaces 8B 44 24 20 / 8B 4C 24 1C (8 bytes, no relatives).
static const uintptr_t ADDR_REQ_LOAD = EXE(0x005167B0);
static uintptr_t g_resumeReqLoad = ADDR_REQ_LOAD + 8;

extern "C" void __cdecl LogReqLoad(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                                   uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7,
                                   uint32_t caller) {
    static int n = 0;
    if (n++ >= 600) return;
    // resolve the uid through the engine's table, so the log shows the archive name
    const char* world = "?";
    uint8_t* reg = *reinterpret_cast<uint8_t**>(EXE(0x00F0E868));
    if (reg && !IsBadReadPtr(reg + 0x1C, 8)) {
        uint32_t* arr = *reinterpret_cast<uint32_t**>(reg + 0x1C);
        uint32_t cnt = (*reinterpret_cast<uint32_t*>(reg + 0x20)) & 0x3FFF;
        if (arr && !IsBadReadPtr(arr, cnt * 8)) {
            for (uint32_t i = 0; i < cnt; ++i) {
                if (arr[i * 2 + 1] == a3) {
                    const char* nm = reinterpret_cast<const char*>(arr[i * 2]);
                    world = (nm && !IsBadStringPtrA(nm, 64)) ? nm : "(null-name)";
                    break;
                }
            }
            if (world[0] == '?') world = "Unknown";
        }
    }
    Log("[req] load uid=%08x archiveIdx=%d gen=%08x A0=%08x cb=%08x ctx=%08x world=\"%s\" "
        "caller=%08x", a3, static_cast<int32_t>(a1), a2, a0, a5, a6, world, caller);
}

__declspec(naked) void ReqLoadHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address == caller
        push eax
        mov  eax, [esp+72]          // A7
        push eax
        mov  eax, [esp+72]          // A6
        push eax
        mov  eax, [esp+72]          // A5
        push eax
        mov  eax, [esp+72]          // A4
        push eax
        mov  eax, [esp+72]          // A3
        push eax
        mov  eax, [esp+72]          // A2
        push eax
        mov  eax, [esp+72]          // A1
        push eax
        mov  eax, [esp+72]          // A0
        push eax
        call LogReqLoad
        add  esp, 36
        popfd
        popad
        mov  eax, [esp+32]          // displaced: mov eax, [esp+arg_1C]
        mov  ecx, [esp+28]          // displaced: mov ecx, [esp+arg_18]
        jmp  [g_resumeReqLoad]
    }
}

static void PatchReqLoad() {
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_REQ_LOAD);
    static const uint8_t want[8] = { 0x8B,0x44,0x24,0x20, 0x8B,0x4C,0x24,0x1C };
    if (memcmp(p, want, 8) != 0) {
        Log("[req] load hook: unexpected bytes (%02x %02x %02x %02x %02x %02x %02x %02x)"
            " -- not patching", p[0],p[1],p[2],p[3],p[4],p[5],p[6],p[7]);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[req] load hook: VirtualProtect failed: %lu", GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ReqLoadHook)
                                       - (ADDR_REQ_LOAD + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    p[5] = 0x90; p[6] = 0x90; p[7] = 0x90;
    VirtualProtect(p, 8, old, &old);
    Log("[req] load hook: redirected %08x to %p", ADDR_REQ_LOAD, &ReqLoadHook);
}

// Diagnostic: spawn side. On-demand actor loads come from sub_9B7FA0 (caller 0x9B8015):
//   sub_937FC0  (virtual on SpawnedEntitySpecification, vtables d666c0 / d67fa0 / d81d44)
//       this+28 = TemplateEntity ref, this+20 = EntityPack ref
//       if TemplateEntity's uid != 0  ->  sub_931CF0(this, this+28)
//   sub_931CF0  = request the template's bundle if it is not resident:
//       if (!resolved && templateUid && pack && sub_A804B0(pack, &templateRef)
//           && !this[11][3] /* no request pending */)
//               sub_9B7FA0(dword_F0E82C, &templateRef, 0, 0)   -> sub_5167B0
//   sub_A804B0  true iff the template is in the pack's ObjectsHnd and not in Objects.
static const uintptr_t ADDR_REQ_TEMPLATE = EXE(0x00931CF0);   // 56 57 8B 7C 24 0C          (6 bytes)
static const uintptr_t ADDR_GET_TEMPLATE = EXE(0x00937FC0);   // 83 EC 0C 56 8B F1          (6 bytes)
static uintptr_t g_resumeReqTemplate = ADDR_REQ_TEMPLATE + 6;
static uintptr_t g_resumeGetTemplate = ADDR_GET_TEMPLATE + 6;

// ref = {void* obj, u32 refcount, u32 flags, u32 uid}; flag 0x10000000 = obj live
static bool RefInfo(void* ref, uint32_t* uid, uint32_t* resolved) {
    *uid = 0; *resolved = 0;
    uint32_t* r = reinterpret_cast<uint32_t*>(ref);
    if (!r || IsBadReadPtr(r, 16)) return false;
    *uid = r[3];
    *resolved = (r[2] & 0x10000000) ? r[0] : 0;
    return true;
}

static bool IsDlcPack(uint32_t uid) {
    return uid == 0x8DF08064u || uid == 0x28620354u || uid == 0x65118003u;
}

extern "C" void __cdecl LogReqTemplate(uint32_t self, uint32_t* a2, uint32_t caller) {
    static int n = 0;
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 48)) return;
    if (!a2 || IsBadReadPtr(a2, 4)) return;
    uint32_t tUid = 0, tRes = 0, pUid = 0, pRes = 0;
    RefInfo(reinterpret_cast<void*>(*a2), &tUid, &tRes);
    uint32_t* me = reinterpret_cast<uint32_t*>(self);
    RefInfo(reinterpret_cast<void*>(me[5]), &pUid, &pRes);
    uint32_t pendUid = 0, pendRes = 0;
    RefInfo(reinterpret_cast<void*>(me[11]), &pendUid, &pendRes);
    bool interesting = IsDlcPack(pUid) || tUid == 0x8DF08066u;
    if (!interesting && n >= 30) return;
    ++n;
    Log("[spawn] ReqTemplate self=%08x tmplRef=%08x tmplUid=%08x tmplResolved=%08x "
        "packRef=%08x packUid=%08x packResolved=%08x pendingRef=%08x pendingUid=%08x "
        "caller=%08x%s",
        self, *a2, tUid, tRes, me[5], pUid, pRes, me[11], pendUid, caller,
        interesting ? "   <== DLC" : "");
}

extern "C" void __cdecl LogGetTemplate(uint32_t self, uint32_t caller) {
    static int n = 0;
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 48)) return;
    uint32_t* me = reinterpret_cast<uint32_t*>(self);
    uint32_t tUid = 0, tRes = 0, pUid = 0, pRes = 0;
    RefInfo(reinterpret_cast<void*>(me[7]), &tUid, &tRes);    // +28 TemplateEntity
    RefInfo(reinterpret_cast<void*>(me[5]), &pUid, &pRes);    // +20 EntityPack
    // the King is about to be spawned from his template: undo material edits leaked by the last fight
    if (tUid == UID_KING_TEMPLATE) ResetKingMaterials();
    bool interesting = IsDlcPack(pUid) || tUid == 0x8DF08066u;
    if (!interesting && n >= 30) return;
    ++n;
    Log("[spawn] GetTemplate self=%08x f12=%08x f4=%08x tmplUid=%08x tmplResolved=%08x "
        "packUid=%08x packResolved=%08x caller=%08x%s",
        self, me[3], me[1], tUid, tRes, pUid, pRes, caller, interesting ? "   <== DLC" : "");
}

__declspec(naked) void ReqTemplateHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        mov  eax, [esp+44]          // a2  (orig [esp+4])
        push eax
        push ecx                    // this
        call LogReqTemplate
        add  esp, 12
        popfd
        popad
        push esi                    // displaced
        push edi                    // displaced
        mov  edi, [esp+0Ch]         // displaced
        jmp  [g_resumeReqTemplate]
    }
}

__declspec(naked) void GetTemplateHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        push ecx                    // this
        call LogGetTemplate
        add  esp, 8
        popfd
        popad
        sub  esp, 0Ch               // displaced
        push esi                    // displaced
        mov  esi, ecx               // displaced
        jmp  [g_resumeGetTemplate]
    }
}

static void PatchOne(uintptr_t addr, const uint8_t* want, size_t n, void* hook, const char* tag) {
    uint8_t* p = reinterpret_cast<uint8_t*>(addr);
    if (memcmp(p, want, n) != 0) {
        Log("[spawn] %s hook: unexpected bytes at %08x -- not patching", tag, addr);
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) {
        Log("[spawn] %s hook: VirtualProtect failed: %lu", tag, GetLastError()); return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(hook) - (addr + 5));
    p[0] = 0xE9; memcpy(p + 1, &rel, 4);
    for (size_t i = 5; i < n; ++i) p[i] = 0x90;
    VirtualProtect(p, n, old, &old);
    Log("[spawn] %s hook: redirected %08x to %p", tag, addr, hook);
}

// sub_9B7FA0:
//     if (*(BYTE*)(this+0x28))  sub_5167B0(1, *(this+8), 0, uid, &dword_E484CC, cb, ctx, 0);
//     else                      sub_97F820(ecx = this+0x2C, {uid, cb, ctx}, 0);   // defer
static const uintptr_t ADDR_ONDEMAND_REQ = EXE(0x009B7FA0);   // 83 EC 0C 53 8B D9   (6 bytes)
static uintptr_t g_resumeOnDemandReq = ADDR_ONDEMAND_REQ + 6;

// sub_509BD0 resolves an archive name to its index; table = *(*(mgr + 40) + 68), entry =
// table + 16 * index, archive object = entry[0], file name at +44
static int g_lodDlcArchive = -1;

// sub_915C30(uid) -> sub_915BE0(uid) -> sub_96AE00(dword_F0E868, uid) -> "PC_<world>" -> index;
// with the lod_dlc roots registered this is DataPC_lod_dlc.forge's index, independent of mount order
typedef int (__cdecl *ArchiveIndexForUidFn)(uint32_t uid);
static int LodDlcArchiveIndex(uint32_t uid) {
    if (g_lodDlcArchive >= 0) return g_lodDlcArchive;
    static int tries = 0;
    if (tries++ > 32) return -1;
    int idx = -1;
    __try {
        idx = reinterpret_cast<ArchiveIndexForUidFn>(EXE(0x00915C30))(uid);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[arch] sub_915C30(%08x) FAULTED code=%08X", uid, GetExceptionCode());
        return -1;
    }
    Log("[arch] sub_915C30(%08x) -> archive index %d", uid, idx);
    if (idx >= 0) g_lodDlcArchive = idx;
    return idx;
}

// the 12 bundle roots of DataPC_lod_dlc.forge (ACT_King_Cor, Hunter, Big_Defense, nine
// LocalizationPackages), the DLCLoadOnDemandAddon list
static bool IsLodDlcBundle(uint32_t uid) {
    if (uid == 0x8DF08066u || uid == 0x28620445u || uid == 0x65118002u) return true;
    return uid >= 0x187AC005u && uid <= 0x187AC00Du;
}

typedef char (__cdecl *ReqLoadFn)(uint32_t, uint32_t, uint32_t, uint32_t,
                                  uint32_t, uint32_t, uint32_t, uint32_t);

// sub_9B7FA0 defers when the loader is disabled, and sub_9BC140 drains the queue only while it is
// enabled, which retail does only during load transitions (its actor packs are embedded or streamed
// at load time). The DLC asks for the Mourning King mid-fight, so the request would sit forever.
// Also *(this+8) is bound to DataPC_lod.forge, which lacks ACT_King_Cor. So lod_dlc requests are
// issued against DataPC_lod_dlc.forge regardless of the gate. NULL callback is legal (sub_87CB80
// passes it). DLC_NO_MK_STREAM disables it.
static bool g_noMkStream = false;

// forced requests queued from the sub_9B7FA0 hook and issued from our tick, never inside an event
// dispatch
static uint32_t g_pendingLod[16] = {0};
static int      g_pendingLodN = 0;
static int PendingLodRequests() { return g_pendingLodN; }
static void QueueLodDlcRequest(uint32_t uid) {
    for (int i = 0; i < g_pendingLodN; ++i) if (g_pendingLod[i] == uid) return;
    if (g_pendingLodN >= 16) return;
    g_pendingLod[g_pendingLodN++] = uid;
    Log("[mk] STREAM uid=%08x QUEUED (will be requested from the tick, not from inside the "
        "event dispatch)", uid);
}

static void ForceLodDlcRequest(uint32_t uid) {
    static uint32_t done[16] = {0}; static int nDone = 0;
    for (int i = 0; i < nDone; ++i) if (done[i] == uid) return;
    int idx = LodDlcArchiveIndex(uid);
    if (idx < 0) { Log("[mk] STREAM uid=%08x: lod_dlc archive index unknown, not requesting", uid); return; }
    if (nDone < 16) done[nDone++] = uid;
    __try {
        char r = reinterpret_cast<ReqLoadFn>(ADDR_REQ_LOAD)(
            1, static_cast<uint32_t>(idx), 0, uid, EXE(0x00E484CC), 0, 0, 0);
        Log("[mk] STREAM uid=%08x requested from archive %d -> ret=%d", uid, idx, r);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[mk] STREAM uid=%08x FAULTED code=%08X", uid, GetExceptionCode());
    }
}

// set by LogOnDemandReq when the request went to the DLC lod forge; OnDemandReqHook then returns
// from sub_9B7FA0. Game thread only.
uint8_t g_onDemandSkip = 0;

extern "C" void __cdecl LogOnDemandReq(uint32_t self, uint32_t* a2, uint32_t caller) {
    static int n = 0;
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 52)) return;
    uint32_t uid = 0, res = 0, refp = 0;
    if (a2 && !IsBadReadPtr(a2, 4)) { refp = *a2; RefInfo(reinterpret_cast<void*>(refp), &uid, &res); }
    uint8_t  en   = *reinterpret_cast<uint8_t*>(self + 0x28);
    uint32_t arch = *reinterpret_cast<uint32_t*>(self + 8);
    uint32_t qn   = (*reinterpret_cast<uint32_t*>(self + 0x30)) & 0x3FFF;
    bool interesting = IsLodDlcBundle(uid);
    if (!interesting && n >= 40) return;
    ++n;
    Log("[ondemand] REQ self=%08x uid=%08x ref=%08x enabled=%u -> %s  archiveIdx=%d "
        "deferredQueue=%u caller=%08x%s",
        self, uid, refp, en, en ? "sub_5167B0 (request now)" : "sub_97F820 (DEFERRED)",
        static_cast<int32_t>(arch), qn, caller, interesting ? "   <== DLC" : "");
    // Queue it, do not request here: sub_9B7FA0 runs inside a clip event dispatch (sub_8B4C80 iterating
    // a SendEventClip's StartEvents), which re-reads the array every iteration:
    //     if (++v3 == (int *)(*result + 4 * (result[1] & 0x3FFF))) return;
    // so a synchronous load that changes the list sends the iterator past the end.
    if (!g_noMkStream && IsLodDlcBundle(uid)) {
        QueueLodDlcRequest(uid);
        // Enabled path. X360 sub_82441B28 picks the archive per uid:
        //     archive = sub_823D8600(ctx, uid) ? ctx+12 : ctx+8
        // (sub_823D8600 = uid is in the DLCLoadOnDemandAddon list). PC's ctx has no second slot, so the
        // queued request goes to DataPC_lod_dlc.forge and the engine must not also ask archive 4.
        if (en) g_onDemandSkip = 1;
    }
}

__declspec(naked) void OnDemandReqHook() {
    __asm {
        pushad
        pushfd
        mov  eax, [esp+36]          // return address
        push eax
        mov  eax, [esp+44]          // arg_0 = &ref   (orig [esp+4])
        push eax
        push ecx                    // this
        call LogOnDemandReq
        add  esp, 12
        popfd
        popad
        cmp  byte ptr [g_onDemandSkip], 0
        jne  routed
        sub  esp, 0Ch               // displaced
        push ebx                    // displaced
        mov  ebx, ecx               // displaced
        jmp  [g_resumeOnDemandReq]
    routed:
        mov  byte ptr [g_onDemandSkip], 0
        mov  al, 1
        retn 0Ch                    // sub_9B7FA0 is __thiscall(ref*, a3, a4)
    }
}

static void PatchSpawnProbes() {
    static const uint8_t wantReq[6] = { 0x56,0x57,0x8B,0x7C,0x24,0x0C };
    static const uint8_t wantGet[6] = { 0x83,0xEC,0x0C,0x56,0x8B,0xF1 };
    static const uint8_t wantOnD[6] = { 0x83,0xEC,0x0C,0x53,0x8B,0xD9 };
    PatchOne(ADDR_REQ_TEMPLATE, wantReq, 6, &ReqTemplateHook, "ReqTemplate");
    PatchOne(ADDR_GET_TEMPLATE, wantGet, 6, &GetTemplateHook, "GetTemplate");
    PatchOne(ADDR_ONDEMAND_REQ, wantOnD, 6, &OnDemandReqHook, "OnDemandReq");
}

// Diagnostic: the uid<->world registry, re-dumped when its count changes
static void DumpWorldRegistry() {
    static uint32_t s_lastCount = 0xFFFFFFFFu;
    uint8_t* reg = *reinterpret_cast<uint8_t**>(EXE(0x00F0E868));
    if (!reg || IsBadReadPtr(reg + 0x1C, 8)) return;
    uint32_t* arr = *reinterpret_cast<uint32_t**>(reg + 0x1C);
    uint32_t cnt = (*reinterpret_cast<uint32_t*>(reg + 0x20)) & 0x3FFF;
    if (cnt == s_lastCount) return;
    s_lastCount = cnt;
    if (!arr || IsBadReadPtr(arr, cnt * 8)) {
        Log("[reg] world registry: arr=%p count=%u (unreadable)", arr, cnt); return;
    }
    Log("[reg] world registry: %u entries (arr=%p)", cnt, arr);
    for (uint32_t i = 0; i < cnt && i < 256; ++i) {
        const char* nm = reinterpret_cast<const char*>(arr[i * 2]);
        Log("[reg]   [%3u] uid=%08x name=\"%s\"", i, arr[i * 2 + 1],
            (nm && !IsBadStringPtrA(nm, 64)) ? nm : "(null)");
    }
}

// poll, logging each uid when it first resolves (the registry exists long before DLCWorld loads)
static void MourningKingProbe() {
    static uint32_t s_last = 0;
    static bool     s_done[16] = {false};
    static int      s_ticks = 0;
    uint32_t now = GetTickCount();
    if (now - s_last < 500) return;
    s_last = now;
    if (++s_ticks > 2400) return;                 // ~20 min of polling, then give up
    void* reg = *reinterpret_cast<void**>(EXE(0x00F0E864));
    if (!reg) return;
    typedef void* (__thiscall *FindByUidFn)(void* registry, uint32_t uid);
    FindByUidFn find = reinterpret_cast<FindByUidFn>(EXE(0x00534F20));
    // all 12 on-demand uids; the English LocalizationPackage is the control
    struct { uint32_t uid; const char* nm; } q[] = {
        { 0x28620445u,        "LoD bundle Hunter"            },
        { 0x65118002u,        "LoD bundle Big_Defense"       },
        { 0x187AC005u,        "LoD bundle Localization_ENG"  },
        { 0x187AC008u,        "LoD bundle Localization_GER"  },
        { UID_MK_TARGET,      "MK addon target (base game)" },
        { UID_MK_ADDON,       "DLCBehaviorAddon (MK)"       },
        { UID_MK_DUELPACK,    "DuelPackAddon_MourningKing"  },
        { UID_MK_ACTIONBLK,   "MourningKing_Addon"          },
        { UID_DLC_WORLDCOMP,  "DLCWorldComponent"           },
        { UID_MK_SPAWNER,     "DLC_01_SPAWNER_MK"           },
        { UID_KING_CORRUPTED, "King_Corrupted"              },
    };
    for (int i = 0; i < (int)_countof(q); ++i) {
        if (s_done[i]) continue;
        __try {
            void* o = find(reg, q[i].uid);
            if (o && !IsBadReadPtr(o, 20)) {
                uint32_t* p = reinterpret_cast<uint32_t*>(o);
                Log("[mk] RESOLVED %-28s uid=%08x obj=%p vt=%08x [%08x %08x %08x %08x]",
                    q[i].nm, q[i].uid, o, p[0], p[1], p[2], p[3], p[4]);
                s_done[i] = true;
                if (q[i].uid == UID_KING_CORRUPTED) g_kingPack = o;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[mk] FAULT %-28s uid=%08x code=%08X", q[i].nm, q[i].uid, GetExceptionCode());
            s_done[i] = true;
        }
    }
}

// Called from the 50 ms tick. +152 = MISceneSeq_State, +192 = pending-scene counter (decremented by
// sub_A91E00/sub_A91C30).
// King_Corrupted ObjectPack (same layout PS3/PC): Objects @8 (loaded Entity[]), ObjectsHnd @16
// (handle list, kind 0x091e), Dependencies @24. In the file Objects = 0, ObjectsHnd = [0x8DF08066].
static void KingPackTick() {
    if (!g_kingPack) return;
    static uint32_t s_last[3] = {0xFFFFFFFFu,0xFFFFFFFFu,0xFFFFFFFFu};
    uint8_t* p = reinterpret_cast<uint8_t*>(g_kingPack);
    if (IsBadReadPtr(p, 32)) return;
    uint32_t objs = *reinterpret_cast<uint32_t*>(p + 12);
    uint32_t hnds = *reinterpret_cast<uint32_t*>(p + 20);
    uint32_t deps = *reinterpret_cast<uint32_t*>(p + 28);
    // the pack pointer goes stale once the pack is collected; stop on an implausible count
    if ((objs & 0x3FFF) > 64 || (hnds & 0x3FFF) > 64) { g_kingPack = nullptr; return; }
    if (objs != s_last[0] || hnds != s_last[1] || deps != s_last[2]) {
        Log("[mk] KingPack: Objects packed=%08x (n=%u)  ObjectsHnd packed=%08x (n=%u)  Deps=%08x",
            objs, objs & 0x3FFF, hnds, hnds & 0x3FFF, deps);
        s_last[0]=objs; s_last[1]=hnds; s_last[2]=deps;
    }
}

// Diagnostic: the on-demand actor loader singleton dword_F0E82C (ctor sub_9B7ED0: +8 = 0x0F0F0F no
// archive, +40 = 0 disabled; sub_93A2E0 enables). sub_9B7FA0 loads from the single archive *(this+8).
static void OnDemandLoaderTick() {
    static uint32_t s_arch = 0xFFFFFFFEu; static uint8_t s_en = 0xFF; static uint32_t s_qn = 0xFFFFFFFFu;
    uint32_t self = *reinterpret_cast<uint32_t*>(EXE(0x00F0E82C));
    if (!self || IsBadReadPtr(reinterpret_cast<void*>(self), 44)) return;
    uint32_t arch = *reinterpret_cast<uint32_t*>(self + 8);
    uint8_t  en   = *reinterpret_cast<uint8_t*>(self + 40);
    uint32_t qnow = IsBadReadPtr(reinterpret_cast<void*>(self + 0x30), 4)
                        ? 0u : ((*reinterpret_cast<uint32_t*>(self + 0x30)) & 0x3FFF);
    if (arch == s_arch && en == s_en && qnow == s_qn) return;
    s_arch = arch; s_en = en; s_qn = qnow;
    uint32_t qn = (*reinterpret_cast<uint32_t*>(self + 0x30)) & 0x3FFF;
    Log("[ondemand] dword_F0E82C=%08x  archiveIdx=%d%s  enabled=%u  deferredQueue=%u",
        self, static_cast<int32_t>(arch),
        arch == 0x0F0F0Fu ? " (0x0F0F0F = NO ARCHIVE)" : "", en, qn);
}

// Diagnostic: runtime ObjectsHnd of the King_Corrupted pack (sub_A804B0 compares the template's
// resource pointer against it)
static void KingPackHandlesTick() {
    static uint32_t s_sig = 0;
    uint32_t pack = reinterpret_cast<uint32_t>(g_kingPack);   // set by MourningKingProbe
    if (!pack || IsBadReadPtr(reinterpret_cast<void*>(pack), 32)) return;
    uint32_t* p = reinterpret_cast<uint32_t*>(pack);
    uint32_t objArr = p[2],  objN = p[3]  & 0x3FFF;
    uint32_t hndArr = p[4],  hndN = p[5]  & 0x3FFF;
    uint32_t sig = objN * 131u + hndN * 7u + (hndArr ? 1u : 0u);
    if (sig == s_sig) return;
    s_sig = sig;
    Log("[mk] KingPack handles: Objects n=%u arr=%08x   ObjectsHnd n=%u arr=%08x",
        objN, objArr, hndN, hndArr);
    for (uint32_t i = 0; i < hndN && i < 8; ++i) {
        if (IsBadReadPtr(reinterpret_cast<void*>(hndArr + 4 * i), 4)) break;
        uint32_t el = *reinterpret_cast<uint32_t*>(hndArr + 4 * i);
        uint32_t uid = 0, res = 0;
        RefInfo(reinterpret_cast<void*>(el), &uid, &res);
        Log("[mk]   ObjectsHnd[%u] = %08x  uid=%08x resolved=%08x", i, el, uid, res);
    }
}

// Diagnostic, read-only: shader permutation keys the material effects request (DLC_01_LAM_Corridors_
// Elika renders black with UseVertexOcclusion on, which only changes the key). Logs every first-seen
// key of every effect (EKFramejob* excepted) at the shader lookup sub_4E70A0 (key object = arg 2, u64
// at +0), with a timestamp, for checking against EKShadersPC.BIN. DLC_NO_SHADER_KEY_PROBE disables it.
static bool g_noKeyProbe = false;
static const uintptr_t ADDR_SHADER_LOOKUP = EXE(0x004E70A0);     // A1 48 07 F3 00  mov eax, [F30748h]
static uintptr_t g_shaderLookupResume = ADDR_SHADER_LOOKUP + 5;
static uint64_t g_keySeen[4096];
static volatile LONG g_keySeenN = 0;

extern "C" void __stdcall ShaderKeyProbe(const uint32_t* keyObj) {
    __try {
        const uint64_t key = (static_cast<uint64_t>(keyObj[1]) << 32) | keyObj[0];
        const uint32_t eff = static_cast<uint32_t>(key & 0xFF);
        if (eff >= 26 && eff <= 39) return;          // EKFramejob* (startup only, engine-internal)
        const LONG n = g_keySeenN;
        for (LONG k = 0; k < n; ++k) if (g_keySeen[k] == key) return;
        if (n >= 4096) return;
        g_keySeen[n] = key;
        g_keySeenN = n + 1;
        Log("[shkey] t=%llu effect %u key %016llX (#%ld)", GetTickCount64(), eff, key, n + 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static const uintptr_t kExeF30748 = EXE(0x00F30748);
__declspec(naked) void ShaderLookupHook() {
    __asm {
        pushad
        pushfd
        push dword ptr [esp + 36 + 8]       // arg 2 (key object), past pushad + pushfd + return address
        call ShaderKeyProbe
        popfd
        popad
        mov  eax, kExeF30748   // displaced
        mov  eax, dword ptr [eax]
        jmp  dword ptr [g_shaderLookupResume]
    }
}

static void InstallShaderKeyProbe() {
    if (g_noKeyProbe) return;
    static const uint8_t kWant[5] = { 0xA1, 0x48, 0x07, 0xF3, 0x00 };
    if (memcmp(reinterpret_cast<void*>(ADDR_SHADER_LOOKUP), kWant, 5) != 0) {
        Log("[shkey] sub_4E70A0 entry bytes differ -- shader key probe NOT installed");
        return;
    }
    PatchJmp(ADDR_SHADER_LOOKUP, reinterpret_cast<void*>(&ShaderLookupHook), 5, "[shkey] shader key probe (read-only)");
}
