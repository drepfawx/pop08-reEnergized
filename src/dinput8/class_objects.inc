// Generic per-class constructor callback (ClassDescriptor+0x68), modelled on ContentPackage's native
// constructor at 0x50AA60. sub_534F70 / sub_509C50 (resolve a class reference to a live instance)
// both call it and null-deref when it is unset. For the (0, 0) case the native ctor allocates
// objectSize through sub_522AC0(size, 8, tag) and the dword_F95598 manager's slot 1 (generic
// reflective construction, kind 2), then runs its class-specific defaults (sub_5077F0); our
// classes have no hand-written defaults.

// Placeholder vtable slot: __thiscall(this, arg) -> 0, retn 4. Callers such as sub_5176E0 call
// [[obj]+8](obj, ctx) on every constructed object, so a NULL vtable is not an option; the return
// value is unused (sub_51B6C0). ecx is never touched.
__declspec(naked) void VtableNoOpStub() {
    __asm {
        xor eax, eax
        retn 4
    }
}

// Zero-stack-argument variant. sub_51EE80 is
//     test ecx,ecx / jz ret / mov eax,[ecx] / mov edx,[eax+20h] / jmp edx
// a tail jump into slot 8 with only ecx, so the real method ends in a plain `retn`; `retn 4` would
// pop 4 bytes of the caller's frame (sub_50E2E0's flush crashed at 0x50E415 that way).
__declspec(naked) void VtableNoOpStub0() {
    __asm {
        xor eax, eax
        retn
    }
}
// Real PC vtables for synthesized instances, keyed by our class hash. The engine uses these
// objects: sub_9827D0 calls slot 5 on each WorldContentElement2 and dereferences the result
// (`*(WORD*)(v6 + 100)`). The parent's vtable is right for everything the subclass inherits; for
// WorldContentElement2 the parent is WorldContentElement (0x3A4628D0), vtable 0xD82200 installed by
// its initializer sub_9302A0 (`mov dword ptr [esi], offset off_D82200`). The parent's initializer
// also populates sub-objects ([obj+0x0C], [obj+0x14] from sub_513B60/sub_513BC0, [obj+8] cleared),
// so each entry names it and it is run on the fresh block. `initArg` is the global whose value the
// real ctor passes as the initializer's second argument (dword_F0E864); the third is 0 (no owner).
// PC exe addresses, so they live here rather than in the generated EBOOT-derived table (no ASLR).
struct ParentVtableEntry {
    uint32_t ownHash;
    uintptr_t vtable;
    uintptr_t initFn;
    uintptr_t initArgGlobal;
};
static const ParentVtableEntry g_parentVtables[] = {
    // WorldContentElement2 -> WorldContentElement (0x3A4628D0)
    { 0x9c3c2af1u, EXE(0x00D82200), EXE(0x009302A0), EXE(0x00F0E864) },
};

static const ParentVtableEntry* LookupParentVtable(uint32_t ownHash) {
    for (const auto& e : g_parentVtables) {
        if (e.ownHash == ownHash) return &e;
    }
    return nullptr;
}

// A copy of the parent's vtable with slot 5 (get ClassDescriptor; WorldContentElement's sub_9108F0
// returns off_EAD418 = descriptor 0xEB55F8) returning our own descriptor. With the parent's identity
// the element deserializes as a WorldContentElement (3 fields instead of 10) and the enclosing
// ContentPackage desyncs.
static uintptr_t g_wce2Descriptor = 0;

// __thiscall, no arguments, the shape of sub_9108F0 (`mov eax, <desc>; retn`)
__declspec(naked) void GetWce2Descriptor() {
    __asm {
        mov eax, [g_wce2Descriptor]
        ret
    }
}

static const int VTABLE_COPY_SLOTS = 32;
static void* g_wce2Vtable[VTABLE_COPY_SLOTS];
static bool g_wce2VtableInit = false;

// The DLC ContentPackage's WorldDisplayName list, kept by the WorldContentElement2 deserializer:
// n x {u32 language (1 English, 2 French, 3 Spanish, 5 German, 8 Italian, ...), WString}. Same
// enum as currentLanguage() (sub_51F1F0).
static uint8_t* g_dlcDisplayNames = nullptr;
static uint32_t g_dlcDisplayNameCount = 0;

// our copy of the names, taken off the stream as read ([u32 char count][UTF-16]); the package is
// usually read without an arena, so the engine keeps nothing to point at
static wchar_t  g_dlcNameText[16][65];
static uint32_t g_dlcNameLang[16];
static int      g_dlcNameN = 0;
static void CaptureDisplayName(uint32_t lang, void* stream);   // defined after CursorOf

