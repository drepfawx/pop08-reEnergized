// Slot-2 deserializers for DLC event classes. Wire order is taken from the PS3 slot-3
// deserializer (descriptor -> ctor at own_hash+0x40 -> vtable -> slot 3).
//
// Flat-uid fields (tr 0x001C0000 / 0x00120000) go through sub_4464B0, which reads one u32,
// resolves it and releases the slot's previous occupant, so the slot is seeded first (SeedRefSlot).
// By-reference arrays are [count][count x sub_517640], as in GoalDifficultySettings.

// Counted by-reference array into a fresh DArray at o+dataOff. On a failed allocation every
// element is still read into a scratch slot so the stream stays aligned.
static bool ReadCountedRefArray(void* stream, uint8_t* o, uint32_t dataOff, const char* what) {
    uint32_t n = 0;
    __try {
        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] %s: count read FAULTED (code %08X)", what, GetExceptionCode());
        return false;
    }
    if (n > 65536) {
        Log("[dlc] %s: implausible count %u -- refusing to consume", what, n);
        return false;
    }
    if (!n) return true;
    void** slots = reinterpret_cast<void**>(MakeDArray(o, dataOff, n, 4, what));
    uint32_t ti = 0;
    void* scratch = nullptr;
    for (uint32_t i = 0; i < n; ++i) {
        void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
        if (!slots) scratch = nullptr;
        __try {
            reinterpret_cast<ReadRefHelperFn>(ADDR_SUB_517640)(stream, dest, &ti);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] %s: element %u FAULTED (code %08X)", what, i, GetExceptionCode());
            return false;
        }
    }
    return true;
}

// seed, then read one flat uid field
static bool ReadUidField(void* stream, uint8_t* o, uint32_t off, uint32_t typeHash,
                         const char* what) {
    SeedRefSlot(o + off);
    __try {
        reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, typeHash, o + off, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] %s: uid at +%#x FAULTED (code %08X)", what, off, GetExceptionCode());
        return false;
    }
    return true;
}

static bool ReadScalarField(void* stream, uint8_t* o, uint32_t off, uint32_t width,
                            const char* what) {
    __try {
        if (width == 1)
            reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + off, nullptr, 1);
        else
            reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + off, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] %s: scalar at +%#x FAULTED (code %08X)", what, off, GetExceptionCode());
        return false;
    }
    return true;
}

// DLCGameStageEvent (0x1C5CBF4D). PS3 slot 3 sub_49A470: parent Deserialize, then one u32
// into +0x10. PC parent Event: descriptor 0xE99A18, vtable 0xD63488, slot 2 sub_8728B0.
static const uintptr_t ADDR_EVENT_DESER = EXE(0x008728B0);
static int g_dgseCount = 0;

extern "C" void __fastcall DLCGameStageEventDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_dgseCount < 3);
    if (trace) ++g_dgseCount;
    void* start = CursorOf(stream);
    // Event::Deserialize writes +4/+8 through sub_4464B0 (release-then-store); seed them
    SeedRefSlot(reinterpret_cast<uint8_t*>(obj) + 4);
    SeedRefSlot(reinterpret_cast<uint8_t*>(obj) + 8);
    DeserializeParentPlusScalar(obj, stream, ADDR_EVENT_DESER, 0x10, 4, "DLCGameStageEvent");
    if (trace) Log("[dlc] DLCGameStageEvent: done, %d bytes consumed",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)));
}

// defined with the charge code; EnemySpawnEvent::Deserialize reports StartWithClash
static void ChargeNoteClashEvent(uint32_t obj, uint32_t arena, bool shifter);
static void ChargeNoteParticipant(uint32_t ent, uint32_t bhv, uint32_t pack);
static void ChargeDumpComponents(uint32_t ent);
static void ChargeDumpMoveset(uint32_t ent);
static uint32_t ChargeResolveRef(uint32_t ref);
static void ChargeNoteBlockRef(uint32_t ref);
static void ChargeNoteAnimAddon(uint32_t addon);

