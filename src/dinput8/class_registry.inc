// Class name of an engine object: vtable slot 5 -> ClassDescriptor, name at +0x20.
static const char* RtClassName(uint32_t obj) {
    static const char kUnk[] = "?";
    __try {
        if (!obj || IsBadReadPtr(reinterpret_cast<void*>(obj), 4)) return kUnk;
        const uint32_t vt = *reinterpret_cast<uint32_t*>(obj);
        // only call through a real exe vtable (.rdata) into exe code; anything else could run data
        if (vt < 0x00C00000u || vt >= 0x00F50000u) return kUnk;
        if (IsBadReadPtr(reinterpret_cast<void*>(vt + 20), 4)) return kUnk;
        const uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 20);        // slot 5 = descriptor
        if (fn < 0x00401000u || fn >= 0x00D25000u) return kUnk;
        const uint32_t desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(obj);
        if (!desc || IsBadReadPtr(reinterpret_cast<void*>(desc + 0x20), 4)) return kUnk;
        const char* c = *reinterpret_cast<const char**>(desc + 0x20);
        return (c && !IsBadStringPtrA(c, 64)) ? c : kUnk;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return kUnk; }
}

static bool PatchJmp(uintptr_t at, void* to, size_t displaced, const char* what);   // defined below

// EnergizeObject (0xCF2D0F0A). PS3 slot 3 sub_84CBC0; no parent Deserialize call. Order:
//     uid 0x0984415E -> +0x04   (PC: moved to +0x3C, see below)
//     byte -> +0x34, byte -> +0x35, byte -> +0x36
//     ref-array -> +0x08, ref-array -> +0x10, ref-array -> +0x18
//     uid 0x824A23BA -> +0x20, uid 0x824A23BA -> +0x24
//     u32 -> +0x28, u32 -> +0x2C, u32 -> +0x30      (floats, read as raw dwords)
static int g_energizeCount = 0;

extern "C" void __fastcall EnergizeObjectDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_energizeCount < 3);
    if (trace) ++g_energizeCount;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    void* start = CursorOf(stream);
    // +0x3C, not +4: PC's +4 is the object-registry word (see g_fields_cf2d0f0a); a reference
    // stored there resolves a garbage slot when a save reuses this uid
    bool ok = ReadUidField(stream, o, 0x3C, 0x0984415Eu, "EnergizeObject Entity (+0x3C, moved off +4)");
    static const uint32_t kEoBytes[3] = { 0x34, 0x35, 0x36 };
    for (uint32_t i = 0; ok && i < 3; ++i)
        ok = ReadScalarField(stream, o, kEoBytes[i], 1, "EnergizeObject flag");
    static const uint32_t kEoArrays[3] = { 0x08, 0x10, 0x18 };
    for (uint32_t i = 0; ok && i < 3; ++i)
        ok = ReadCountedRefArray(stream, o, kEoArrays[i], "EnergizeObject ActionEvent array");
    if (ok) ok = ReadUidField(stream, o, 0x20, 0x824A23BAu, "EnergizeObject +0x20");
    if (ok) ok = ReadUidField(stream, o, 0x24, 0x824A23BAu, "EnergizeObject +0x24");
    static const uint32_t kEoFloats[3] = { 0x28, 0x2C, 0x30 };
    for (uint32_t i = 0; ok && i < 3; ++i)
        ok = ReadScalarField(stream, o, kEoFloats[i], 4, "EnergizeObject float");
    if (trace) Log("[dlc] EnergizeObject: done, %d bytes consumed, ok=%d",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
}

// MagicPlateEnergizeComponentParams (0xF61CDF0B). PS3 slot 3 sub_84D9B8: parent, uid
// (0x0984415E) into +0x1C, two uids (0x824A23BA) into +0x20/+0x24, four by-reference arrays at
// +0x28/+0x30/+0x38/+0x40. The +0x1C uid is the parent's inlined tail; PC's parent
// MagicPlateReboundComponentParams (sub_6B0FE0) already reads it, so it is not read here.
// PC parent: descriptor 0xE5DC70, vtable 0xD56AD8, slot 2 sub_6B0FE0.
static const uintptr_t ADDR_MPRCP_DESER = EXE(0x006B0FE0);
static int g_mpecpCount = 0;

extern "C" void __fastcall MagicPlateEnergizeComponentParamsDeserialize(void* obj, void* /*edx*/,
                                                                       void* stream) {
    bool trace = (g_mpecpCount < 3);
    if (trace) ++g_mpecpCount;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    void* start = CursorOf(stream);
    bool ok = true;
    // the parent stores +0x1C through sub_4464B0 (release-then-store); seed it
    SeedRefSlot(o + 0x1C);
    __try {
        reinterpret_cast<DeserFn>(ADDR_MPRCP_DESER)(obj, stream);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] MagicPlateEnergizeComponentParams: parent Deserialize FAULTED (code %08X)",
            GetExceptionCode());
        ok = false;
    }
    if (ok) ok = ReadUidField(stream, o, 0x20, 0x824A23BAu, "MagicPlateEnergize +0x20");
    if (ok) ok = ReadUidField(stream, o, 0x24, 0x824A23BAu, "MagicPlateEnergize +0x24");
    static const uint32_t kMpArrays[4] = { 0x28, 0x30, 0x38, 0x40 };
    for (uint32_t i = 0; ok && i < 4; ++i)
        ok = ReadCountedRefArray(stream, o, kMpArrays[i], "MagicPlateEnergize array");
    // +0x18 Enabled / +0x19 ManualActivation keep their authored values (read by the parent, sub_6A50E0).
    // ManualActivation must not be forced on: the plate switch sub_6DEC90 (X360 sub_82666AB0) leaves
    // a manual plate's MagicPlateComponent alone, so it stayed inactive and the landing action
    // sub_5D4F30 never chained the Prince into the plate's Target -- the wall run on the energize wall.
    if (trace) Log("[dlc] MagicPlateEnergizeComponentParams: done, %d bytes consumed, ok=%d, "
                   "Enabled=%u ManualActivation=%u",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0, o[0x18], o[0x19]);
}