// a WorldDisplayName's WString slot: the characters, or a string object pointing at them
static const wchar_t* PlausibleWText(const void* v) {
    const void* cand[2] = { v, nullptr };
    __try { if (v && !IsBadReadPtr(v, 4)) cand[1] = *reinterpret_cast<const void* const*>(v); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    for (const void* c : cand) {
        const wchar_t* t = reinterpret_cast<const wchar_t*>(c);
        __try {
            if (!t || IsBadReadPtr(t, 130) || !t[0]) continue;
            int len = 0; bool ok = true;
            while (len < 65 && t[len]) { if (t[len] < 0x20) { ok = false; break; } ++len; }
            if (ok && len > 0 && len <= 64) return t;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return nullptr;
}

// the Epilogue's display name in the current language (English, then "Epilogue" as fallbacks)
static const wchar_t* DlcDisplayName() {
    static const wchar_t* cached = nullptr; static int cachedLang = -2, cachedN = -1;
    int lang = -1;
    __try { lang = reinterpret_cast<int (__cdecl*)()>(EXE(0x0051F1F0))(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (cached && lang == cachedLang && g_dlcNameN == cachedN) return cached;
    const wchar_t* pick = nullptr; const wchar_t* eng = nullptr;
    for (int k = 0; k < g_dlcNameN; ++k) {
        if (static_cast<int>(g_dlcNameLang[k]) == lang) pick = g_dlcNameText[k];
        if (g_dlcNameLang[k] == 1) eng = g_dlcNameText[k];
    }
    if (!pick && !eng) __try {
        for (uint32_t k = 0; g_dlcDisplayNames && k < g_dlcDisplayNameCount && k < 64; ++k) {
            uint32_t l = *reinterpret_cast<uint32_t*>(g_dlcDisplayNames + k * 8);
            const wchar_t* t = PlausibleWText(*reinterpret_cast<const void**>(g_dlcDisplayNames + k * 8 + 4));
            if (!t) continue;
            if (static_cast<int>(l) == lang) pick = t;
            if (l == 1) eng = t;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { pick = eng = nullptr; }
    static bool dumped = false;
    if (!pick && !eng && !dumped && g_dlcDisplayNames) {       // show what the slots really hold
        dumped = true;
        __try {
            for (uint32_t k = 0; k < g_dlcDisplayNameCount && k < 8; ++k) {
                const uint32_t* e = reinterpret_cast<const uint32_t*>(g_dlcDisplayNames + k * 8);
                const uint32_t* v = reinterpret_cast<const uint32_t*>(e[1]);
                if (v && !IsBadReadPtr(v, 16))
                    Log("[dlc] display name slot %u: lang=%u val=%08x -> %08x %08x %08x %08x", k, e[0], e[1], v[0], v[1], v[2], v[3]);
                else
                    Log("[dlc] display name slot %u: lang=%u val=%08x (unreadable)", k, e[0], e[1]);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    const wchar_t* r = pick ? pick : eng ? eng : L"Epilogue";
    if (r != cached) Log("[dlc] Epilogue display name for language %d: \"%S\" (%s, %d captured)", lang, r,
                         pick ? "DLC WorldDisplayName" : eng ? "English fallback" : "built-in fallback", g_dlcNameN);
    cached = r; cachedLang = lang; cachedN = g_dlcNameN;
    return r;
}

// WorldContentElement2::Deserialize (slot 2), ported from PS3 FUN_00dc8ba0. The copied parent
// vtable's slot 2 is WorldContentElement::Deserialize (sub_935500: parent, one ref into +0x0C, one
// u32 into +0x10), which leaves the subclass fields unread and desyncs the ContentPackage.
//
// PS3 FUN_00dc8ba0 (PC offset = PS3 offset - 4 for subclass fields):
//     parent deserialize
//     scope wrapper (profiler/allocator push-pop, no stream bytes)
//     +0x18 Enum u32 | +0x1C WString | +0x38 array of WorldDisplayName | +0x20 String
//     +0x40 Bool u8  | +0x24/+0x28/+0x2C refs
// Stream order = our FieldDesc order; the two fl=0x80 fields are not serialized.
// Primitives are __thiscall with ecx = stream (cursor +0x10, end +0x14); their typeInfo / typeHash
// parameters are unused (sub_40C020 / sub_4464B0), so 0 is passed.
static const uintptr_t ADDR_SUB_935500 = EXE(0x00935500);   // WorldContentElement::Deserialize (parent)
static const uintptr_t ADDR_SUB_40C020 = EXE(0x0040C020);   // read N x u32
static const uintptr_t ADDR_SUB_40C070 = EXE(0x0040C070);   // read N x u32 (count/length)
static const uintptr_t ADDR_SUB_40CF60 = EXE(0x0040CF60);   // read N x u8
static const uintptr_t ADDR_SUB_4F9FF0 = EXE(0x004F9FF0);   // read String  (len, then len+1 bytes)
static const uintptr_t ADDR_SUB_4FA040 = EXE(0x004FA040);   // read WString (len, then len+1 wide)
static const uintptr_t ADDR_SUB_4464B0 = EXE(0x004464B0);   // read a typed reference (plain)
static const uintptr_t ADDR_SUB_517890 = EXE(0x00517890);   // read a typed reference AND request it
static const uintptr_t ADDR_SUB_4E9D70 = EXE(0x004E9D70);   // engine alloc(align, size)
static const uintptr_t ADDR_SUB_513B60 = EXE(0x00513B60);   // make default ref object (A)
static const uintptr_t ADDR_SUB_513BC0 = EXE(0x00513BC0);   // make default ref object (B)
static const uintptr_t ADDR_DWORD_E483B0 = EXE(0x00E483B0); // the ref-object manager singleton
static const uintptr_t ADDR_SUB_403030 = EXE(0x00403030);   // DArray setup
static const uintptr_t ADDR_SUB_4F0950 = EXE(0x004F0950);   // read raw block: (buf, itemSize, itemCount, n)

typedef void (__thiscall* ParentDeserFn)(void* obj, void* stream);
typedef void (__thiscall* ReadNFn)(void* stream, void* dest, void* ti, int count);   // retn 0Ch
typedef void (__thiscall* ReadCountFn)(void* stream, void* dest, int count);         // retn 8
typedef void* (__thiscall* MakeObjFn)(void* mgr, int id, int a3);      // ecx = dword_E483B0
typedef void* (__thiscall* ArenaAllocFn)(void* arena, char align, int size);  // ecx = *(stream+4)
typedef void  (__thiscall* SetDArrayFn)(void* darray, void* buf, int z, int count,
                                        int a, int b, int c, int d);
typedef void  (__thiscall* ReadBlockFn)(void* stream, void* buf, int itemSize,
                                        int itemCount, int numElements);

// Consume a WString without storing it. The real reader (sub_4FA040) allocates into `dest`
// (sub_4F8240, ecx = dest), so it needs a real string field; here the length is read and (len+1)
// wide units are pulled through the stream's block reader (refill sub_4F08F0).
static void SkipWString(void* stream) {
    uint32_t len = 0;
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &len, 1);
    if (!len || len > 0x10000) return;
    static uint8_t scratch[1024];
    uint32_t units = len + 1;
    while (units) {
        uint32_t take = (units > 512) ? 512 : units;
        reinterpret_cast<ReadBlockFn>(ADDR_SUB_4F0950)(stream, scratch, 2,
                                                       static_cast<int>(take), 1);
        units -= take;
    }
}
typedef void (__thiscall* ReadStrFn)(void* stream, void* dest, void* ti);
static const uintptr_t ADDR_DUELPACK_DESER   = EXE(0x0083B550);  // DuelPack::Deserialize (vtable slot 2)
static const uintptr_t ADDR_DUELPACK_CTOR    = EXE(0x00810BD0);  // DuelPack ctor, __thiscall(this@ecx)
static const uintptr_t ADDR_DUELACTION_DESER = EXE(0x0083B3B0);  // DuelAction::Deserialize

// faulting instruction and address (__except's filter only gets the code)
static uintptr_t g_faultAt = 0, g_faultAddr = 0, g_faultKind = 0;
static int FaultFilter(EXCEPTION_POINTERS* ep) {
    g_faultAt   = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    g_faultKind = ep->ExceptionRecord->NumberParameters > 0 ? ep->ExceptionRecord->ExceptionInformation[0] : 0;
    g_faultAddr = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    return EXCEPTION_EXECUTE_HANDLER;
}

typedef void (__thiscall* DeserFn)(void* obj, void* stream);
typedef void* (__thiscall* CtorThisFn)(void* obj);
typedef void* (__cdecl* CtorCdeclFn)(void* obj, int a2, int a3);

// retail constructors to run over a DLC subclass's object before deserializing it
struct DlcParentCtor { uint32_t ownHash; uintptr_t ctor; bool thisCall; };
static const uintptr_t kExe9A4820 = EXE(0x009A4820);
static const uintptr_t kExeD6BD30 = EXE(0x00D6BD30);
static void __declspec(naked) FXPopTargetEntityOperatorCtor() {
    __asm {
        push ecx
        mov eax, kExe9A4820
        call eax
        pop ecx
        mov eax, kExeD6BD30
        mov dword ptr [ecx], eax
        mov dword ptr [ecx + 0x20], 0
        mov eax, ecx
        retn
    }
}
// DuelPackAddon::Clone, ported from PS3 sub_5B1758 (its slot 5; PC slot 4 is DuelPack::Clone
// sub_811050, PS3 sub_5B06B0). DuelPackAddon is 2800 bytes (DuelPack 1836) with ChargeAction@1836,
// ShapeShift@2624, StruggleAtt@2740, StruggleDef@2760 and DifficultySettings (5 floats)@2780; the
// inherited clone would return a 1836-byte DuelPack.
//     if (!dst) { alloc 2800; ctor; }
//     sub_5B06B0(this, dst)                 -> DuelPack::Clone fills 0..1836
//     copy +2780..+2800 (DifficultySettings)
//     sub_5AC410(dst+1836, src+1836)        -> ChargeAction   (19 embedded DuelActions + scalars)
//     sub_5AC2D8(dst+2624, src+2624)        -> ShapeShift     (3 embedded DuelActions + a float)
//     deep-copy the two Struggle arrays element-wise
// Embedded DuelActions clone through their own vptr slot 4
// (`(*(*(this+off) + 16))(this+off, dst+off, ctx)`), as sub_811050 does; each vptr is range-checked.
// Gap: the DArrays in the addon region (QuickStepTime@+688, QuickStepTimeWeak@+712, Attacks@+764,
// the Struggle arrays) are left empty, not deep-copied (a shallow copy would double-free); counts
// are logged.
static const uintptr_t ADDR_DUELPACK_CLONE = EXE(0x00811050);   // DuelPack::Clone (vtable slot 4)
static const uintptr_t ADDR_SUB_522AC0     = EXE(0x00522AC0);   // alloc-tag helper, NOT an allocator
static void* g_duelPackAddonVtable = nullptr;              // set when the class registers

typedef void* (__thiscall* DuelPackCloneFn)(void* self, void* dst, int ctx);
typedef void* (__thiscall* DuelPackCtorFn)(void* self);
typedef int   (__cdecl*    AllocTagFn)(int size, int align, void* heap);

// embedded DuelAction offsets within each sub-object
static const uint32_t kChargeDuelActions[] = {
      4,  40,  76, 112, 148, 184, 220, 256, 292, 328,
    364, 400, 436, 472, 508, 544, 580, 616, 652
};
static const uint32_t kShapeShiftDuelActions[] = { 4, 40, 76 };

static void CloneEmbedded(uint8_t* src, uint8_t* dst, uint32_t off, int ctx, const char* what) {
    uint8_t* sf = src + off;
    if (IsBadReadPtr(sf, 4)) return;
    uint32_t vt = *reinterpret_cast<uint32_t*>(sf);
    // a constructed object's vptr points into the exe's vtable region
    if (vt < 0x00C00000u || vt > 0x00F50000u || IsBadReadPtr(reinterpret_cast<void*>(vt + 16), 4)) {
        static int gripe = 0;
        if (gripe++ < 8)
            Log("[duel] clone: %s +%u has no usable vptr (%08x) -- left at ctor default",
                what, off, vt);
        return;
    }
    uint32_t fn = *reinterpret_cast<uint32_t*>(vt + 16);          // slot 4 == Clone
    __try {
        reinterpret_cast<DuelPackCloneFn>(fn)(sf, dst + off, ctx);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[duel] clone: %s +%u FAULTED (code %08X)", what, off, GetExceptionCode());
    }
}

extern "C" void* __fastcall DuelPackAddonClone(void* self, void* /*edx*/, void* dst, int ctx) {
    uint8_t* src = reinterpret_cast<uint8_t*>(self);
    static int n = 0;
    bool trace = (n++ < 8);

    if (!dst) {
        // sub_811050's allocation, 2800 bytes. sub_522AC0 only builds the tag; the allocator is the
        // dword_F95598 vtable call.
        __try {
            int tag = reinterpret_cast<AllocTagFn>(ADDR_SUB_522AC0)(
                          2800, 4, *reinterpret_cast<void**>(EXE(0x00F37420)));
            void** mgr = *reinterpret_cast<void***>(EXE(0x00F95598));
            typedef void* (__thiscall* EngAllocFn)(void*, int, int, int, int, int, int, int, int);
            EngAllocFn alloc = reinterpret_cast<EngAllocFn>((*reinterpret_cast<void***>(mgr))[1]);
            void* mem = alloc(mgr, 2, 2800, tag, 0, 0, 0, 0, 0);
            if (mem) {
                dst = reinterpret_cast<DuelPackCtorFn>(ADDR_DUELPACK_CTOR)(mem);
                if (dst && g_duelPackAddonVtable)
                    *reinterpret_cast<void**>(dst) = g_duelPackAddonVtable;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[duel] clone: allocation of 2800 bytes FAULTED (code %08X)", GetExceptionCode());
            dst = nullptr;
        }
        if (!dst) {
            Log("[duel] clone: could not allocate a DuelPackAddon -- falling back to the base "
                "clone, addon fields WILL be lost");
            return reinterpret_cast<DuelPackCloneFn>(ADDR_DUELPACK_CLONE)(self, nullptr, ctx);
        }
    }

    // 1) base DuelPack fields, by the engine's deep clone
    __try { reinterpret_cast<DuelPackCloneFn>(ADDR_DUELPACK_CLONE)(self, dst, ctx); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[duel] clone: base DuelPack::Clone FAULTED (code %08X)", GetExceptionCode());
        return dst;
    }

    uint8_t* d = reinterpret_cast<uint8_t*>(dst);
    if (IsBadReadPtr(src, 2800) || IsBadWritePtr(d, 2800)) return dst;

    // 2) DifficultySettings: five floats
    memcpy(d + 2780, src + 2780, 20);

    // 3) ChargeAction @1836: scalars, then the 19 embedded DuelActions
    memcpy(d + 1836 + 736, src + 1836 + 736, 28);            // 7 floats
    for (int i = 0; i < static_cast<int>(_countof(kChargeDuelActions)); ++i)
        CloneEmbedded(src + 1836, d + 1836, kChargeDuelActions[i], ctx, "ChargeAction");

    // 4) ShapeShift @2624: 3 embedded DuelActions + TimeToWaitBeforeLoading
    for (int i = 0; i < static_cast<int>(_countof(kShapeShiftDuelActions)); ++i)
        CloneEmbedded(src + 2624, d + 2624, kShapeShiftDuelActions[i], ctx, "ShapeShift");
    memcpy(d + 2624 + 112, src + 2624 + 112, 4);

    if (trace) {
        uint32_t qs  = *reinterpret_cast<uint32_t*>(src + 1836 + 692) & 0x3FFF;
        uint32_t qsw = *reinterpret_cast<uint32_t*>(src + 1836 + 716) & 0x3FFF;
        uint32_t atk = *reinterpret_cast<uint32_t*>(src + 1836 + 768) & 0x3FFF;
        uint32_t sa  = *reinterpret_cast<uint32_t*>(src + 2744) & 0x3FFF;
        uint32_t sd  = *reinterpret_cast<uint32_t*>(src + 2764) & 0x3FFF;
        Log("[duel] DuelPackAddon::Clone src=%p -> dst=%p (2800 bytes, base+addon copied); "
            "arrays left empty: QuickStep=%u QuickStepWeak=%u Attacks=%u StruggleAtt=%u "
            "StruggleDef=%u", src, dst, qs, qsw, atk, sa, sd);
    }
    return dst;
}

static const DlcParentCtor kDlcParentCtors[] = {
    { 0x44E9940Bu, EXE(0x00810BD0), true  },   // DuelPackAddon             -> DuelPack::DuelPack
    { 0x66EEAEBEu, EXE(0x00864170), false },   // EnableGraphRuleExecution2 -> EnableGraphRuleExecution
    { 0xB0625D9Au, EXE(0x008C0750), false },   // PlayVocalizationExecution2 -> PlayVocalizationExecution
    { 0xE815C799u, reinterpret_cast<uintptr_t>(&FXPopTargetEntityOperatorCtor), true }, // FXPopTargetEntityOperator2
    { 0x1C5CBF4Du, EXE(0x0086B530), true  },   // DLCGameStageEvent          -> Event::Event
    { 0x6EBFA1A5u, EXE(0x0086B530), true  },   // DLCFrescoEvent             -> Event::Event
    { 0x8FED6C70u, EXE(0x008615B0), true  },   // DLCFrescoEventSeed         -> SenderOverrideBroadcastingEventSeed
    { 0x41C63BE2u, EXE(0x008615B0), true  },   // DLCGameStageEventSeed      -> SenderOverrideBroadcastingEventSeed
    { 0xD01A78EFu, EXE(0x0086B940), true  },   // EnemySpawnEvent            -> EntityEvent::EntityEvent
    { 0x06B50CB1u, EXE(0x008410F0), true  },   // EnemySpawnEventSeed        -> EventSeed::EventSeed
    { 0xF61CDF0Bu, EXE(0x006B1010), true  },   // MagicPlateEnergizeComponentParams -> MagicPlateReboundComponentParams
};

typedef void (__thiscall* ReadRefFn)(void* stream, uint32_t typeHash, void* dest, void* ti);

static int g_wce2DeserCount = 0;

static void* CursorOf(void* stream) {
    if (!stream || IsBadReadPtr(stream, 0x18)) return nullptr;
    return *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(stream) + 0x10);
}

static void CaptureDisplayName(uint32_t lang, void* stream) {
    __try {
        const uint8_t* cur = reinterpret_cast<const uint8_t*>(CursorOf(stream));
        if (!cur || IsBadReadPtr(cur, 4)) return;
        uint32_t n = *reinterpret_cast<const uint32_t*>(cur);
        if (n == 0 || n > 64 || IsBadReadPtr(cur + 4, n * 2)) return;
        const wchar_t* src = reinterpret_cast<const wchar_t*>(cur + 4);
        int slot = -1;
        for (int k = 0; k < g_dlcNameN; ++k) if (g_dlcNameLang[k] == lang) slot = k;   // re-read: refresh
        if (slot < 0) { if (g_dlcNameN >= 16) return; slot = g_dlcNameN++; }
        uint32_t len = 0;
        for (; len < n && src[len]; ++len) g_dlcNameText[slot][len] = src[len];
        g_dlcNameText[slot][len] = 0; g_dlcNameLang[slot] = lang;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

extern "C" void __fastcall Wce2Deserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_wce2DeserCount < 2);
    if (trace) ++g_wce2DeserCount;

    // each step guarded: a fault stops reading instead of taking the process down
    #define WCE2_STEP(label, expr)                                                            \
        if (ok) { if (trace) Log("[dlc] WCE2 step: %s (cursor=%p)", label, CursorOf(stream));  \
                  __try { expr; }                                                             \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                      \
                      ok = false;                                                             \
                      Log("[dlc] WCE2 FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    bool ok = true;
    WCE2_STEP("parent",   reinterpret_cast<ParentDeserFn>(ADDR_SUB_935500)(obj, stream));
    WCE2_STEP("+18 enum", reinterpret_cast<ReadNFn>(ADDR_SUB_40C020)(stream, o + 0x18, nullptr, 1));
    WCE2_STEP("+1C wstr", reinterpret_cast<ReadStrFn>(ADDR_SUB_4FA040)(stream, o + 0x1C, nullptr));

    uint32_t n = 0;
    // Diagnostic: raw stream around the array before consuming it
    if (ok && trace) {
        uint8_t* c = reinterpret_cast<uint8_t*>(CursorOf(stream));
        if (c && !IsBadReadPtr(c, 160)) {
            for (int r = 0; r < 160; r += 16) {
                char line[128]; int q = 0;
                for (int b = 0; b < 16; ++b) q += sprintf(line + q, "%02x ", c[r + b]);
                for (int b = 0; b < 16; ++b) {
                    char ch = static_cast<char>(c[r + b]);
                    line[q++] = (ch >= 32 && ch < 127) ? ch : '.';
                }
                line[q] = 0;
                Log("[dlc] WCE2 raw +%03x: %s", r, line);
            }
        }
    }
    WCE2_STEP("arr count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n && n < 4096) {
        // sub_4E9D70 is a bump allocator on the arena in ecx; ContentPackage's deserializer takes it from
        // *(stream+4), after checking it
        void* arena = (stream && !IsBadReadPtr(stream, 8))
                    ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(stream) + 4) : nullptr;
        uint8_t* buf = nullptr;
        if (arena) {
            WCE2_STEP("arr alloc", buf = reinterpret_cast<uint8_t*>(
                reinterpret_cast<ArenaAllocFn>(ADDR_SUB_4E9D70)(arena, 4, static_cast<int>(n * 8))));
        } else {
            Log("[dlc] WCE2: no arena at *(stream+4) -- consuming display names without storing");
        }
        if (ok && !buf) {
            // no storage, but the bytes must still be consumed
            for (uint32_t k = 0; ok && k < n; ++k) {
                // Each element carries the nested-object prefix [u32 uid][u32 typehash][fields]:
                //     08000000 | f177371b a3e385f1 | 01000000 | 08000000 "E.p.i.l.o.g.u.e."
                //      count      uid      0xF185E3A3  Enum       WString
                // (0xF185E3A3 = WorldDisplayName)
                uint32_t hdr2[2] = { 0, 0 };
                uint32_t scratch = 0;
                WCE2_STEP("skip elem hdr",
                    reinterpret_cast<ReadNFn>(ADDR_SUB_40C020)(stream, hdr2, nullptr, 2));
                WCE2_STEP("skip elem enum",
                    reinterpret_cast<ReadNFn>(ADDR_SUB_40C020)(stream, &scratch, nullptr, 1));
                if (ok) CaptureDisplayName(scratch, stream);
                WCE2_STEP("skip elem wstr", SkipWString(stream));
            }
        }
        if (ok && buf) {
            memset(buf, 0, n * 8);
            for (uint32_t k = 0; ok && k < n; ++k) {
                // same [uid][typehash] prefix; the stored object is {Enum, WString} = 8 bytes
                uint32_t elemHdr[2] = { 0, 0 };
                WCE2_STEP("arr elem hdr",
                    reinterpret_cast<ReadNFn>(ADDR_SUB_40C020)(stream, elemHdr, nullptr, 2));
                WCE2_STEP("arr elem enum",
                    reinterpret_cast<ReadNFn>(ADDR_SUB_40C020)(stream, buf + k * 8, nullptr, 1));
                if (ok) CaptureDisplayName(*reinterpret_cast<uint32_t*>(buf + k * 8), stream);
                WCE2_STEP("arr elem wstr",
                    reinterpret_cast<ReadStrFn>(ADDR_SUB_4FA040)(stream, buf + k * 8 + 4, nullptr));
            }
            if (ok) {
                // Let the engine pack the DArray header, as ContentPackage does:
                //     lea ecx,[esi+18h]; push 1,1,1,1, count, 0, buf; call sub_403030
                // The localized display names, 8 bytes each {language, WString}; the main-menu row label reads them.
                g_dlcDisplayNames = buf; g_dlcDisplayNameCount = n;
                __try {
                    reinterpret_cast<SetDArrayFn>(ADDR_SUB_403030)(
                        o + 0x38, buf, 0, static_cast<int>(n), 1, 1, 1, 1);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    Log("[dlc] WCE2: DArray setup threw"); ok = false;
                }
            }
        }
    }

    // peek the length first: sub_4F9FF0 writes into the 1-byte byte_D29D7C if sub_4F81B0 fails to
    // allocate, so a desynced length would smash memory
    if (ok) {
        void* cur = CursorOf(stream);
        uint32_t peek = (cur && !IsBadReadPtr(cur, 4)) ? *reinterpret_cast<uint32_t*>(cur) : 0xDEADBEEF;
        Log("[dlc] WCE2: +20 str length peek = %u (0x%08x), field currently %08x",
            peek, peek, *reinterpret_cast<uint32_t*>(o + 0x20));
    }
    WCE2_STEP("+20 str",  reinterpret_cast<ReadStrFn>(ADDR_SUB_4F9FF0)(stream, o + 0x20, nullptr));
    WCE2_STEP("+40 bool", reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 0x40, nullptr, 1));
    WCE2_STEP("+24 ref",  reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, 0x7C00F6AFu, o + 0x24, nullptr));
    WCE2_STEP("+28 ref",  reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, 0xEFBB8B74u, o + 0x28, nullptr));
    WCE2_STEP("+2C ref",  reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, 0x1FE50BE1u, o + 0x2C, nullptr));
    #undef WCE2_STEP

    if (trace) {
        Log("[dlc] WCE2 done ok=%d displayNames=%u", ok ? 1 : 0, n);
        Log("[dlc]   +18=%08x +1C=%08x +20=%08x +24=%08x +28=%08x +2C=%08x +38=%08x +3C=%08x +40=%02x",
            *reinterpret_cast<uint32_t*>(o + 0x18), *reinterpret_cast<uint32_t*>(o + 0x1C),
            *reinterpret_cast<uint32_t*>(o + 0x20), *reinterpret_cast<uint32_t*>(o + 0x24),
            *reinterpret_cast<uint32_t*>(o + 0x28), *reinterpret_cast<uint32_t*>(o + 0x2C),
            *reinterpret_cast<uint32_t*>(o + 0x38), *reinterpret_cast<uint32_t*>(o + 0x3C),
            o[0x40]);
    }
}

static void* BuildWce2Vtable(uintptr_t parentVtable) {
    if (!g_wce2VtableInit) {
        memcpy(g_wce2Vtable, reinterpret_cast<void*>(parentVtable), sizeof(g_wce2Vtable));
        g_wce2Vtable[5] = reinterpret_cast<void*>(&GetWce2Descriptor);   // slot 5 = +0x14
        g_wce2Vtable[2] = reinterpret_cast<void*>(&Wce2Deserialize);     // slot 2 = Deserialize
        g_wce2VtableInit = true;
        Log("[dlc]   built WorldContentElement2 vtable (copy of %08x, slot5 -> our descriptor %08x)",
            parentVtable, g_wce2Descriptor);
    }
    return g_wce2Vtable;
}

static void* g_placeholderVtable[16];
static bool g_placeholderVtableInit = false;

static void EnsurePlaceholderVtable() {
    if (g_placeholderVtableInit) return;
    for (auto& slot : g_placeholderVtable) slot = reinterpret_cast<void*>(&VtableNoOpStub);
    g_placeholderVtableInit = true;
}

// The engine's allocation entry: slot 1 of the object behind dword_F95598, called as Engine::Init
// (0x53E223) and sub_52B430 (0x52B466) do. Kinds 1 and 2 allocate (frees go through +20). Eight
// stack arguments: the chain ends in `retn 0x20`.
typedef void*(__thiscall* QAllocFn)(void* self, uint32_t kind, uint32_t size, void* tag,
                                    uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

// sub_522AC0(size, align, tag) selects the pool; its result is the allocation's 3rd argument
// (ContentPackage's ctor at 0x503D98: `sub_522AC0(0x48, 8, dword_F37420)`, then the slot-1 call)
typedef void* (__cdecl* PoolSelectFn)(uint32_t size, uint32_t align, void* tag);

// dword_F95598 is two derefs from the manager (WorldContentElement's ctor at 0x93B70E):
//     mov ecx, dword_F95598   ; value at 0xF95598, itself a pointer
//     mov ecx, [ecx]          ; the manager object = this
//     mov edx, [ecx]          ; its vtable
static void* EngineAlloc(uint32_t size) {
    void** slot = *reinterpret_cast<void***>(ADDR_DWORD_F95598);
    if (!slot || IsBadReadPtr(slot, 4)) { Log("[dlc]   EngineAlloc: F95598 empty"); return nullptr; }
    void* self = *slot;
    if (!self || IsBadReadPtr(self, 4)) { Log("[dlc]   EngineAlloc: manager unavailable"); return nullptr; }
    void** vt = *reinterpret_cast<void***>(self);
    if (!vt || IsBadReadPtr(vt, 8)) { Log("[dlc]   EngineAlloc: vtable unavailable"); return nullptr; }
    QAllocFn fn = reinterpret_cast<QAllocFn>(vt[1]);
    if (!fn) { Log("[dlc]   EngineAlloc: slot1 null"); return nullptr; }
    void* tag = *reinterpret_cast<void**>(ADDR_DWORD_F37420);
    void* allocator = reinterpret_cast<PoolSelectFn>(ADDR_SUB_522AC0_DO_NOT_CALL)(size, 8, tag);
    void* mem = fn(self, 2, size, allocator, 0, 0, 0, 0, 0);
    if (!mem) Log("[dlc]   EngineAlloc: slot1 returned 0 (size=%u tag=%p allocator=%p)", size, tag, allocator);
    return mem;
}

static bool IsExeCode(uintptr_t v);   // defined with the ContentPackage ctor hook below

static void* LookupClassVtable(uint32_t ownHash);   // defined with the descriptor table

// uid -> object registration, which retail constructors do. ClassDescriptor+0x68 is
// create(uid, existing): retail sub_9B35E0 (FXTargetEntity) calls the in-place ctor
// sub_9AA790(obj, F0E864, uid), which starts with `if (uid) sub_53D1B0(obj, uid, classHash, 0)`
// (X360 sub_826FCB58 -> sub_826E82E8 is the same; ~3860 retail ctors do this). It fills the uid map
// sub_534F20 reads, which the ref reader sub_517640 resolves through (sub_4FFA50). Without it no DLC
// object can be the target of a by-uid reference. DLC_NO_UID_REGISTER disables it.
//
// Constructor-side field seeding from the engine's descriptors. Retail ctors pre-fill reference
// slots and build embedded structs; the save walk (sub_53DC10 -> sub_536AC0 -> sub_5259C0)
// dereferences every handle field. Rules:
//   kind 18 single field  -> sub_513B60(E483B0, 0, 0)   (TutorialMenuInfo ctor sub_7ADC90 +0;
//                                                        PS3 DLCGraphAddon ctor +12; WCE2 +24..+2C)
//   kind 28 single field  -> sub_513BC0(E483B0, 0, 0)   (PS3 DLCGraphAddon ctor +8; WCE2 +30/+34)
//   kind 22 embedded      -> the embedded class's create(0, ptr) = its in-place ctor
//                            (TutorialMenuInfo: sub_7B4EF0 -> sub_7ADC90), or a recursive seed
//                            for an embedded DLC class
//   kind 23 fixed array of kind-22 elements -> the same per element
// Kind 19 (embedded polymorphic DuelActions) is left to the deserializers. Only zero slots are
// touched. DLC_NO_FIELD_SEED disables it.
static bool g_dlcFieldSeed = true;
static uint32_t* EngineDescForHash(uint32_t hash) {
    // sub_505E10 is __thiscall: `add ecx, 8` -> the class table dword_E48388, so ecx = 0xE48380
    return reinterpret_cast<uint32_t* (__thiscall*)(uintptr_t, uint32_t)>(EXE(0x00505E10))(EXE(0x00E48380), hash);
}
static bool IsZeroBlock(const uint8_t* p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) if (p[i]) return false;
    return true;
}
static void SeedObjectFields(uint8_t* obj, uint32_t* desc, int depth);
static void SeedEmbedded(uint8_t* at, uint32_t typeHash, int depth) {
    uint32_t* fdesc = EngineDescForHash(typeHash);
    if (!fdesc || IsBadReadPtr(fdesc, 0x6C)) return;
    const uint32_t size = fdesc[0x2C / 4];
    if (!size || size > 0x4000 || IsBadReadPtr(at, size) || !IsZeroBlock(at, size)) return;
    const uintptr_t create = fdesc[0x68 / 4];
    if (create >= 0x00401000u && create < 0x00D25000u) {
        // retail class: create with an existing pointer runs the in-place ctor, uid 0
        reinterpret_cast<void* (__cdecl*)(int, int)>(create)(0, static_cast<int>(reinterpret_cast<uintptr_t>(at)));
    } else {
        SeedObjectFields(at, fdesc, depth + 1);   // DLC class: our create would not initialise it
    }
}
static void SeedObjectFields(uint8_t* obj, uint32_t* desc, int depth) {
    void* mgr = reinterpret_cast<void*>(ADDR_DWORD_E483B0);
    for (int hop = 0; desc && hop < 8 && depth < 6; ++hop) {
        if (IsBadReadPtr(desc, 0x6C)) return;
        // stop at the first retail ancestor: its fields belong to the retail ctor we run
        const uintptr_t create = desc[0x68 / 4];
        if (hop > 0 && create >= 0x00401000u && create < 0x00D25000u) return;
        const uint32_t* fields = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(desc[0]));
        const uint32_t  count  = desc[1] & 0x3FFF;
        for (uint32_t i = 0; fields && i < count && i < 256; ++i) {
            const uint32_t* f = fields + 8 * i;
            const uint32_t tr = f[3], w4 = f[4];
            if (w4 & 0x20000u) continue;                       // indirect storage: not ours to seed
            const uint32_t kind = (tr >> 16) & 0x3F, ekind = (tr >> 23) & 0x3F, off = w4 >> 18;
            // Never +0 (vptr) or +4: on PC +4 is the packed object-registry word (sub_5137B0:
            // `idx = (*(obj+4) & 0xE3FFFFFF) - 1`). Object-rooted console-layout classes keep a field there
            // (EnergizeObject's Entity handle), which its deserializer seeds and fills itself.
            if (off < 8) continue;
            uint8_t* at = obj + off;
            if (kind == 18 || kind == 28) {
                if (IsBadReadPtr(at, 4) || *reinterpret_cast<uint32_t*>(at)) continue;
                *reinterpret_cast<void**>(at) = reinterpret_cast<MakeObjFn>(
                    kind == 18 ? ADDR_SUB_513B60 : ADDR_SUB_513BC0)(mgr, 0, 0);
            } else if (kind == 22) {
                SeedEmbedded(at, f[2], depth);
            } else if (kind == 23 && ekind == 22) {
                uint32_t* edesc = EngineDescForHash(f[2]);
                if (!edesc || IsBadReadPtr(edesc, 0x30)) continue;
                const uint32_t esize = edesc[0x2C / 4], n = tr & 0x7FFF;
                for (uint32_t e = 0; esize && e < n && e < 64; ++e) SeedEmbedded(at + e * esize, f[2], depth);
            }
        }
        desc = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(desc[64 / 4]));   // parent (sub_509FD0)
    }
}
static LONG UidLockDepthMine();
static void UidLockRestore(LONG want, const char* where, uint32_t tag);
static void DlcSeedFields(void* obj, uint32_t ownHash) {
    if (!g_dlcFieldSeed || !obj) return;
    const LONG entry = UidLockDepthMine();
    __try {
        if (uint32_t* d = EngineDescForHash(ownHash)) SeedObjectFields(reinterpret_cast<uint8_t*>(obj), d, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 8) Log("[dlc]   field seed threw (code %08X) obj=%p hash=%08X", GetExceptionCode(), obj, ownHash);
    }
    UidLockRestore(entry, "DlcSeedFields", ownHash);
}

static bool g_dlcUidRegister = true;

// uid-map lock balance guard. The loader thread once kept the uid-map lock (CRITICAL_SECTION
// *0xF3762C) after its job, and a release (sub_50E2E0 -> sub_536A40 -> sub_534FE0) blocked on it
// forever. Every function here that can reach the uid map records the depth it was entered with and
// gives back anything above it on exit, logging itself; the loader's per-bundle call is checked the
// same way (LoaderBundleDone). DLC_NO_UID_LOCK_GUARD: log only.
static bool g_uidLockGuardRelease = true;
static LONG UidLockDepthMine() {
    CRITICAL_SECTION* cs = *reinterpret_cast<CRITICAL_SECTION**>(EXE(0x00F3762C));
    if (!cs) return 0;
    if (static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) != GetCurrentThreadId()) return 0;
    return cs->RecursionCount;
}
static void UidLockRestore(LONG want, const char* where, uint32_t tag) {
    LONG have = UidLockDepthMine();
    if (have <= want) return;
    static int logs = 0;
    if (logs < 40) {
        ++logs;
        Log("[uid] LOCK LEAK in %s (tag %08X): uid-map lock depth %ld -> %ld on thread %lu%s",
            where, tag, want, have, GetCurrentThreadId(),
            g_uidLockGuardRelease ? " -- released back" : " -- NOT released (DLC_NO_UID_LOCK_GUARD)");
    }
    if (!g_uidLockGuardRelease) return;
    CRITICAL_SECTION* cs = *reinterpret_cast<CRITICAL_SECTION**>(EXE(0x00F3762C));
    for (int guard = 0; guard < 256 && UidLockDepthMine() > want; ++guard) LeaveCriticalSection(cs);
}
// sub_53D1B0 holds the uid-map lock (entered via sub_ACDB70, nested twice). After a fault: give
// the lock back to our recorded depth, log where, and stop registering that class.
static uint32_t g_uidFaultAt = 0, g_uidFaultAddr = 0;
static int UidFaultFilter(EXCEPTION_POINTERS* ep) {
    g_uidFaultAt   = reinterpret_cast<uint32_t>(ep->ExceptionRecord->ExceptionAddress);
    g_uidFaultAddr = ep->ExceptionRecord->NumberParameters > 1
                   ? static_cast<uint32_t>(ep->ExceptionRecord->ExceptionInformation[1]) : 0;
    return EXCEPTION_EXECUTE_HANDLER;
}
static uint32_t g_uidSkipHash[32];
static int      g_uidSkipN = 0;
static void DlcRegisterUidInner(void* obj, int uid, uint32_t ownHash) {
    if (!g_dlcUidRegister || !obj || !uid) return;
    for (int i = 0; i < g_uidSkipN; ++i) if (g_uidSkipHash[i] == ownHash) return;
    CRITICAL_SECTION* cs = *reinterpret_cast<CRITICAL_SECTION**>(EXE(0x00F3762C));
    const DWORD me = GetCurrentThreadId();
    LONG depthBefore = 0;
    if (cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) == me)
        depthBefore = cs->RecursionCount;
    // __thiscall: ecx = the uid-map manager, the value of dword_F0E864 (retail create sub_9B35E0:
    // `mov esi, dword_F0E864` -> ctor's 2nd arg -> `mov ecx, [ebp+arg_4]`)
    const uint32_t mgr = *reinterpret_cast<uint32_t*>(EXE(0x00F0E864));
    if (!mgr) return;
    {
        // Diagnostic: a uid that maps to a different object is a stale registration
        uintptr_t old = 0;
        // __thiscall: sub_534F20 does `mov esi, ecx` and looks the uid up in that map (sub_6EAB00)
        __try { old = reinterpret_cast<uintptr_t (__thiscall*)(uint32_t, int)>(EXE(0x00534F20))(mgr, uid); }
        __except (EXCEPTION_EXECUTE_HANDLER) { old = 0; }
        static int staleLogs = 0;
        if (old && old != reinterpret_cast<uintptr_t>(obj) && staleLogs < 32) {
            ++staleLogs;
            Log("[uid] STALE registration: uid=%08x still maps to %p while registering %p (class %08X)",
                uid, reinterpret_cast<void*>(old), obj, ownHash);
        }
    }
    __try {
        reinterpret_cast<void (__thiscall*)(uint32_t, void*, int, uint32_t, int)>(EXE(0x0053D1B0))(mgr, obj, uid, ownHash, 0);
    } __except (UidFaultFilter(GetExceptionInformation())) {
        int released = 0;
        while (cs && static_cast<DWORD>(reinterpret_cast<uintptr_t>(cs->OwningThread)) == me &&
               cs->RecursionCount > depthBefore && released < 8) {
            LeaveCriticalSection(cs);
            ++released;
        }
        if (g_uidSkipN < 32) g_uidSkipHash[g_uidSkipN++] = ownHash;
        static int n = 0;
        if (n++ < 16)
            Log("[dlc]   uid register FAULT at %08x touching %08x: obj=%p vt=%08x uid=%08x hash=%08X thread=%lu "
                "-- released %d lock level(s); class no longer registered",
                g_uidFaultAt, g_uidFaultAddr, obj, *reinterpret_cast<uint32_t*>(obj), uid, ownHash, me, released);
    }
}

static void DlcRegisterUid(void* obj, int uid, uint32_t ownHash) {
    const LONG entry = UidLockDepthMine();
    DlcRegisterUidInner(obj, uid, ownHash);
    UidLockRestore(entry, "DlcRegisterUid", ownHash);
}

extern "C" void* __cdecl GenericConstructBySize(uint32_t objectSize, uint32_t ownHash,
                                                int param0, int param1) {
    if (param1 != 0) {
        // "existing pointer" case: native code registers it instead of allocating
        DlcRegisterUid(reinterpret_cast<void*>(param1), param0, ownHash);
        return reinterpret_cast<void*>(param1);
    }
    // Never through sub_522AC0: it is a pool selector whose failure path returns the tag pointer it
    // was given.
    // Pad tiny classes: the engine reads *(obj+4) as a packed registry index (sub_5137B0); classes
    // smaller than 8 bytes (e.g. WorldMetaAttribute 0xC90C2AC1, size 4) would expose heap garbage there.
    // Zero gives idx -1, the engine's "not registered" path.
    uint32_t allocSize = objectSize < 16 ? 16 : objectSize;
    void* mem = EngineAlloc(allocSize);
    if (!mem) {
        // Last resort only: at shutdown the engine asks sub_ACF310 which arena owns a pointer, gets null
        // for a HeapAlloc block, and faults in sub_4EF510. Reaching this is a bug.
        mem = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, allocSize);
        Log("[dlc]   GenericConstructBySize: engine alloc FAILED for %u bytes -> private heap %p"
            " (this object will fault the engine's shutdown free path)", objectSize, mem);
        // Diagnostic: who calls, and how early
        {
            uintptr_t* s = reinterpret_cast<uintptr_t*>(_AddressOfReturnAddress());
            Log("[dlc]     called from %08x", s[0]);
            int shown = 0;
            for (int i = 0; i < 160 && shown < 14; ++i) {
                if (IsExeCode(s[i])) { Log("[dlc]       stack+%03x = %08x", i * 4, s[i]); ++shown; }
            }
        }
        if (!mem) return nullptr;
    }
    memset(mem, 0, allocSize);
    // The native reflective construction through dword_F95598 is not usable this early in boot (its
    // slot 1 resolves to the forwarding thunk sub_4EECF0), so a zeroed block with a placeholder vtable is
    // used; this class family is plain scalars and uids.
    // Runs before the parent-vtable lookup, which returns early for classes without an entry.
    // Some DLC classes derive from a retail class whose constructor must run first: it installs
    // vtables on embedded sub-objects and seeds reference slots the retail Deserialize writes through
    // (otherwise: null-vtable dispatch in sub_473C00).
    for (size_t i = 0; i < sizeof(kDlcParentCtors) / sizeof(kDlcParentCtors[0]); ++i) {
        if (kDlcParentCtors[i].ownHash != ownHash) continue;
        __try {
            if (kDlcParentCtors[i].thisCall)
                reinterpret_cast<CtorThisFn>(kDlcParentCtors[i].ctor)(mem);
            else
                reinterpret_cast<CtorCdeclFn>(kDlcParentCtors[i].ctor)(mem, 0, 0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc]   parent ctor %08x threw (code %08X) for hash %08X -- object left zeroed",
                kDlcParentCtors[i].ctor, GetExceptionCode(), ownHash);
        }
        // the retail ctor installed its vtable; put ours back so slot 2 is our Deserialize
        if (void* vt = LookupClassVtable(ownHash)) *reinterpret_cast<void**>(mem) = vt;
        break;
    }

    const ParentVtableEntry* pv = LookupParentVtable(ownHash);
    if (!pv) {
        // the class's own vtable (slot 5 -> its descriptor) over the all-no-op placeholder
        if (void* vt = LookupClassVtable(ownHash)) {
            *reinterpret_cast<void**>(mem) = vt;
        } else {
            EnsurePlaceholderVtable();
            *reinterpret_cast<void**>(mem) = g_placeholderVtable;
            Log("[dlc]   construct hash=%08X size=%u: NO descriptor vtable -- placeholder",
                ownHash, objectSize);
        }
        DlcSeedFields(mem, ownHash);
        const uint32_t w4AfterSeed = *reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(mem) + 4);
        DlcRegisterUid(mem, param0, ownHash);
        if (ownHash == 0xCF2D0F0Au) {   // DIAGNOSTIC: EnergizeObject +4 is also the engine's registry word
            static int n = 0;
            if (n++ < 12)
                Log("[uid] construct EnergizeObject obj=%p uid=%08x vt=%08x +4: after seed %08x, after register %08x",
                    mem, static_cast<uint32_t>(param0), *reinterpret_cast<uint32_t*>(mem), w4AfterSeed,
                    *reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(mem) + 4));
            LogFlushNow();
        }
        return mem;
    }

    *reinterpret_cast<uintptr_t*>(mem) = pv->vtable;
    void* initArg = *reinterpret_cast<void**>(pv->initArgGlobal);
    typedef void*(__cdecl* ParentInitFn)(void* obj, void* arg, void* owner);
    ParentInitFn Init = reinterpret_cast<ParentInitFn>(pv->initFn);
    __try {
        Init(mem, initArg, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // a parent initializer that faults (allocators not up yet) leaves a vtable-only object
        Log("[dlc]   parent init %08x threw (code %08X) for hash %08X -- vtable-only object",
            pv->initFn, GetExceptionCode(), ownHash);
    }
    // after the parent initializer: sub_9302A0 writes the parent's vtable into [obj] itself
    if (ownHash == 0x9c3c2af1u && g_wce2Descriptor) {
        *reinterpret_cast<void**>(mem) = BuildWce2Vtable(pv->vtable);

        // Pre-fill the reference fields as PS3's ctor FUN_00d7aa68 does:
        //     ps3 +0x28/+0x2C/+0x30 = FUN_0013cd00(..)   -> pc +0x24/+0x28/+0x2C
        //     ps3 +0x34/+0x38       = FUN_0013c5a8(..)   -> pc +0x30/+0x34
        // sub_4464B0 releases the field's old object before storing
        // (`if (!InterlockedDecrement(*dest + 4) && ..) free(*dest)`). PC's factories are sub_513B60 /
        // sub_513BC0, as in sub_9302A0 for +0x0C and +0x14.
        uint8_t* w = reinterpret_cast<uint8_t*>(mem);
        // Zero the subclass region: allocator memory is filled with 0x0CF30CF3, and the string readers
        // free the old buffer first (sub_4F81B0: `esi = *edi; if (esi) <release esi>; <allocate>`). PS3's
        // ctor zeroes +0x1C/+0x20 too. 0..0x17 belongs to the parent's ctor.
        memset(w + 0x18, 0, 0x44 - 0x18);
        __try {
            // sub_9302A0 does `mov ecx, offset dword_E483B0`: the manager is that static address. id 0 returns
            // the shared default object (manager+288) with a count added.
            void* mgr = reinterpret_cast<void*>(ADDR_DWORD_E483B0);
            for (uint32_t off = 0x24; off <= 0x2C; off += 4)
                *reinterpret_cast<void**>(w + off) =
                    reinterpret_cast<MakeObjFn>(ADDR_SUB_513B60)(mgr, 0, 0);
            for (uint32_t off = 0x30; off <= 0x34; off += 4)
                *reinterpret_cast<void**>(w + off) =
                    reinterpret_cast<MakeObjFn>(ADDR_SUB_513BC0)(mgr, 0, 0);
            Log("[dlc] WCE2 ctor: refs +24=%08x +28=%08x +2C=%08x +30=%08x +34=%08x",
                *reinterpret_cast<uint32_t*>(w + 0x24), *reinterpret_cast<uint32_t*>(w + 0x28),
                *reinterpret_cast<uint32_t*>(w + 0x2C), *reinterpret_cast<uint32_t*>(w + 0x30),
                *reinterpret_cast<uint32_t*>(w + 0x34));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] WCE2 ctor: reference pre-init threw (code %08X)", GetExceptionCode());
        }
    }
    DlcSeedFields(mem, ownHash);
    DlcRegisterUid(mem, param0, ownHash);
    return mem;
}