// EnemySpawnEvent (0xD01A78EF). PS3 slot 3 sub_5D1BF8: parent Deserialize, uid (0x0984415E)
// into +0x14, then six bytes at +0x18..0x1D. PC parent EntityEvent: descriptor 0xE98F18,
// vtable 0xD63768, slot 2 sub_874A50.
static const uintptr_t ADDR_ENTITYEVENT_DESER = EXE(0x00874A50);
static int g_eseCount = 0;

static bool g_noClash = false;   // cfg DLC_KEEP_CLASH

extern "C" void __fastcall EnemySpawnEventDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_eseCount < 3);
    if (trace) ++g_eseCount;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    void* start = CursorOf(stream);
    bool ok = true;
    // seed Event's +4/+8 and EntityEvent's Entity slot at +0x10
    SeedRefSlot(o + 4);
    SeedRefSlot(o + 8);
    SeedRefSlot(o + 0x10);
    __try {
        reinterpret_cast<DeserFn>(ADDR_ENTITYEVENT_DESER)(obj, stream);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] EnemySpawnEvent: parent Deserialize FAULTED (code %08X)", GetExceptionCode());
        ok = false;
    }
    if (ok) ok = ReadUidField(stream, o, 0x14, 0x0984415Eu, "EnemySpawnEvent Arena");
    for (uint32_t i = 0; ok && i < 6; ++i)
        ok = ReadScalarField(stream, o, 0x18 + i, 1, "EnemySpawnEvent flag");

    // flags: +0x18 SpawnEnemy, +0x19 IsShapeShifter, +0x1A StartWithClash,
    // +0x1B StruggleWithoutElika, +0x1C ElikaDoesNotActivateWeakState, +0x1D InvulnerableEnemy
    if (ok && !IsBadWritePtr(o + 0x18, 6)) {
        static int shown = 0;
        bool shifter = (o[0x19] != 0), clash = (o[0x1A] != 0);
        if (shown < 24) {
            ++shown;
            Log("[dlc] EnemySpawnEvent flags: SpawnEnemy=%u IsShapeShifter=%u StartWithClash=%u "
                "StruggleWithoutElika=%u ElikaNoWeak=%u Invulnerable=%u  Arena=%08x",
                o[0x18], o[0x19], o[0x1A], o[0x1B], o[0x1C], o[0x1D],
                *reinterpret_cast<uint32_t*>(o + 0x14));
        }
        // DLC_NO_CLASH clears StartWithClash (old workaround from before the charge mechanic existed)
        if (clash) {
            if (g_noClash) {
                o[0x1A] = 0;
                Log("[dlc] EnemySpawnEvent: StartWithClash cleared (DLC_NO_CLASH set)");
            } else {
                ChargeNoteClashEvent(reinterpret_cast<uint32_t>(o),
                                     *reinterpret_cast<uint32_t*>(o + 0x14), shifter);
            }
        }
    }

    if (trace) Log("[dlc] EnemySpawnEvent: done, %d bytes consumed, ok=%d",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
}

// EnemySpawnEventSeed / EnemySpawnEvent, ported from X360.
//
// The seed's parent EventSeed (0x3AE012B2, PC vtable 0xD75434, abstract) is not usable as a
// parent row, so each slot is ported. Rosetta: X360 GenericEnemySpawnEvent(Seed) <-> PC, which
// lines up slot for slot with the DLC pair:
//
//   class / slot           X360 DLC        X360 Generic    PC Generic
//   Seed    0  dtor        sub_826D55A8    sub_826D7D58    sub_7D2E20
//   Seed    4  clone       sub_826E0218    sub_826E4768    sub_7DB2F0
//   Seed    9  fire        sub_82731B00    sub_82731BD0    sub_817050   (retn 0Ch)
//   Seed   10  new event   sub_826F8AC0    sub_826FD728    sub_7EEE00
//   Event   0  dtor        sub_82707400    sub_82709FF0    loc_7F7DB0
//   Event   4  clone       sub_826F8890    sub_826FD520    sub_7EECE0
//   fight start            sub_82731470    sub_827316F0    sub_816EB0   (fight manager)
//
// sub_82731470 differs from sub_827316F0 in four ways, reproduced on top of sub_816EB0:
// it returns for a null arena; it stores six flag bytes at FM+2979..2984 instead of the float at
// FM+2816 (PC +2000); it drops the sub_827032D0 (PC sub_7194C0) gate; and it only runs the spawn
// tail when SpawnEnemy is set.
//
// X360 FM +2978..+2985 have no room on PC (six bytes of padding between PC +2161 and +2168), so
// they live in g_fmDlcBytes (index 0 = X360 +2978) and are cleared where X360 clears them
// (sub_82730790 <-> PC sub_816450).
static uint8_t g_fmDlcBytes[8] = { 0 };