// Classes without own fields deserialize through the parent. The parent's reference readers
// release the slot's old value before storing; the engine ctor seeds those slots with the shared
// default reference, but our zero-filled instances hold NULL, so they are seeded here first.
//
// Slots each parent writes:
//   Event::Deserialize          0x008728B0  sub_4464B0 -> this+4, this+8
//   SenderOverrideBroadcasting  0x00910120 -> sub_89CE40: sub_8478B0 first, then
//                                            sub_517640 -> this+24, sub_517890 -> this+28
//   EventSeed::Deserialize      0x007C8280 -> sub_8478B0: sub_519870 -> this+4
// (sub_473CA0/sub_517790 targets are embedded objects, not reference slots, and are not seeded.)
static void DelegateToParentDeser(void* obj, void* stream, uintptr_t parentDeser, const char* what) {
    __try {
        reinterpret_cast<DeserFn>(parentDeser)(obj, stream);
    } __except (FaultFilter(GetExceptionInformation())) {
        Log("[dlc] %s: parent Deserialize %#x FAULTED at %p (code %08X, target %p)",
            what, parentDeser, g_faultAt, GetExceptionCode(), g_faultAddr);
    }
}

extern "C" void __fastcall DLCFrescoEventDeserialize(void* obj, void*, void* stream) {
    DelegateToParentDeser(obj, stream, EXE(0x008728B0), "DLCFrescoEvent");
}
extern "C" void __fastcall DLCFrescoEventSeedDeserialize(void* obj, void*, void* stream) {
    DelegateToParentDeser(obj, stream, EXE(0x00910120), "DLCFrescoEventSeed");
}
extern "C" void __fastcall DLCGameStageEventSeedDeserialize(void* obj, void*, void* stream) {
    DelegateToParentDeser(obj, stream, EXE(0x00910120), "DLCGameStageEventSeed");
}
extern "C" void __fastcall EnemySpawnEventSeedDeserialize(void* obj, void*, void* stream) {
    DelegateToParentDeser(obj, stream, EXE(0x007C8280), "EnemySpawnEventSeed");
}

// Slot-2 placeholder for unported Deserialize: reads nothing (the stream desyncs after it),
// so it logs the class name (own slot 5 descriptor, +0x20). Returns 0, retn 4.
extern "C" void __fastcall NoopDeserLogged(void* obj, void* /*edx*/, void* /*stream*/) {
    static const char* seen[64] = {0};
    static int nSeen = 0;
    const char* nm = nullptr;
    __try {
        void** vt = *reinterpret_cast<void***>(obj);
        typedef void* (__thiscall* GetDescFn)(void*);
        void* d = reinterpret_cast<GetDescFn>(vt[5])(obj);
        if (d && !IsBadReadPtr(reinterpret_cast<uint8_t*>(d) + 0x20, 4))
            nm = *reinterpret_cast<const char**>(reinterpret_cast<uint8_t*>(d) + 0x20);
    } __except (EXCEPTION_EXECUTE_HANDLER) { nm = nullptr; }
    if (!nm || IsBadReadPtr(nm, 1)) nm = "(unknown)";
    for (int i = 0; i < nSeen; ++i) if (seen[i] == nm) return;      // one line per class
    if (nSeen < 64) {
        seen[nSeen++] = nm;
        Log("[dlc] *** UNPORTED Deserialize called: %s -- consumes 0 bytes, stream WILL desync", nm);
    }
}

// Per-class vtables (64 slots) so each DLC class returns its own ClassDescriptor from slot 5.
//
// Slot 5 is `mov eax, <descriptor>; retn` (retail sub_9108F0 shape, no stack argument); the
// engine dereferences its result on object load (0x8F8A05). Rows are 64 slots because the engine
// calls well past 15 (sub_885D10: slots 20/23/28; sub_87E920: slot 21); shorter rows ran into the
// next class's row.
static void*    g_classVtables[64][64];
static uint8_t* g_descThunks = nullptr;
static uint32_t g_classHashForSlot[64];
static int      g_classVtableCount = 0;

