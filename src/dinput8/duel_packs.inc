// permanent refusals only (unknown behaviour class, faulted write, re-apply limit)
static void DuelMarkDone(uint32_t uid, uint32_t ent) {
    for (int k = 0; k < g_duelDoneN; ++k)
        if (g_duelDoneUid[k] == uid) { g_duelDoneEnt[k] = ent; return; }
    if (g_duelDoneN < 64) { g_duelDoneUid[g_duelDoneN] = uid; g_duelDoneEnt[g_duelDoneN] = ent; ++g_duelDoneN; }
}

// Duel pack lifecycle, as X360's DLCBehaviorAddon slots 12 / 13. X360 sub_826C0780 (vt[17], per
// target) saves the character's DuelPack reference in addon+72 before assigning the addon's;
// sub_821D75E0 (slot 13) puts every original back through vt[18]. PC rebuilds the actor templates on
// an in-place world restart, so a pack left in place would be destroyed with the old Prince. Each
// apply is recorded, and dlcworldcomponent.dll forwards the addon's lifecycle (BehaviorAddonEvent):
//     15 deactivate (in-place teardown) / 13 unapply (world unload, quit): restore every target's
//        original pack while the character still exists, release our reference on ours, and retire
//        the entity so the tick does not re-apply before it is destroyed; 13 also releases the
//        addon's own pack reference (g_packHeld).
//     12 apply (world load) / 14 activate (world start): re-arm; the tick applies as targets resolve.
// Deviation: console applies synchronously at slot 12; PC's actor templates arrive after the world
// load, so the apply stays tick-driven. Slots 14/15 are nullsub on console.
struct DuelApplied { uint8_t* addon; uint32_t uid; uint32_t ent; uint32_t slot; uint32_t oldRef; uint32_t newRef; };
static DuelApplied g_duelApplied[64];
static int         g_duelAppliedN = 0;
struct DuelRetired { uint32_t uid; uint32_t ent; };
static DuelRetired g_duelRetired[64];
static int         g_duelRetiredN = 0;

static void DuelRecordApplied(uint8_t* addon, uint32_t uid, uint32_t ent, uint32_t slot,
                              uint32_t oldRef, uint32_t newRef) {
    for (int i = 0; i < g_duelAppliedN; ++i)
        if (g_duelApplied[i].slot == slot) {
            // re-applied over the same slot: keep the first original (the retail pack)
            if (g_duelApplied[i].newRef == oldRef) oldRef = g_duelApplied[i].oldRef;
            g_duelApplied[i].addon = addon; g_duelApplied[i].uid = uid; g_duelApplied[i].ent = ent;
            g_duelApplied[i].oldRef = oldRef; g_duelApplied[i].newRef = newRef;
            return;
        }
    if (g_duelAppliedN < 64) {
        DuelApplied& r = g_duelApplied[g_duelAppliedN++];
        r.addon = addon; r.uid = uid; r.ent = ent; r.slot = slot; r.oldRef = oldRef; r.newRef = newRef;
    }
}

// true while `ent` was unapplied and not destroyed yet
static bool DuelIsRetired(uint32_t uid, uint32_t ent) {
    for (int i = 0; i < g_duelRetiredN; ++i)
        if (g_duelRetired[i].uid == uid) {
            if (g_duelRetired[i].ent == ent) return true;
            g_duelRetired[i] = g_duelRetired[--g_duelRetiredN];   // a different entity now: the old one is gone
            return false;
        }
    return false;
}