static const uintptr_t ADDR_FIGHT_MANAGER = EXE(0x00F38130);
static const uintptr_t ADDR_REFMGR_E483B0 = EXE(0x00E483B0);
typedef uint32_t (__thiscall* EseThis0)(uint32_t);
typedef uint32_t (__thiscall* EseThis1)(uint32_t, uint32_t);
typedef uint32_t (__thiscall* EseThis2)(uint32_t, uint32_t, uint32_t);

// sub_522AC0(size, 4, [F37420]) then (**F95598)->vt[1](2, size, pool, ...): the generic classes'
// allocation (alignment 4, unlike EngineAlloc's 8)
static uint32_t EseAlloc(uint32_t size) {
    void* tag = *reinterpret_cast<void**>(ADDR_DWORD_F37420);
    void* pool = reinterpret_cast<PoolSelectFn>(ADDR_SUB_522AC0_DO_NOT_CALL)(size, 4, tag);
    void* self = **reinterpret_cast<void***>(ADDR_DWORD_F95598);
    void** vt = *reinterpret_cast<void***>(self);
    return reinterpret_cast<uint32_t>(reinterpret_cast<QAllocFn>(vt[1])(self, 2, size, pool, 0, 0, 0, 0, 0));
}

// lock xadd [ref+4],-1; on zero and no flags in [ref+8] & 0E0FFFFFFh: sub_50E2B0(E483B0, ref)
static void EseRelease(uint32_t ref) {
    if (InterlockedDecrement(reinterpret_cast<LONG*>(ref + 4)) == 0 &&
        (*reinterpret_cast<uint32_t*>(ref + 8) & 0xE0FFFFFFu) == 0)
        reinterpret_cast<EseThis1>(EXE(0x0050E2B0))(ADDR_REFMGR_E483B0, ref);
}

static uint32_t* EseVtable(uint32_t ownHash) {
    return reinterpret_cast<uint32_t*>(LookupClassVtable(ownHash));
}

static int g_eseFireLogs = 0;

// DLCGameStageEventSeed / DLCGameStageEvent: the Epilogue ending's stage broadcasts
// {FinalFight, MourningKingKilled, Finished}. Parent SenderOverrideBroadcastingEventSeed
// (0x7519B348).
//
// The pair is retail PopGameStageEventSeed / PopGameStageEvent with another enum; the X360
// vtables line up slot for slot (DLC 0x8204FF40 / 0x8204FF14, Pop 0x8204A800 / 0x8204A7D4):
//   Seed   0 dtor   DLC sub_82693720 = Pop sub_8263EB80 but the vptr        PC Pop sub_6C2E60
//   Seed   4 clone  DLC sub_8269A898 = Pop sub_82646D58 (+20=4 pre-copy)    PC Pop sub_6C8760
//   Seed   9 fire   shared sub_821FC388 (parent row)                        PC sub_893B50
//   Seed  10 event  DLC sub_8269A958 = Pop sub_82646E10 + event+16 = 3      PC Pop sub_6C87E0
//   Seed  13 chan   DLC sub_82215CD8 -> dword_82E08B2C (Pop dword_82E09504)  PC sub_9D7360 -> dword_F381A0
//   Event  0 dtor   DLC sub_826936C0 = Pop sub_8263EB20 but the vptr        PC Pop sub_6C2E30
//   Event  4 clone  DLC sub_8269A7D0 = Pop sub_82646C98 (+16=3 pre-copy)    PC Pop sub_6C86D0
//   Event  9 copy   DLC sub_826B8EB0 = Pop sub_8266FE40 (+16=3 pre-copy)    PC Pop sub_6E4F70
// The channel dword_82E08B2C is PC dword_F381A0 (X360 sub_82627E70 = PC sub_6B1F00). Each DLC slot
// runs the PC Pop body and restores the DLC vptr on a newly allocated object.
static const uint32_t HASH_DLC_GAMESTAGE_SEED  = 0x41C63BE2u;
static const uint32_t HASH_DLC_GAMESTAGE_EVENT = 0x1C5CBF4Du;