// uid teardown for synthesized DLC classes. Retail slot 8 chains end in ManagedObject's
// sub_536A40, whose core sub_534FE0(this) erases the object from the uid map. Classes without a
// parent row never did, so the map kept freed objects and the next level load got a dead one back
// from sub_534F70 (crash at 0x515BD3 on PWR_Energize_009). sub_534FE0 is used directly because
// Object-rooted classes (e.g. EnergizeObject) keep a field at +4, which sub_536A40 treats as
// flags. Erasing an unregistered object is a no-op. DLC_NO_UID_TEARDOWN disables it.
static bool g_dlcUidTeardown = true;
static int  g_uidTeardownLogs = 0;
static void DlcTeardownImplInner(void* obj, const char* via) {
    if (!obj) return;
    uint32_t vt = 0, hash = 0;
    __try {
        vt = *reinterpret_cast<uint32_t*>(obj);
        for (int i = 0; i < g_classVtableCount; ++i)
            if (static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_classVtables[i])) == vt) {
                hash = g_classHashForSlot[i];
                break;
            }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    CRITICAL_SECTION* cs = *reinterpret_cast<CRITICAL_SECTION**>(EXE(0x00F3762C));
    const DWORD me = GetCurrentThreadId();
    LONG depthBefore = 0;
    if (cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) == me)
        depthBefore = cs->RecursionCount;
    uint32_t uid = 0;
    __try {
        // __thiscall: sub_534FE0 erases from [ecx] and [ecx+38h]; ecx = the uid-map manager (*0xF0E864)
        const uint32_t mgr = *reinterpret_cast<uint32_t*>(EXE(0x00F0E864));
        if (mgr)
            uid = reinterpret_cast<uint32_t (__thiscall*)(uint32_t, uintptr_t)>(EXE(0x00534FE0))(
                mgr, reinterpret_cast<uintptr_t>(obj));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        while (cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) == me &&
               cs->RecursionCount > depthBefore)
            LeaveCriticalSection(cs);
        Log("[uid] teardown FAULT (%s) obj=%p vt=%08x class=%08X -- lock released", via, obj, vt, hash);
        return;
    }
    if (g_uidTeardownLogs < 48) {
        ++g_uidTeardownLogs;
        Log("[uid] teardown (%s) obj=%p vt=%08x class=%08X -> %s uid=%08x",
            via, obj, vt, hash, uid ? "unregistered" : "was not registered,", uid);
    }
}
static void __stdcall DlcTeardownImpl(void* obj) {
    const LONG entry = UidLockDepthMine();
    DlcTeardownImplInner(obj, "slot 8");
    UidLockRestore(entry, "DlcTeardown slot 8", 0);
}
static void* g_teardownImplPtr = reinterpret_cast<void*>(&DlcTeardownImpl);
// Slot 0, deleting destructor (thiscall, flags, retn 4, returns this). Level objects are released
// through here, not slot 8. Only erases the uid registration; frees nothing, like the old stub.
static void __stdcall DlcDtorImpl(void* obj) {
    const LONG entry = UidLockDepthMine();
    DlcTeardownImplInner(obj, "slot 0 dtor");
    UidLockRestore(entry, "DlcTeardown slot 0", 0);
}
static void* g_dtorImplPtr = reinterpret_cast<void*>(&DlcDtorImpl);
__declspec(naked) static void DlcDtorThunk() {
    __asm {
        push ecx                             // keep this for the return value
        push ecx                             // DlcDtorImpl(obj), stdcall
        call dword ptr [g_dtorImplPtr]
        pop  eax                             // return this
        retn 4                               // the flags argument
    }
}
__declspec(naked) static void DlcTeardownThunk() {
    __asm {
        push ecx
        call dword ptr [g_teardownImplPtr]
        xor eax, eax
        retn
    }
}
static void* TeardownSlot8() {
    return g_dlcUidTeardown ? reinterpret_cast<void*>(&DlcTeardownThunk)
                            : reinterpret_cast<void*>(&VtableNoOpStub0);
}

// Diagnostic, read-only: who destroys a DuelPackAddon after an in-place world restart. Wraps
// slot 0 (deleting dtor, retn 4) and slot 8 (uninit, ecx only), logs the callers and runs the
// original.
static void* g_dpaOrig0 = nullptr;
static void* g_dpaOrig8 = nullptr;
static int   g_dpaKillLogs = 0;
extern "C" void __stdcall DpaKillProbe(uint32_t obj, int slot, uint32_t* esp) {
    if (g_dpaKillLogs >= 40) return;
    ++g_dpaKillLogs;
    char buf[400]; int len = 0;
    len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE,
                       "[duel] DuelPackAddon %08x slot %d called by %08x | stack:", obj, slot, esp ? esp[0] : 0);
    int found = 0;
    for (int i = 1; i < 96 && found < 8 && esp; ++i) {
        uint32_t v = 0;
        if (!ChargeReadU32(reinterpret_cast<uint32_t>(esp + i), &v)) break;
        if (v >= 0x00401000 && v < 0x00D25000) {
            len += _snprintf_s(buf + len, sizeof(buf) - len, _TRUNCATE, " %08x", v);
            ++found;
        }
    }
    Log("%s", buf);
}
__declspec(naked) static void DpaSlot0Wrap() {
    __asm {
        pushad
        pushfd
        lea  eax, [esp+36]          // -> return address
        push eax
        push 0
        push ecx
        call DpaKillProbe
        popfd
        popad
        jmp  dword ptr [g_dpaOrig0]
    }
}
__declspec(naked) static void DpaSlot8Wrap() {
    __asm {
        pushad
        pushfd
        lea  eax, [esp+36]
        push eax
        push 8
        push ecx
        call DpaKillProbe
        popfd
        popad
        jmp  dword ptr [g_dpaOrig8]
    }
}