static bool DuelRestoreOne(uint32_t slot, uint32_t oldRef, uint32_t newRef) {
    __try {
        if (IsBadReadPtr(reinterpret_cast<void*>(slot), 4) || !oldRef ||
            IsBadReadPtr(reinterpret_cast<void*>(oldRef), 16)) return false;
        if (*reinterpret_cast<uint32_t*>(slot) != newRef) return false;
        *reinterpret_cast<uint32_t*>(slot) = oldRef;                                    // their own pack back
        InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(newRef + 4), -1);       // ours, given back
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static void DuelUnapply(uint8_t* addon, const char* why) {
    int restored = 0, left = 0;
    for (int i = 0; i < g_duelAppliedN; ) {
        DuelApplied r = g_duelApplied[i];
        if (addon && r.addon != addon) { ++i; continue; }
        const bool ok = DuelRestoreOne(r.slot, r.oldRef, r.newRef);
        if (ok) ++restored; else ++left;
        Log("[duel] %s: target %08x ent=%08x slot %08x %s", why, r.uid, r.ent, r.slot,
            ok ? "original pack restored" : "no longer holds our pack -- left alone");
        if (g_duelRetiredN < 64) { g_duelRetired[g_duelRetiredN].uid = r.uid; g_duelRetired[g_duelRetiredN].ent = r.ent; ++g_duelRetiredN; }
        g_duelApplied[i] = g_duelApplied[--g_duelAppliedN];
    }
    if (restored || left) Log("[duel] %s: %d restored, %d left alone", why, restored, left);
}

// how often a target's pack was (re)applied this world session
static uint32_t g_duelApplyUid[64];
static int      g_duelApplyCnt[64];
static int      g_duelApplyN = 0;
static int DuelCountApply(uint32_t uid) {
    for (int k = 0; k < g_duelApplyN; ++k) if (g_duelApplyUid[k] == uid) return ++g_duelApplyCnt[k];
    if (g_duelApplyN < 64) { g_duelApplyUid[g_duelApplyN] = uid; g_duelApplyCnt[g_duelApplyN] = 1; ++g_duelApplyN; }
    return 1;
}

// DLCBehaviorAddon lifecycle from dlcworldcomponent.dll (see Duel pack lifecycle)
static void __cdecl DwcBehaviorAddonEvent(void* addonObj, int slot) {
    uint8_t* addon = static_cast<uint8_t*>(addonObj);
    for (int i = 0; i < g_dlcGraphAddonN; ++i)          // DLCGraphAddon: see GRAPH ADDON UNDO
        if (g_dlcGraphAddons[i] == addonObj) { DlcGraphAddonEvent(i, slot); return; }
    int a = -1;
    for (int i = 0; i < g_bhvAddonN; ++i) if (g_bhvAddons[i] == addon) { a = i; break; }
    Log("[duel] DLCBehaviorAddon %p (#%d) slot %d (%s)", addon, a, slot,
        slot == 12 ? "apply" : slot == 13 ? "unapply" : slot == 14 ? "activate" : "deactivate");
    switch (slot) {
    case 15:                                           // deactivate: in-place world teardown
        DuelUnapply(addon, "addon deactivate (slot 15)");
        break;
    case 13:                                           // unapply: world unload / quit
        DuelUnapply(addon, "addon unapply (slot 13)");
        if (a >= 0 && a < 16 && g_packHeld[a]) {       // the addon's own pack reference
            __try {
                if (*reinterpret_cast<uint32_t*>(g_packHeld[a] + 12) == g_packHeldUid[a])
                    InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(g_packHeld[a] + 4), -1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            g_packHeld[a] = 0;
        }
        break;
    case 12: case 14:                                  // apply / activate: re-arm, the tick applies
        g_duelDoneN = 0; g_duelApplyN = 0;
        memset(g_duelMiss, 0, sizeof(g_duelMiss));
        g_duelGripeReset = true;
        break;
    }
}


// Keep addon objects that survived a world reload, drop the ones that died. After the first
// reload the DLCWorld bundle stays resident and the addon objects are reused without being
// re-deserialized, so clearing the lists would leave them empty for good. An object whose first
// dword is still this class's synthesized vtable is alive.
static int CompactAddonList(void** list, int n, uint32_t classHash, const char* what) {
    void* want = LookupClassVtable(classHash);
    int keep = 0;
    for (int i = 0; i < n; ++i) {
        void* o = list[i];
        if (!o || IsBadReadPtr(o, 80)) continue;
        uint32_t vt = 0;
        __try { vt = *reinterpret_cast<uint32_t*>(o); }
        __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (want && vt != reinterpret_cast<uint32_t>(want)) continue;   // recycled into something else
        list[keep++] = o;
    }
    for (int i = keep; i < n; ++i) list[i] = nullptr;
    if (keep != n) Log("[world] %s: %d of %d addon(s) survived the world change", what, keep, n);
    return keep;
}

static void DlcSessionWorldReset() {
    InterlockedExchange(&g_archiveSafe, 0);   // teardown started: no archive lookups from now on
    for (int a = 0; a < 16; ++a) {            // the addons' own pack references (see g_packHeld)
        const uint32_t h = g_packHeld[a];
        g_packHeld[a] = 0;
        if (!h || IsBadReadPtr(reinterpret_cast<void*>(h), 16)) continue;
        __try {
            if (*reinterpret_cast<uint32_t*>(h + 12) != g_packHeldUid[a]) continue;  // recycled handle
            // decrement only; destroying (sub_50E2B0) mid-teardown is not ours to do
            InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(h + 4), -1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    g_bhvAddonN = CompactAddonList(reinterpret_cast<void**>(g_bhvAddons), g_bhvAddonN,
                                   0xBC5F0E3Fu, "DLCBehaviorAddon");
    g_dlcGraphAddonN = CompactAddonList(g_dlcGraphAddons, g_dlcGraphAddonN,
                                        0x68587BF5u, "DLCGraphAddon");
    // the merge destinations (graph books, duel packs) are rebuilt, so every done-marker resets
    if (g_graphUndoN)
        Log("[world] %d graph merge record(s) outlived slot 13 -- dropped (not written through)", g_graphUndoN);
    g_graphUndoN = 0;
    memset(g_dlcGraphApplied, 0, sizeof(g_dlcGraphApplied));
    memset(g_dlcGraphMerged, 0, sizeof(g_dlcGraphMerged));
    memset(g_dlcGraphMergeTries, 0, sizeof(g_dlcGraphMergeTries));
    g_duelDoneN = 0;
    g_duelApplyN = 0;
    memset(g_duelMiss, 0, sizeof(g_duelMiss));
    g_duelGripeReset = true;          // re-arm the per-addon log throttles too
    memset(g_duelPackReqAt, 0, sizeof(g_duelPackReqAt));
    g_unloadProbeCount = 0;               // let THIS teardown report too, not just the first
    ResetPerWorldState("world change");   // weak-state tables, anim merges, subtitle markers
    InterlockedExchange(&g_princeAbilityData, 0);   // the Prince object goes with the world
    RuleWatchDropRoots(false);
    Log("[world] DLC session state reset for the world change (addon lists, duel targets, merge roots)");
}


// Instances of a patched actor. Console applies at world load (slot 12), before anything spawns, so
// every spawned instance carries the DLC pack. Here targets are patched as they stream in, so an
// enemy spawned later (after a fight restart) gets the addon's pack when it holds the exact pack
// object that addon replaced on its own targets.
static void DuelApplyToLiveEnemy() {
    uint32_t prince = 0, enemy = 0;
    if (!ChargeLiveDuellists(&prince, &enemy) || !enemy) return;
    __try {
        const uint32_t bhv = FindCharacterBehavior(enemy);
        if (!bhv) return;
        const BhvDataOff* bd = LookupBhv(g_lastBhvHash);
        if (!bd) return;
        const uint32_t cbd  = bhv + bd->off;
        const uint32_t slot = cbd + OFF_CBD_DUELPACK;
        if (IsBadReadPtr(reinterpret_cast<void*>(slot), 4)) return;
        const uint32_t cur = *reinterpret_cast<uint32_t*>(slot);
        if (!cur || IsBadReadPtr(reinterpret_cast<void*>(cur), 16)) return;
        const uint32_t curObj = *reinterpret_cast<uint32_t*>(cur);
        if (!curObj) return;
        for (int i = 0; i < g_duelAppliedN; ++i) {
            const DuelApplied& r = g_duelApplied[i];
            if (r.slot == slot || cur == r.newRef) return;                  // a target, or already ours
            if (!r.oldRef || IsBadReadPtr(reinterpret_cast<void*>(r.oldRef), 16)) continue;
            if (*reinterpret_cast<uint32_t*>(r.oldRef) != curObj) continue;  // not the pack it replaced
            uint8_t* addon = r.addon;
            const uint32_t newRef = r.newRef;
            InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(newRef + 4), 1);   // as the target apply
            *reinterpret_cast<uint32_t*>(slot) = newRef;
            DuelRecordApplied(addon, 0, enemy, slot, cur, newRef);
            Log("[duel] APPLIED to instance ent=%08x bhv=%08x (%s Data@%u): holds pack %08x, which addon %p "
                "replaced on its target %08x -> %08x[obj=%08x]", enemy, bhv, bd->name, bd->off, curObj, addon,
                r.uid, newRef, *reinterpret_cast<uint32_t*>(newRef));
            ChargeNoteParticipant(enemy, bhv, *reinterpret_cast<uint32_t*>(newRef));
            WeakStateNoteTarget(reinterpret_cast<void*>(enemy), addon);
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
}

static void DuelApplyTick() {
    if (g_noMkDuel || g_bhvAddonN == 0) return;
    if (!DlcWorldIsLive()) return;              // see DlcWorldIsLive: never into a base-game session
    int* miss = g_duelMiss;
    void* reg = *reinterpret_cast<void**>(EXE(0x00F0E864));
    if (!reg) return;
    typedef void* (__thiscall *FindByUidFn)(void*, uint32_t);

    for (int a = 0; a < g_bhvAddonN; ++a) {
        uint8_t* o = g_bhvAddons[a];
        if (!o || IsBadReadPtr(o, 80)) continue;
        // the replacement pack must be resident (PS3: `if (v17)`); report the first few refusals
        static int gripe[16] = {0};
        if (g_duelGripeReset) { for (int q = 0; q < 16; ++q) gripe[q] = 0; g_duelGripeReset = false; }
        uint32_t packSlot = *reinterpret_cast<uint32_t*>(o + 36);
        if (!packSlot || IsBadReadPtr(reinterpret_cast<void*>(packSlot), 16)) {
            if (gripe[a]++ < 2) Log("[duel] addon#%d: NewDuelPack slot unreadable (%08x)", a, packSlot);
            continue;
        }
        uint32_t rf[4];
        for (int q = 0; q < 4; ++q) rf[q] = *reinterpret_cast<uint32_t*>(packSlot + 4 * q);
        if ((rf[2] & 0x10000000u) == 0 || rf[0] == 0) {
            // Stale after a reload. The new world re-deserialized the packs and DlcRegisterUid put them back
            // in the uid map; only the addon's own slot still points at the old object. sub_513BC0 is a pure
            // uid lookup. (A bundle request here could still be queued when the archive closes and crash in
            // sub_509BD0 at 0x449D39.)
            typedef uint32_t* (__thiscall *HandleByUidFn)(void* refMgr, uint32_t uid, int flag);
            uint32_t* fresh = nullptr;
            __try { fresh = reinterpret_cast<HandleByUidFn>(EXE(0x00513BC0))(
                                reinterpret_cast<void*>(ADDR_REF_MGR), rf[3], 0); }
            __except (EXCEPTION_EXECUTE_HANDLER) { fresh = nullptr; }
            if (!fresh || IsBadReadPtr(fresh, 16) || !(fresh[2] & 0x10000000u) || !fresh[0]) {
                if (gripe[a]++ < 2)
                    Log("[duel] addon#%d: NewDuelPack uid=%08x not in the uid map yet "
                        "[slot obj=%08x flags=%08x] -- waiting", a, rf[3], rf[0], rf[2]);
                continue;
            }
            packSlot = reinterpret_cast<uint32_t>(fresh);
            for (int q = 0; q < 4; ++q) rf[q] = fresh[q];
            static int said = 0;
            if (said++ < 8)
                Log("[duel] addon#%d: stale NewDuelPack slot -> fresh handle %08x (obj=%08x uid=%08x)",
                    a, packSlot, rf[0], rf[3]);
        }

        if (a < 16 && g_packHeld[a] != packSlot) {   // the addon slot's own count (see g_packHeld)
            __try {
                InterlockedExchangeAdd(reinterpret_cast<volatile LONG*>(packSlot + 4), 1);
                g_packHeld[a] = packSlot;
                g_packHeldUid[a] = rf[3];
                Log("[duel] addon#%d: holding a reference on its pack %08x (obj=%08x uid=%08x) -- survives "
                    "an in-place world restart", a, packSlot, rf[0], rf[3]);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        uint32_t* tArr = *reinterpret_cast<uint32_t**>(o + 8);
        uint32_t  tN   = (*reinterpret_cast<uint32_t*>(o + 12)) & 0x3FFF;
        if (!tArr || !tN || tN > 16 || IsBadReadPtr(tArr, tN * 4)) continue;

        for (uint32_t t = 0; t < tN; ++t) {
            uint32_t uid = tArr[t];
            if (!uid) continue;
            void* ent = nullptr;
            __try { ent = reinterpret_cast<FindByUidFn>(EXE(0x00534F20))(reg, uid); }
            __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
            if (!ent) continue;                    // not streamed in yet -- retry next tick
            if (DuelIsRetired(uid, reinterpret_cast<uint32_t>(ent))) continue;   // unapplied, dying
            // checked every tick against the slot itself: a save load resets the slot but can keep the entity
            bool done = false;
            for (int k = 0; k < g_duelDoneN; ++k)
                if (g_duelDoneUid[k] == uid) { done = true; break; }
            if (done) continue;                    // permanent refusal

            uint32_t bhv = FindCharacterBehavior(reinterpret_cast<uint32_t>(ent));
            if (!bhv) {
                // transient: the entity resolves before its components exist; retry next tick
                if (miss[a] < 3)
                    Log("[duel] target %08x ent=%p has no CharacterBehavior component yet "
                        "-- will retry", uid, ent);
                ++miss[a];
                continue;
            }
            const BhvDataOff* bd = LookupBhv(g_lastBhvHash);
            if (!bd) {
                // permanent: an unknown class will not become known
                DuelMarkDone(uid, reinterpret_cast<uint32_t>(ent));
                Log("[duel] target %08x bhv=%08x class hash %08x is not a known behaviour class "
                    "-- refusing to guess its Data offset", uid, bhv, g_lastBhvHash);
                continue;
            }
            uint32_t cbd  = bhv + bd->off;
            uint32_t slot = cbd + OFF_CBD_DUELPACK;
            if (IsBadReadPtr(reinterpret_cast<void*>(slot), 4)) continue;
            uint32_t oldRef = *reinterpret_cast<uint32_t*>(slot);
            // sub_5CE260 releases what the slot holds, so a zeroed slot is seeded with the engine's default
            // reference first (a NULL slot crashes sub_8B4C80: `mov eax,[ecx+70h]; test dword ptr [eax+8], ...`)
            if (!oldRef) {
                SeedRefSlot(reinterpret_cast<void*>(slot));
                oldRef = *reinterpret_cast<uint32_t*>(slot);
                Log("[duel] target %08x bhv=%08x slot %08x was NULL -- seeded -> %08x",
                    uid, bhv, slot, oldRef);
            }
            if (!oldRef || IsBadReadPtr(reinterpret_cast<void*>(oldRef), 16)) {
                if (miss[a] < 3)
                    Log("[duel] target %08x bhv=%08x slot %08x holds %08x -- not a ref yet, "
                        "will retry", uid, bhv, slot, oldRef);
                ++miss[a];
                continue;
            }
            uint32_t oldUid = *reinterpret_cast<uint32_t*>(oldRef + 12);
            if (oldRef == packSlot) continue;               // already holds the DLC pack
            // The slot still holds the engine's null reference (unk_E484D0, uid 0): the actor has not got its
            // own pack yet and the engine would overwrite ours afterwards. Wait for it.
            if (oldRef == EXE(0x00E484D0) || oldUid == 0) {
                if (miss[a] < 3)
                    Log("[duel] target %08x bhv=%08x slot %08x still holds the null reference -- "
                        "waiting for the actor's own pack before applying", uid, bhv, slot);
                ++miss[a];
                continue;
            }
            uint32_t newUid = *reinterpret_cast<uint32_t*>(packSlot + 12);
            uint32_t oldObj = *reinterpret_cast<uint32_t*>(oldRef);
            uint32_t oldFlg = *reinterpret_cast<uint32_t*>(oldRef + 8);
            // Addref and overwrite, not sub_5CE260. sub_5CE260(dst, src) releases *dst and may destroy it
            // (sub_50E2B0); the reference being replaced is the one the actor's own bundle just deserialized,
            // and destroying it mid-load broke a SendEventClip's Entity slot (+112). PS3 applies at world load,
            // before actor bundles stream in. Here the old reference is kept: one leaked count per target
            // (six at most) keeps the actor's own DuelPackAddon alive for the session.
            __try {
                uint32_t newRef = packSlot;     // the addon's slot, or the fresh handle above
                InterlockedExchangeAdd(
                    reinterpret_cast<volatile LONG*>(newRef + 4), 1);   // addref the new ref
                *reinterpret_cast<uint32_t*>(slot) = newRef;            // overwrite, no release
                DuelRecordApplied(o, uid, reinterpret_cast<uint32_t>(ent), slot, oldRef, newRef);
                if (DuelCountApply(uid) >= 50) {
                    DuelMarkDone(uid, reinterpret_cast<uint32_t>(ent));
                    Log("[duel] target %08x: pack applied 50 times this world session -- something keeps "
                        "replacing it; no more re-applies", uid);
                }
                Log("[duel] APPLIED addon#%d target=%08x ent=%p bhv=%08x (%s Data@%u) "
                    "cbd=%08x DuelPack ref %08x[obj=%08x flags=%08x uid=%08x] -> "
                    "%08x[obj=%08x uid=%08x]%s",
                    a, uid, ent, bhv, bd->name, bd->off, cbd,
                    oldRef, oldObj, oldFlg, oldUid,
                    packSlot, *reinterpret_cast<uint32_t*>(packSlot), newUid,
                    (oldUid == newUid && oldObj == 0)
                        ? "   <== same uid, DEAD ref replaced by live one"
                        : "   (old ref kept alive, not released)");
                ChargeNoteParticipant(reinterpret_cast<uint32_t>(ent), bhv,
                                      *reinterpret_cast<uint32_t*>(packSlot));
                // ApplyToTarget step 2: this entity's per-difficulty weak states come from the addon's
                // GoDuelDataAddon
                WeakStateNoteTarget(ent, o);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                DuelMarkDone(uid, reinterpret_cast<uint32_t>(ent));
                Log("[duel] target %08x FAULTED assigning DuelPack (code %08X)",
                    uid, GetExceptionCode());
            }
            // ApplyToTarget step 5: queue the AnimTable merge (independent of ActionBlocks)
            ChargeNoteAnimAddon(reinterpret_cast<uint32_t>(o));
            {
                uint32_t apN = (*reinterpret_cast<uint32_t*>(o + 68)) & 0x3FFF;
                uint32_t mcN = (*reinterpret_cast<uint32_t*>(o + 56)) & 0x3FFF;
                Log("[duel]   addon %p: AnimPairs=%u  MainCharacterActionBlocks=%u  "
                    "TargetAnimSet ref=%08x", o, apN, mcN,
                    *reinterpret_cast<uint32_t*>(o + 60));
            }
            uint32_t abN = (*reinterpret_cast<uint32_t*>(o + 48)) & 0x3FFF;
            if (abN) {
                // the moveset additions the charge actions live in (looked up through sub_A22A50)
                uint32_t arr = *reinterpret_cast<uint32_t*>(o + 44);
                Log("[duel]   AdditionalActionBlocks: n=%u arr=%08x", abN, arr);
                for (uint32_t k = 0; k < abN && k < 8; ++k) {
                    uint32_t r = 0;
                    if (ChargeReadU32(arr + 4 * k, &r) && r) ChargeNoteBlockRef(r);
                }
                for (uint32_t k = 0; k < abN && k < 8; ++k) {
                    uint32_t r = 0, obj = 0, ids = 0, idn = 0;
                    if (!ChargeReadU32(arr + 4 * k, &r) || !r) continue;
                    obj = ChargeResolveRef(r);
                    if (obj && !IsBadReadPtr(reinterpret_cast<void*>(obj), 32)) {
                        ChargeReadU32(obj + 24, &ids);
                        ChargeReadU32(obj + 28, &idn);
                    }
                    Log("[duel]     [%u] ref=%08x uid=%08x obj=%08x idTable=%08x count=%u",
                        k, r,
                        IsBadReadPtr(reinterpret_cast<void*>(r), 16) ? 0
                            : *reinterpret_cast<uint32_t*>(r + 12),
                        obj, ids, idn & 0x3FFF);
                }
            }
        }
    }
    DuelApplyToLiveEnemy();
}

// SendEventClip NULL-Entity guard at the faulting instruction:
//     008B4CF0  mov  eax, [ecx+70h]                  ; ecx = SendEventClip, +112 = Entity ref
//     008B4CF3  test dword ptr [eax+8], 10000000h    ; AV reading 0x8 when eax = 0
// SendEventClip: vtable 0xD7D580, hash e425ee6c, parent Clip, 136 bytes (Entity@112, EventInfo@116,
// EventInfo@124; Clone sub_8E48F0). Reached as this->vtable[21] from sub_87E920 via sub_8B4D50.
// With an empty Entity slot: log the clip and continue at 0x8B4D1F, the loop's next element.
// Displaces 10 bytes (0x8B4CF0..0x8B4CF9), neither relative:
//     8B 41 70                mov eax,[ecx+70h]
//     F7 40 08 00 00 00 10    test dword ptr [eax+8],10000000h
// The `test` runs last before resuming, because 0x8B4CFA is a `jz` on it.
static const uintptr_t ADDR_SEC_CHECK   = EXE(0x008B4CF0);
static uintptr_t g_resumeSecOk   = EXE(0x008B4CFA);   // straight after the displaced pair
static uintptr_t g_resumeSecSkip = EXE(0x008B4D1F);   // "advance to the next element"