extern "C" uint32_t __fastcall DgsSeedDtor(uint32_t self, uint32_t, uint32_t flags) {
    return reinterpret_cast<EseThis1>(EXE(0x006C2E60))(self, flags);
}

extern "C" uint32_t __fastcall DgsSeedClone(uint32_t self, uint32_t, uint32_t dest, uint32_t a2) {
    const uint32_t v = reinterpret_cast<EseThis2>(EXE(0x006C8760))(self, dest, a2);
    if (!dest && v)
        *reinterpret_cast<uint32_t*>(v) = reinterpret_cast<uint32_t>(EseVtable(HASH_DLC_GAMESTAGE_SEED));
    return v;
}

extern "C" uint32_t __fastcall DgsSeedNewEvent(uint32_t self, uint32_t) {
    const bool had = *reinterpret_cast<uint32_t*>(self + 4) != 0;
    const uint32_t r = reinterpret_cast<EseThis0>(EXE(0x006C87E0))(self);
    const uint32_t ev = *reinterpret_cast<uint32_t*>(self + 4);
    if (!had && ev) {
        *reinterpret_cast<uint32_t*>(ev) = reinterpret_cast<uint32_t>(EseVtable(HASH_DLC_GAMESTAGE_EVENT));
        *reinterpret_cast<uint32_t*>(ev + 16) = 3;
    }
    return r;
}