static void* BuildClassVtable(int slot, uint32_t ownHash, void* descriptor) {
    if (slot < 0 || slot >= 64) return nullptr;
    if (!g_descThunks) {
        g_descThunks = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64 * 8,
                            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!g_descThunks) { Log("[dlc]   descriptor thunk alloc FAILED"); return nullptr; }
    }
    uint8_t* t = g_descThunks + slot * 8;
    t[0] = 0xB8;                              // mov eax, imm32
    memcpy(t + 1, &descriptor, 4);
    t[5] = 0xC3;                              // retn  (no argument -- matches sub_9108F0)

    // Seed each synthesized vtable from the parent's real PC vtable.
    //
    // Placeholder stubs have to guess each slot's arity, and a wrong guess corrupts the caller's
    // stack. Arity depends on the class, not the slot (retn immediate per slot):
    //     slot:                 0  1  2  3  4  5  6  7  8  9 10 11 12 13 14 15
    //     GenericRule           4  4  4  4  8  0  0  0  ?  4  4  4  8  0  4  8
    //     FXPopTargetEntityOp   4  4  4  4  8  0  0  0  ?  4  4  4  0  0  4  0
    //     Event / EntityEvent   ?  4  4  4  8  0  0  0  0  0  4  ?  ?  4  4  4
    //     MagicPlateRebound     ?  4  4  4  8  0  0  0  0  ?  4  4  4  8  0  0
    // The parent's own vtable gives correct arity and behaviour for every slot we do not override.
    //
    // slots = the vtable's real length measured in IDA (where the next vtable or non-code data
    // begins). Copying past it picks up the next class's vtable, which still looks like code.
    struct ParentVtableByHash { uint32_t parentHash; uintptr_t vtable; int slots; };
    const ParentVtableByHash kParentVtableByHash[] = {
        { 0xFA6F25A3u, EXE(0x00D63488), 11 },   // Event
        { 0x691A6344u, EXE(0x00D63768), 11 },   // EntityEvent
        { 0xBB96607Du, EXE(0x00D2EA84), 12 },   // ManagedObject
        // DuelPack: the real vtable is found by its getter sub_7C8B60 (mov eax,64F6C656h) at slot 6.
        // (0xD6B41C belongs to the unrelated class 0xFA99D49E; its slot 8 caused a quit crash.)
        { 0x64F6C656u, EXE(0x00D6D204), 12 },   // DuelPack
        { 0xE7FF04CEu, EXE(0x00D76260), 16 },   // EnableGraphRuleExecution
        { 0xA279DA53u, EXE(0x00D6BD30), 18 },   // FXPopTargetEntityOperator
        { 0x4B2E508Eu, EXE(0x00D56AD8),  9 },   // MagicPlateReboundComponentParams
        { 0xBDAFC86Eu, EXE(0x00D7B0F8), 16 },   // PlayVocalizationExecution
        { 0x3A4628D0u, EXE(0x00D82200), 11 },   // WorldContentElement
        // WorldComponent, parent of DLCWorldComponent (X360 vtable 0x82034E50). Getter sub_910890 at
        // slot 6. World teardown (sub_923AA0) calls slot 14 with ecx only; slots 12/13/14 are plain retn.
        { 0xDD4B9F35u, EXE(0x00D821B8), 18 },   // WorldComponent
        // IRuleCondition, parent of the PopAchievement* conditions. Getter sub_95B9E0 at slot 6.
        // Graph teardown (sub_96BEA0 -> sub_9AC520) calls slots 12/13 with ecx only.
        { 0x5F45D02Du, EXE(0x00D87E88), 13 },   // IRuleCondition
        // EventSeed is abstract (slots 9/10 __purecall); EnemySpawnEventSeed overrides both
        { 0x3AE012B2u, EXE(0x00D75434), 13 },   // EventSeed
        // SenderOverrideBroadcastingEventSeed, parent of DLCGameStageEventSeed and DLCFrescoEventSeed.
        // ctor sub_8615B0, getter sub_841120 at slot 6. Slot 9 is the shared fire sub_893B50 (X360
        // sub_821FC388, retn 0Ch); slots 10/13 are __purecall.
        { 0x7519B348u, EXE(0x00D76580), 15 },   // SenderOverrideBroadcastingEventSeed
    };
    // parentHash is at ClassDescriptor+0x24
    uint32_t parentHash = 0;
    if (descriptor) {
        __try { parentHash = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(descriptor) + 0x24); }
        __except (EXCEPTION_EXECUTE_HANDLER) { parentHash = 0; }
    }
    uintptr_t parentVt = 0;
    int       parentSlots = 0;
    for (size_t pv = 0; pv < sizeof(kParentVtableByHash) / sizeof(kParentVtableByHash[0]); ++pv) {
        if (kParentVtableByHash[pv].parentHash == parentHash) {
            parentVt    = kParentVtableByHash[pv].vtable;
            parentSlots = kParentVtableByHash[pv].slots;
            break;
        }
    }
    if (parentVt) {
        __try {
            // Copy only the parent's real slots, never past its end. Extra slots copied from the next
            // vtable once broke the shapeshifter fight: sub_86B850 calls slot 21 with one stack argument, and
            // the borrowed zero-pop functions there leaked 4 bytes of the caller's stack per element.
            int real = 0;
            for (int i = 0; i < 64; ++i) {
                void* e = (i < parentSlots)
                            ? *reinterpret_cast<void**>(parentVt + i * 4) : nullptr;
                uintptr_t v = reinterpret_cast<uintptr_t>(e);
                if (i < parentSlots && v == EXE(0x00B05F7E)) {
                    // __purecall: the DLC class should override it; until ported keep the placeholder
                    // (the real entry raises R6025)
                    g_classVtables[slot][i] = reinterpret_cast<void*>(&VtableNoOpStub);
                } else if (i < parentSlots && v >= 0x00401000u && v < 0x00D25000u) {
                    g_classVtables[slot][i] = e; ++real;
                } else {
                    g_classVtables[slot][i] = reinterpret_cast<void*>(&VtableNoOpStub);
                }
            }
            // past the parent's end, use the arities measured at the call sites
            if (parentSlots <= 8)  g_classVtables[slot][8]  = TeardownSlot8();
            if (parentSlots <= 15) g_classVtables[slot][15] = reinterpret_cast<void*>(&VtableNoOpStub0);
            if (parentSlots <= 21) g_classVtables[slot][21] = reinterpret_cast<void*>(&VtableRefGetterStub);
            // WorldComponent slot 15 is __purecall (0xB05F7E) and sub_84D540 calls it (ecx only) on every
            // world component at world start; keep the zero-argument no-op
            if (parentHash == 0xDD4B9F35u) g_classVtables[slot][15] = reinterpret_cast<void*>(&VtableNoOpStub0);
            Log("[dlc]   seeded vtable from parent %08X (%#x): %d real slots of %d declared, "
                "slots %d..63 stubbed (8/15 zero-arg, 21 ref-getter)",
                parentHash, parentVt, real, parentSlots, parentSlots);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            parentVt = 0;
            Log("[dlc]   parent vtable %#x unreadable, falling back to stubs", parentVt);
        }
    }
    if (!parentVt) {
        // No PC vtable for this parent (abstract or DLC-only). Placeholders, with the zero-argument
        // variant where the call has no stack argument:
        //   slot 8  -- sub_51EE80 tail-jumps to it (`mov eax,[ecx]; mov edx,[eax+20h]; jmp edx`)
        //   slot 15 -- sub_84D540 calls it as `mov ecx,eax; mov eax,[edx+3Ch]; call eax`
        for (int i = 0; i < 64; ++i) g_classVtables[slot][i] = reinterpret_cast<void*>(&VtableNoOpStub);
        g_classVtables[slot][8]  = TeardownSlot8();   // slot 8 = teardown: erase the uid registration
        if (g_dlcUidTeardown)                          // slot 0 = deleting dtor: same erase, frees nothing
            g_classVtables[slot][0] = reinterpret_cast<void*>(&DlcDtorThunk);
        g_classVtables[slot][15] = reinterpret_cast<void*>(&VtableNoOpStub0);
        g_classVtables[slot][21] = reinterpret_cast<void*>(&VtableRefGetterStub);
    }
    g_classVtables[slot][5] = t;

    // Slot 6, GetTypeHash: `mov eax, <own hash>; retn`, as on X360. SaveGame::AddObject
    // (sub_53EB60 -> sub_53DC10(obj, vt[6]())) needs it for uid-registered objects. Classes with a
    // parent row keep the parent's getter.
    if (!parentVt) {
        static uint8_t* s_hashThunks = nullptr;
        if (!s_hashThunks)
            s_hashThunks = static_cast<uint8_t*>(VirtualAlloc(nullptr, 64 * 8,
                                MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (s_hashThunks) {
            uint8_t* h = s_hashThunks + slot * 8;
            h[0] = 0xB8;                          // mov eax, imm32
            memcpy(h + 1, &ownHash, 4);
            h[5] = 0xC3;                          // retn
            g_classVtables[slot][6] = h;
        }
    }

    // Slot 2, Deserialize. A no-op leaves the class's bytes unread and desyncs the stream.
    // A class without own fields uses its parent's (PS3 DLCFrescoEventSeed slot 3 sub_46E6C8 is a pure
    // tail call to the parent). If the vtable was seeded from the parent, slot 2 already holds it;
    // otherwise it comes from the table below (each address agrees across all concrete PC subclasses).
    struct ZeroFieldDeser { uint32_t ownHash; void* thunk; const char* what; };
    const ZeroFieldDeser kZeroFieldDeser[] = {
        { 0x8FED6C70u, reinterpret_cast<void*>(&DLCFrescoEventSeedDeserialize),    "DLCFrescoEventSeed" },
        { 0x41C63BE2u, reinterpret_cast<void*>(&DLCGameStageEventSeedDeserialize), "DLCGameStageEventSeed" },
        { 0x06B50CB1u, reinterpret_cast<void*>(&EnemySpawnEventSeedDeserialize),   "EnemySpawnEventSeed" },
        { 0x6EBFA1A5u, reinterpret_cast<void*>(&DLCFrescoEventDeserialize),        "DLCFrescoEvent" },
    };
    if (!parentVt) {
        g_classVtables[slot][2] = reinterpret_cast<void*>(&NoopDeserLogged);   // reports itself
    }
    for (size_t z = 0; z < sizeof(kZeroFieldDeser) / sizeof(kZeroFieldDeser[0]); ++z) {
        if (kZeroFieldDeser[z].ownHash == ownHash) {
            // a thunk, so the parent's reference slots are seeded first
            g_classVtables[slot][2] = kZeroFieldDeser[z].thunk;
            Log("[dlc]   slot 2 -> seed+delegate to parent  (%s)", kZeroFieldDeser[z].what);
            break;
        }
    }
    if (ownHash == 0xB98B6142u) {                       // DLCWorldComponent
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcWorldComponentDeserialize);
        // Slot 15 (__purecall in WorldComponent) is called on every world component at world start.
        // X360's override (sub_82189DC8) activates the DLC addons; on PC dinput8 applies them from its own
        // ticks, so this stays a zero-argument no-op.
        g_classVtables[slot][15] = reinterpret_cast<void*>(&VtableNoOpStub0);
        g_dlcWorldComponentVtable = static_cast<void*>(g_classVtables[slot]);
        Log("[dlc]   installed DLCWorldComponent::Deserialize in slot 2 (vtable %p)",
            g_dlcWorldComponentVtable);
    } else if (ownHash == 0x3E237DA3u) {                // WorldMetaData
        g_classVtables[slot][2] = reinterpret_cast<void*>(&WorldMetaDataDeserialize);
        Log("[dlc]   installed WorldMetaData::Deserialize in slot 2");
    } else if (ownHash == 0x5939F4B8u) {                // DLCGamePlayAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcGamePlayAddonDeserialize);
        Log("[dlc]   installed DLCGamePlayAddon::Deserialize in slot 2");
    } else if (ownHash == 0x68587BF5u) {                // DLCGraphAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcGraphAddonDeserialize);
        Log("[dlc]   installed DLCGraphAddon::Deserialize in slot 2");
    } else if (ownHash == 0xB0625D9Au) {                // PlayVocalizationExecution2
        g_classVtables[slot][2] = reinterpret_cast<void*>(&PlayVocalizationExecution2Deserialize);
        Log("[dlc]   installed PlayVocalizationExecution2::Deserialize in slot 2");
    } else if (ownHash == 0x1C5CBF4Du) {                // DLCGameStageEvent
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DLCGameStageEventDeserialize);
        g_classVtables[slot][0] = reinterpret_cast<void*>(&DgsEventDtor);
        g_classVtables[slot][4] = reinterpret_cast<void*>(&DgsEventClone);
        g_classVtables[slot][9] = reinterpret_cast<void*>(&DgsEventCopy);
        Log("[dlc]   installed DLCGameStageEvent: Deserialize 2, dtor 0, clone 4, copy 9 (X360 port)");
    } else if (ownHash == 0x41C63BE2u) {                // DLCGameStageEventSeed
        // slot 2 already set by the seed+delegate table; slot 9 (parent FIRE) came from the row
        g_classVtables[slot][0]  = reinterpret_cast<void*>(&DgsSeedDtor);
        g_classVtables[slot][4]  = reinterpret_cast<void*>(&DgsSeedClone);
        g_classVtables[slot][9]  = reinterpret_cast<void*>(&DgsSeedFire);
        g_classVtables[slot][10] = reinterpret_cast<void*>(&DgsSeedNewEvent);
        g_classVtables[slot][13] = reinterpret_cast<void*>(EXE(0x009D7360));   // return dword_F381A0
        Log("[dlc]   installed DLCGameStageEventSeed: dtor 0, clone 4, FIRE 9, new-event 10, channel 13 (X360 port)");
    } else if (ownHash == 0x8FED6C70u) {                // DLCFrescoEventSeed
        g_classVtables[slot][9] = reinterpret_cast<void*>(&DlcFrescoSeedFireUnported);
        Log("[dlc]   DLCFrescoEventSeed: FIRE 9 kept inert (slots 10/13 unported), correct arity");
    } else if (ownHash == 0xD01A78EFu) {                // EnemySpawnEvent
        g_classVtables[slot][2] = reinterpret_cast<void*>(&EnemySpawnEventDeserialize);
        g_classVtables[slot][0] = reinterpret_cast<void*>(&EseEventDtor);
        g_classVtables[slot][4] = reinterpret_cast<void*>(&EseEventClone);
        Log("[dlc]   installed EnemySpawnEvent: Deserialize in slot 2, dtor slot 0, clone slot 4 (X360 port)");
    } else if (ownHash == 0x06B50CB1u) {                // EnemySpawnEventSeed
        // slot 2 already set by kZeroFieldDeser above
        g_classVtables[slot][0]  = reinterpret_cast<void*>(&EseSeedDtor);
        g_classVtables[slot][4]  = reinterpret_cast<void*>(&EseSeedClone);
        g_classVtables[slot][9]  = reinterpret_cast<void*>(&EseSeedFire);
        g_classVtables[slot][10] = reinterpret_cast<void*>(&EseSeedNewEvent);
        Log("[dlc]   installed EnemySpawnEventSeed: dtor 0, clone 4, FIRE 9, new-event 10 (X360 port)");
    } else if (ownHash == 0xCF2D0F0Au) {                // EnergizeObject
        g_classVtables[slot][2] = reinterpret_cast<void*>(&EnergizeObjectDeserialize);
        g_energizeObjectVtable  = static_cast<void*>(g_classVtables[slot]);
        Log("[dlc]   installed EnergizeObject::Deserialize in slot 2 (vtable=%p)",
            g_energizeObjectVtable);
    } else if (ownHash == 0xF61CDF0Bu) {                // MagicPlateEnergizeComponentParams
        g_classVtables[slot][2] = reinterpret_cast<void*>(&MagicPlateEnergizeComponentParamsDeserialize);
        Log("[dlc]   installed MagicPlateEnergizeComponentParams::Deserialize in slot 2");
    } else if (ownHash == 0xE815C799u) {                // FXPopTargetEntityOperator2
        g_classVtables[slot][2] = reinterpret_cast<void*>(&FXPopTargetEntityOperator2Deserialize);
        Log("[dlc]   installed FXPopTargetEntityOperator2::Deserialize in slot 2");
        g_classVtables[slot][4] = reinterpret_cast<void*>(&Op2Clone);
        Log("[dlc]   installed FXPopTargetEntityOperator2::Clone in slot 4 (X360 sub_826E4318: 40 bytes, keeps +36)");
        FxLoopTraceInstall(g_classVtables[slot]);
    } else if (ownHash == 0x66EEAEBEu) {                // EnableGraphRuleExecution2
        g_classVtables[slot][2] = reinterpret_cast<void*>(&EnableGraphRuleExecution2Deserialize);
        // and the two slots this class exists for: 13 Execute and 14, the save/restore
        g_classVtables[slot][13] = reinterpret_cast<void*>(&EnableGraphRuleExecution2Execute);
        g_classVtables[slot][14] = reinterpret_cast<void*>(&EnableGraphRuleExecution2OnExit);
        Log("[dlc]   installed EnableGraphRuleExecution2: Deserialize in slot 2, Execute in slot "
            "13, OnExit in slot 14 (the parent has nullsub_3 there)");
    } else if (ownHash == 0x44E9940Bu) {                // DuelPackAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DuelPackAddonDeserialize);
        Log("[dlc]   installed DuelPackAddon::Deserialize in slot 2");
    } else if (ownHash == 0x326FB7E9u) {                // StruggleActionAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&StruggleActionAddonDeserialize);
        Log("[dlc]   installed StruggleActionAddon::Deserialize in slot 2");
    } else if (ownHash == 0xD357417Du) {                // AttackByEnemy
        g_classVtables[slot][2] = reinterpret_cast<void*>(&AttackByEnemyDeserialize);
        Log("[dlc]   installed AttackByEnemy::Deserialize in slot 2");
    } else if (ownHash == 0xC44DB2E8u) {                // ChargeAction
        g_classVtables[slot][2] = reinterpret_cast<void*>(&ChargeActionDeserialize);
        Log("[dlc]   installed ChargeAction::Deserialize in slot 2");
    } else if (ownHash == 0x5CEA7B3Au) {                // ShapeShift
        g_classVtables[slot][2] = reinterpret_cast<void*>(&ShapeShiftDeserialize);
        Log("[dlc]   installed ShapeShift::Deserialize in slot 2");
    } else if (ownHash == 0xDD844BA4u) {                // AIDataDifficultySettingsAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&AIDataDifficultySettingsDeserialize);
        Log("[dlc]   installed AIDataDifficultySettingsAddon::Deserialize in slot 2");
    } else if (ownHash == 0xA7FE6E4Fu) {                // DLCCreditsAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcCreditsAddonDeserialize);
        Log("[dlc]   installed DLCCreditsAddon::Deserialize in slot 2");
    } else if (ownHash == 0x4CF9455Eu) {                // DLCLocalizationAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcLocalizationAddonDeserialize);
        Log("[dlc]   installed DLCLocalizationAddon::Deserialize in slot 2");
    } else if (ownHash == 0xAFF019C1u) {                // DLCExtraOasisInfoAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcExtraOasisInfoAddonDeserialize);
        Log("[dlc]   installed DLCExtraOasisInfoAddon::Deserialize in slot 2");
    } else if (ownHash == 0x4252BF9Cu) {                // DLCGameplaySettingsAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcGameplaySettingsAddonDeserialize);
        Log("[dlc]   installed DLCGameplaySettingsAddon::Deserialize in slot 2");
    } else if (ownHash == 0xFB98F9B8u) {                // DLCMissionAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcMissionAddonDeserialize);
        Log("[dlc]   installed DLCMissionAddon::Deserialize in slot 2");
    } else if (ownHash == 0xE5330C8Du) {                // GoDuelDataAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&GoDuelDataAddonDeserialize);
        Log("[dlc]   installed GoDuelDataAddon::Deserialize in slot 2");
    } else if (ownHash == 0x44E9940Bu) {                // DuelPackAddon
        g_duelPackAddonVtable   = static_cast<void*>(g_classVtables[slot]);
        g_classVtables[slot][4] = reinterpret_cast<void*>(&DuelPackAddonClone);
        if (!g_dpaOrig0) {                  // DIAGNOSTIC: who destroys a DuelPackAddon (see DpaKillProbe)
            g_dpaOrig0 = g_classVtables[slot][0];
            g_dpaOrig8 = g_classVtables[slot][8];
            g_classVtables[slot][0] = reinterpret_cast<void*>(&DpaSlot0Wrap);
            g_classVtables[slot][8] = reinterpret_cast<void*>(&DpaSlot8Wrap);
        }
        Log("[dlc]   installed DuelPackAddon::Clone in slot 4 (2800-byte clone; DuelPack's "
            "would have allocated 1836 and dropped the addon fields)");
    } else if (ownHash == 0xBC5F0E3Fu) {                // DLCBehaviorAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcBehaviorAddonDeserialize);
        Log("[dlc]   installed DLCBehaviorAddon::Deserialize in slot 2");
    } else if (ownHash == 0xBD6D533Bu) {                // DLCLoadOnDemandAddon
        g_classVtables[slot][2] = reinterpret_cast<void*>(&DlcLoadOnDemandAddonDeserialize);
        Log("[dlc]   installed DLCLoadOnDemandAddon::Deserialize in slot 2");
    }
    for (size_t i = 0; i < sizeof(kRuleConds) / sizeof(kRuleConds[0]); ++i) {
        if (kRuleConds[i].hash != ownHash) continue;
        g_classVtables[slot][2] =
            kRuleConds[i].variant == 1 ? reinterpret_cast<void*>(&RuleCondPlusByteDeserialize)
          : kRuleConds[i].variant == 2 ? reinterpret_cast<void*>(&RuleCondPlusDwordDeserialize)
                                       : reinterpret_cast<void*>(&IRuleConditionDeserialize);
        Log("[dlc]   installed %s::Deserialize in slot 2 (IRuleCondition variant %d)",
            kRuleConds[i].name, kRuleConds[i].variant);
        break;
    }

    g_classHashForSlot[slot] = ownHash;
    if (slot + 1 > g_classVtableCount) g_classVtableCount = slot + 1;
    return g_classVtables[slot];
}