// One __cdecl(int,int) trampoline per class, closing over its objectSize: ClassDescriptor+0x68 is
// called as `push a1; push a0; call [ecx+68h]` (sub_534F70 / sub_509C50).
template <int N>
struct CtorTrampoline {
    static uint32_t objectSize;
    static uint32_t ownHash;
    static void* __cdecl Ctor(int param0, int param1) {
        return GenericConstructBySize(objectSize, ownHash, param0, param1);
    }
};
template <int N> uint32_t CtorTrampoline<N>::objectSize = 0;
template <int N> uint32_t CtorTrampoline<N>::ownHash = 0;

typedef void*(__cdecl*CtorFn)(int, int);
template <int... Ns> struct CtorTable {
    static CtorFn table[sizeof...(Ns)];
};
template <int... Ns> CtorFn CtorTable<Ns...>::table[sizeof...(Ns)] = { &CtorTrampoline<Ns>::Ctor... };

template <int... Ns> struct MakeCtors {
    static void SetInfo(int slot, uint32_t size, uint32_t ownHash) {
        int dummy[] = { (Ns == slot ? (CtorTrampoline<Ns>::objectSize = size,
                                       CtorTrampoline<Ns>::ownHash = ownHash, 0) : 0)... };
        (void)dummy;
    }
    static CtorFn Get(int slot) { return CtorTable<Ns...>::table[slot]; }
};

using Ctors64 = MakeCtors<0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,
                           28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,
                           52,53,54,55,56,57,58,59,60,61,62,63>;

// set around log lines that must survive a crash moments later (the timed flush can lose ~250 ms)
static volatile LONG g_logFlushNow = 0;

static FILE* g_logFile = nullptr;
static bool  g_logEnabled = false;   // DLC_LOG in dlc_dll.cfg; off by default, covers the helper DLLs too