// slot 9 is the parent's sub_893B50; this only logs which stage is sent
extern "C" uint32_t __fastcall DgsSeedFire(uint32_t self, uint32_t, uint32_t a2, uint32_t a3, uint32_t a4) {
    static int n = 0;
    if (n < 24) {
        ++n;
        uint32_t ev = 0, stage = 0xFFFFFFFFu, mode = 0xFFFFFFFFu;
        __try {
            ev = *reinterpret_cast<uint32_t*>(self + 4);
            mode = *reinterpret_cast<uint32_t*>(self + 20);
            if (ev) stage = *reinterpret_cast<uint32_t*>(ev + 16);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("[stage] DLCGameStageEventSeed %08x FIRE: event=%08x DLCGameStage=%u mode=%u channel=%08x",
            self, ev, stage, mode, *reinterpret_cast<uint32_t*>(EXE(0x00F381A0)));
    }
    typedef uint32_t (__thiscall* FireFn)(uint32_t, uint32_t, uint32_t, uint32_t);
    return reinterpret_cast<FireFn>(EXE(0x00893B50))(self, a2, a3, a4);
}

extern "C" uint32_t __fastcall DgsEventDtor(uint32_t self, uint32_t, uint32_t flags) {
    return reinterpret_cast<EseThis1>(EXE(0x006C2E30))(self, flags);
}

extern "C" uint32_t __fastcall DgsEventClone(uint32_t self, uint32_t, uint32_t dest, uint32_t a3) {
    const uint32_t v = reinterpret_cast<EseThis2>(EXE(0x006C86D0))(self, dest, a3);
    if (!dest && v)
        *reinterpret_cast<uint32_t*>(v) = reinterpret_cast<uint32_t>(EseVtable(HASH_DLC_GAMESTAGE_EVENT));
    return v;
}

extern "C" uint32_t __fastcall DgsEventCopy(uint32_t self, uint32_t) {
    const uint32_t v = reinterpret_cast<EseThis0>(EXE(0x006E4F70))(self);
    if (v)
        *reinterpret_cast<uint32_t*>(v) = reinterpret_cast<uint32_t>(EseVtable(HASH_DLC_GAMESTAGE_EVENT));
    return v;
}

// DLCFrescoEventSeed shares the parent row but its slots 10/13 are unported (slot 13 would
// return a null channel), so its fire does nothing, with the real arity (retn 0Ch).
extern "C" uint32_t __fastcall DlcFrescoSeedFireUnported(uint32_t self, uint32_t, uint32_t, uint32_t, uint32_t) {
    static int n = 0;
    if (n++ < 8) Log("[stage] DLCFrescoEventSeed %08x FIRE: not ported -- no event sent", self);
    return 0;
}

// X360 sub_82731470(fightMgr, arena, SpawnEnemy, IsShapeShifter, StartWithClash,
//                   StruggleWithoutElika, ElikaDoesNotActivateWeakState, InvulnerableEnemy)
// over PC sub_816EB0 (FM+2704 -> +0x760, +2708 -> +0x764, +52 -> +0x34, +64 -> +0x40,
// +944 -> +0x2A0).
static void EseStartFight(uint32_t fm, uint32_t arena, const uint8_t* f) {
    const bool log = g_eseFireLogs < 24;
    if (!arena) { if (log) Log("[spawn]   start-fight: null arena -> nothing"); return; }
    const uint32_t desc = reinterpret_cast<EseThis0>(EXE(0x006FDCF0))(fm);
    const uint32_t v7 = reinterpret_cast<EseThis1>(EXE(0x0085F790))(arena, desc);
    if (!v7) { if (log) Log("[spawn]   start-fight: arena %08x is not an arena", arena); return; }
    if (!static_cast<uint8_t>(reinterpret_cast<EseThis0>(EXE(0x008448D0))(v7))) {
        if (log) Log("[spawn]   start-fight: arena %08x sub_8448D0 = false", v7);
        return;
    }
    const uint32_t cur = *reinterpret_cast<uint32_t*>(fm + 0x764);
    if ((*reinterpret_cast<uint32_t*>(cur + 8) & 0x10000000u) && *reinterpret_cast<uint32_t*>(cur) &&
        v7 != *reinterpret_cast<uint32_t*>(cur)) {
        if (log) Log("[spawn]   start-fight: a different arena %08x is current -> end it",
                     *reinterpret_cast<uint32_t*>(cur));
        reinterpret_cast<EseThis0>(EXE(0x007CCA90))(fm);
        reinterpret_cast<EseThis0>(EXE(0x00816450))(fm);
    }
    const int32_t state = *reinterpret_cast<int32_t*>(fm + 0x34);
    if (state != 1 || !*reinterpret_cast<uint8_t*>(v7 + 0x52)) {
        if (log) Log("[spawn]   start-fight: FM state=%d arena+0x52=%u -> not idle, nothing",
                     state, *reinterpret_cast<uint8_t*>(v7 + 0x52));
        return;
    }
    uint32_t tmp = arena;
    const uint32_t p = reinterpret_cast<EseThis1>(EXE(0x005B5930))(reinterpret_cast<uint32_t>(&tmp), arena);
    reinterpret_cast<EseThis1>(EXE(0x005CE260))(fm + 0x760, p);
    reinterpret_cast<EseThis0>(EXE(0x00745430))(reinterpret_cast<uint32_t>(&tmp));
    uint32_t tmp2 = reinterpret_cast<EseThis1>(EXE(0x00513AD0))(ADDR_REFMGR_E483B0, v7);
    reinterpret_cast<EseThis1>(EXE(0x005CE260))(fm + 0x764, reinterpret_cast<uint32_t>(&tmp2));
    reinterpret_cast<EseThis0>(EXE(0x00745430))(reinterpret_cast<uint32_t>(&tmp2));
    for (int i = 0; i < 6; ++i) g_fmDlcBytes[1 + i] = f[i];          // X360 FM+2979..2984

    const uint32_t v21 = reinterpret_cast<EseThis0>(EXE(0x00482DB0))(fm + 0x764);
    if (log) Log("[spawn]   start-fight: arena %08x bound to the fight manager; SpawnEnemy=%u", v7, f[0]);
    if (!f[0] || !v21) return;
    uint32_t r = reinterpret_cast<EseThis0>(EXE(0x007195A0))(v21);
    if (!reinterpret_cast<EseThis0>(EXE(0x00482DB0))(r)) return;
    r = reinterpret_cast<EseThis0>(EXE(0x007195A0))(v21);
    const uint32_t o = reinterpret_cast<EseThis0>(EXE(0x00482DB0))(r);
    const uint32_t v25 = reinterpret_cast<EseThis0>(EXE(0x006FDE70))(o);
    if (!v25) { if (log) Log("[spawn]   start-fight: no spawner on arena %08x", v21); return; }
    const uint32_t v27 = reinterpret_cast<EseThis0>(EXE(0x0079E2C0))(v25);
    if (v27) {
        if (!reinterpret_cast<EseThis0>(EXE(0x00482DB0))(fm + 0x40) ||
            !static_cast<uint8_t>(reinterpret_cast<EseThis2>(EXE(0x007F4A70))(fm, v21, fm + 0x2A0))) {
            if (log) Log("[spawn]   start-fight: participants not ready -> reset (sub_816450)");
            reinterpret_cast<EseThis0>(EXE(0x00816450))(fm);
            return;
        }
        const uint32_t c = reinterpret_cast<uint32_t (__cdecl*)(uint32_t)>(EXE(0x005A05C0))(
            reinterpret_cast<EseThis0>(EXE(0x0086A820))(v27));
        const uint32_t cfg = c ? reinterpret_cast<EseThis0>(
            *reinterpret_cast<uint32_t*>(*reinterpret_cast<uint32_t*>(c) + 0xF0))(c) : 0;
        if (!c || !*reinterpret_cast<uint8_t*>(cfg + 0x58)) {
            *reinterpret_cast<int32_t*>(fm + 0x34) = 3;
            if (log) Log("[spawn]   start-fight: FM state -> 3 (spawner %08x)", v25);
            return;
        }
        reinterpret_cast<EseThis0>(EXE(0x00940D90))(v25);
    }
    if (log) Log("[spawn]   start-fight: SPAWN via sub_912060(spawner %08x)", v25);
    reinterpret_cast<EseThis0>(EXE(0x00912060))(v25);
}

// Seed slot 9 -- X360 sub_82731B00 <-> PC sub_817050 (thiscall, three unused args, retn 0Ch).
extern "C" void __fastcall EseSeedFire(uint32_t self, uint32_t, uint32_t, uint32_t, uint32_t) {
    const uint32_t fm = *reinterpret_cast<uint32_t*>(ADDR_FIGHT_MANAGER);
    if (!fm) return;
    const uint32_t ev = *reinterpret_cast<uint32_t*>(self + 4);
    const uint32_t ref = *reinterpret_cast<uint32_t*>(ev + 0x14);
    InterlockedIncrement(reinterpret_cast<LONG*>(ref + 4));
    const uint32_t arena = (*reinterpret_cast<uint32_t*>(ref + 8) & 0x10000000u)
                             ? *reinterpret_cast<uint32_t*>(ref) : 0;
    const uint8_t* f = reinterpret_cast<uint8_t*>(ev + 0x18);
    if (g_eseFireLogs < 24) {
        ++g_eseFireLogs;
        Log("[spawn] EnemySpawnEventSeed %08x FIRE: event=%08x arena=%08x SpawnEnemy=%u IsShapeShifter=%u "
            "StartWithClash=%u StruggleWithoutElika=%u ElikaNoWeak=%u Invulnerable=%u",
            self, ev, arena, f[0], f[1], f[2], f[3], f[4], f[5]);
    }
    EseStartFight(fm, arena, f);
    EseRelease(ref);
}

// Event ctor -- X360 sub_826F8820: EntityEvent ctor, vtable, Arena = empty ref, six flags 0.
static uint32_t EseEventCtor(uint32_t o) {
    reinterpret_cast<EseThis0>(EXE(0x0086B940))(o);
    *reinterpret_cast<uint32_t*>(o) = reinterpret_cast<uint32_t>(EseVtable(0xD01A78EFu));
    *reinterpret_cast<uint32_t*>(o + 0x14) = reinterpret_cast<EseThis2>(EXE(0x00513B60))(ADDR_REFMGR_E483B0, 0, 0);
    memset(reinterpret_cast<uint8_t*>(o + 0x18), 0, 6);
    return o;
}

// Seed slot 10 -- X360 sub_826F8AC0 <-> PC sub_7EEE00: allocate the event into this+4.
extern "C" uint32_t __fastcall EseSeedNewEvent(uint32_t self, uint32_t) {
    const uint32_t mem = EseAlloc(32);
    const uint32_t ev = mem ? EseEventCtor(mem) : 0;
    *reinterpret_cast<uint32_t*>(self + 4) = ev;
    return ev;
}

// Seed slot 4 -- X360 sub_826E0218 <-> PC sub_7DB2F0 (thiscall(this, dest, a2), retn 8).
extern "C" uint32_t __fastcall EseSeedClone(uint32_t self, uint32_t, uint32_t dest, uint32_t a2) {
    uint32_t v = dest;
    if (!v) {
        v = EseAlloc(20);
        if (v) {
            reinterpret_cast<EseThis0>(EXE(0x008410F0))(v);
            *reinterpret_cast<uint32_t*>(v) = reinterpret_cast<uint32_t>(EseVtable(0x06B50CB1u));
        }
    }
    reinterpret_cast<EseThis2>(EXE(0x0084E6E0))(self, v, a2);
    return v;
}

// Seed slot 0 -- X360 sub_826D55A8 <-> PC sub_7D2E20 (retn 4).
extern "C" uint32_t __fastcall EseSeedDtor(uint32_t self, uint32_t, uint32_t flags) {
    *reinterpret_cast<uint32_t*>(self) = reinterpret_cast<uint32_t>(EseVtable(0x06B50CB1u));
    reinterpret_cast<EseThis0>(EXE(0x00856270))(self);
    if (flags & 1) reinterpret_cast<void (__cdecl*)(uint32_t)>(EXE(0x00B05EFA))(self);
    return self;
}

// Event slot 0 -- X360 sub_82707400/sub_826F8978 <-> PC loc_7F7DB0 (retn 4).
extern "C" uint32_t __fastcall EseEventDtor(uint32_t self, uint32_t, uint32_t flags) {
    const uint32_t ref = *reinterpret_cast<uint32_t*>(self + 0x14);
    *reinterpret_cast<uint32_t*>(self) = reinterpret_cast<uint32_t>(EseVtable(0xD01A78EFu));
    EseRelease(ref);
    reinterpret_cast<EseThis0>(EXE(0x0085FB40))(self);
    if (flags & 1) reinterpret_cast<void (__cdecl*)(uint32_t)>(EXE(0x00B05EFA))(self);
    return self;
}

// Event slot 4 -- X360 sub_826F8890 <-> PC sub_7EECE0 (thiscall(this, dest, a3), retn 8).
extern "C" uint32_t __fastcall EseEventClone(uint32_t self, uint32_t, uint32_t dest, uint32_t a3) {
    uint32_t v = dest;
    if (!v) {
        const uint32_t mem = EseAlloc(32);
        v = mem ? EseEventCtor(mem) : 0;
    }
    reinterpret_cast<EseThis2>(EXE(0x0086B990))(self, v, a3);
    reinterpret_cast<void (__cdecl*)(uint32_t, uint32_t, uint32_t)>(EXE(0x00517550))(v + 0x14, self + 0x14, 0);
    memcpy(reinterpret_cast<uint8_t*>(v + 0x18), reinterpret_cast<uint8_t*>(self + 0x18), 6);
    return v;
}

// X360 sub_82730790 zeroes FM+2977..2985; PC sub_816450 only has +2161 (= X360 +2977).
// Clear the side bytes, then run the displaced prologue:
//     816450  55           push ebp
//     816451  8B EC        mov  ebp, esp
//     816453  83 E4 F0     and  esp, 0FFFFFFF0h
//     816456  83 EC 14     sub  esp, 14h
static uintptr_t g_resumeFmReset = EXE(0x00816459);