static void* LookupClassVtable(uint32_t ownHash) {
    for (int i = 0; i < g_classVtableCount; ++i)
        if (g_classHashForSlot[i] == ownHash) return g_classVtables[i];
    return nullptr;
}

static void* BuildDescriptor(int slot, const DlcClassInfo& info) {
    uint8_t* d = g_descriptors[slot];
    memset(d, 0, 128);
    // Field record +16 packing. The engine reads a field's data offset as `w4 >> 18` (sub_525960 /
    // sub_529240 / sub_5259C0; bit 0x20000 = indirect), as in retail tables (FXTargetEntity's
    // Operator at +20 is 0x00500000). gen_dlc_dll_data.py emits `pcOffset << 2`, so convert once in
    // place; the `& 0xFFFC0000` test keeps a second pass idempotent.
    for (uint32_t i = 0; info.fields && i < info.fieldCount; ++i) {
        uint32_t& w4 = info.fields[i].w4;
        // array callbacks: the generated table holds the Steam address of nullsub_1
        if (info.fields[i].w5 == 0x008A3D40u) info.fields[i].w5 = EXE(0x008A3D40);
        if (info.fields[i].w6 == 0x008A3D40u) info.fields[i].w6 = EXE(0x008A3D40);
        if (w4 != 0 && (w4 & 0xFFFC0000u) == 0) w4 = (w4 >> 2) << 18;
    }
    *reinterpret_cast<FieldDesc**>(d + 0x00) = info.fields;
    *reinterpret_cast<uint16_t*>(d + 0x04)   = static_cast<uint16_t>(info.fieldCount);
    *reinterpret_cast<void**>(d + 0x08)      = nullptr;   // extraPtr
    *reinterpret_cast<uint8_t*>(d + 0x0c)    = 0;          // extraCount
    *reinterpret_cast<const char**>(d + 0x20) = info.name;
    *reinterpret_cast<uint32_t*>(d + 0x24)   = info.parentHash;
    *reinterpret_cast<uint32_t*>(d + 0x28)   = info.ownHash;
    *reinterpret_cast<uint32_t*>(d + 0x2c)   = info.objectSize;
    *reinterpret_cast<uint32_t*>(d + 0x30)   = info.flags;
    // Non-zero defaults every compiled descriptor carries:
    //   +0x38 : 0xFFFFFFFF sentinel
    //   +0x64 : packed {lo,hi} subclass interval, 0x7FFF/0x7FFF = unassigned; finalize (sub_50F0B0)
    //           replaces it with the preorder range the content collector compares
    //   +0x7c : object alignment, 8 with a 64-bit member, else 4
    *reinterpret_cast<uint32_t*>(d + 0x38)   = 0xFFFFFFFFu;
    *reinterpret_cast<uint32_t*>(d + 0x64)   = 0x7FFF7FFFu;
    uint32_t align = 4;
    for (uint32_t i = 0; i < info.fieldCount; ++i) {
        uint32_t kind = (info.fields[i].tr >> 16) & 0x3f;
        if (kind == 0x09 || kind == 0x1f) { align = 8; break; }   // UInt64
    }
    *reinterpret_cast<uint32_t*>(d + 0x7c)   = align;
    // +0x68 constructor callback: sub_534F70 / sub_509C50 construct on demand through it
    Ctors64::SetInfo(slot, info.objectSize, info.ownHash);
    *reinterpret_cast<void**>(d + 0x68) = reinterpret_cast<void*>(Ctors64::Get(slot));
    // WorldContentElement2's instances need a slot 5 returning this descriptor (BuildWce2Vtable)
    if (info.ownHash == 0x9c3c2af1u) {
        g_wce2Descriptor = reinterpret_cast<uintptr_t>(d);
        Log("[dlc]   WorldContentElement2 descriptor at %08x", g_wce2Descriptor);
    }
    BuildClassVtable(slot, info.ownHash, d);
    return d;
}

static void DwcEnsureLoaded();

extern "C" void __fastcall RegisterDlcClasses(void* registry) {
    Log("[dlc] RegisterDlcClasses: registry=%p, %d classes to register", registry, g_dlc_class_count);
    RegisterClassFn RegisterClass = reinterpret_cast<RegisterClassFn>(ADDR_SUB_50A2B0);
    for (int i = 0; i < g_dlc_class_count && i < 64; ++i) {
        const DlcClassInfo& info = g_dlc_classes[i];
        void* desc = BuildDescriptor(i, info);
        Log("[dlc]   registering %-32s hash=%08X parent=%08X size=%u fields=%u",
            info.name, info.ownHash, info.parentHash, info.objectSize, info.fieldCount);
        __try {
            RegisterClass(registry, desc);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc]   !!! EXCEPTION registering %s (code %08X) -- skipped", info.name, GetExceptionCode());
        }
    }
    Log("[dlc] RegisterDlcClasses done, calling real finalize");
    FinalizeRegistryFn Finalize = reinterpret_cast<FinalizeRegistryFn>(ADDR_SUB_50F0B0);
    Finalize(registry);
    // all class rows exist and no world is loaded: dlcworldcomponent.dll patches its rows now
    DwcEnsureLoaded();
}

static bool PatchCallSite() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_CALL_SITE), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_CALL_SITE);
    if (p[0] != 0xE8) {
        Log("[dlc] call site byte mismatch: expected E8, got %02X -- refusing to patch (exe build mismatch?)", p[0]);
        VirtualProtect(reinterpret_cast<void*>(ADDR_CALL_SITE), 5, oldProtect, &oldProtect);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&RegisterDlcClasses)
                                        - (ADDR_CALL_SITE + 5));
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_CALL_SITE), 5, oldProtect, &oldProtect);
    Log("[dlc] call site patched: 0x%08X now calls RegisterDlcClasses (%p)", ADDR_CALL_SITE, &RegisterDlcClasses);
    return true;
}
