static void* MakeDArray(uint8_t* o, uint32_t dataOff, uint32_t count, uint32_t elemSize,
                        const char* what);
static void  SeedRefSlot(void* slot);
typedef void (__thiscall* ReadUidFn)(void* stream, uint32_t typeHash, void* dest, uint32_t* ti);

// read by shapeshift.dll as X360 sub_82730F88's "the world has a DLCWorldComponent"
static bool g_dlcWorldComponentSeen = false;
// the vtable on DLCWorldComponent objects; saveload.dll identifies the component by it
static void* g_dlcWorldComponentVtable = nullptr;

extern "C" void __fastcall DlcWorldComponentDeserialize(void* obj, void* /*edx*/, void* stream) {
    g_dlcWorldComponentSeen = true;
    bool trace = (g_dlcwcCount < 3);
    if (trace) ++g_dlcwcCount;
    bool ok = true;

    #define DLCWC_STEP(label, expr)                                                            \
        if (ok) { if (trace) Log("[dlc] DLCWorldComponent: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCWorldComponent FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // obj+8 is WorldComponent's World reference slot; sub_4464B0 releases the old value first, so
    // seed it with the default reference as sub_A8F320 does (`mov ecx, offset dword_E483B0`, then
    // sub_513BC0(0, 0))
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (ok && o && !IsBadReadPtr(o + 8, 4) && !*reinterpret_cast<void**>(o + 8)) {
        DLCWC_STEP("seed World ref slot",
            *reinterpret_cast<void**>(o + 8) = reinterpret_cast<MakeObjFn>(ADDR_SUB_513BC0)(
                reinterpret_cast<void*>(ADDR_DWORD_E483B0), 0, 0));
    }

    DLCWC_STEP("parent WorldComponent",
               reinterpret_cast<ParentDeserFn>(ADDR_SUB_935400)(obj, stream));

    uint32_t n = 0;
    DLCWC_STEP("addon count",
               reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));

    // DLCAddons is field kind 0e1e0000: a loaded ref array of DLCAddon (0x14F43DD7) at +12. The
    // elements are read through the loading reader into a real DArray, as DLCBehaviorAddon reads its
    // ActionBlock arrays; the reference is what keeps the addon objects alive.
    uint32_t tiZero = 0;
    if (ok && n) {
        if (n > 65536) {
            Log("[dlc] DLCWorldComponent: implausible addon count %u -- refusing to consume", n);
        } else {
            void* buf = MakeDArray(o, 12, n, 4, "DLCWorldComponent DLCAddons");
            void* scratch = nullptr;
            for (uint32_t i = 0; ok && i < n; ++i) {
                void* dest = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + i * 4)
                                 : static_cast<void*>(&scratch);
                SeedRefSlot(dest);
                DLCWC_STEP("addon ref",
                           reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(
                               stream, 0x14F43DD7u, dest, &tiZero));
            }
        }
    }
    if (trace) Log("[dlc] DLCWorldComponent: done, %u addon ref(s) at +12, cursor=%p, ok=%d",
                   n, CursorOf(stream), ok ? 1 : 0);
    #undef DLCWC_STEP
}

// WorldMetaData (0x3E237DA3), slot 2. Ported from PS3 sub_DCB0F8 (descriptor 0x14d0420 -> +0x68
// -> OPD 0x0138a0e8 -> allocator sub_D76178, 20 bytes -> vtable 0x1321EE0 -> slot 3):
//     1. nullsub grandparent
//     2. sub_13D168: the inherited WorldComponent World reference (4-byte uid)
//     3. u32 count
//     4. count x sub_139C60(stream, elem): the WorldMetaAttribute array (refhelper, element kind
//        (tr>>23)&0x1f = 0x14)
// Consumed, not stored.
static int g_wmdCount = 0;

extern "C" void __fastcall WorldMetaDataDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_wmdCount < 3);
    if (trace) ++g_wmdCount;
    bool ok = true;

    #define WMD_STEP(label, expr)                                                              \
        if (ok) { if (trace) Log("[dlc] WorldMetaData: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] WorldMetaData FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // obj+8 is released before the store; PS3's ctor (sub_D76178) seeds it with sub_13CD00(mgr,0,0)
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    if (ok && o && !IsBadReadPtr(o + 8, 4) && !*reinterpret_cast<void**>(o + 8)) {
        WMD_STEP("seed World ref slot",
            *reinterpret_cast<void**>(o + 8) = reinterpret_cast<MakeObjFn>(ADDR_SUB_513BC0)(
                reinterpret_cast<void*>(ADDR_DWORD_E483B0), 0, 0));
    }

    WMD_STEP("parent WorldComponent",
             reinterpret_cast<ParentDeserFn>(ADDR_SUB_935400)(obj, stream));

    uint32_t n = 0;
    WMD_STEP("attr count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));

    if (ok && n) {
        if (n > 65536) {
            Log("[dlc] WorldMetaData: implausible attribute count %u -- refusing to consume", n);
        } else {
            // Refhelper decoded here (sub_519870 alone reads only the flag byte). Grammar (PS3 sub_139C60 /
            // PC sub_519870): flag 0 -> nested [uid][typehash][body], flag 2 -> 4-byte uid, flag 3 -> nothing.
            // Checked against DLCWorld resource #31 (uid c9218005, 38 bytes):
            //     0x15 60ae0000  Owner        0x19 00000001  count=1
            //     0x1d 00        flag 0 -> nested object
            //     0x1e c9218006  uid          0x22 c90c2ac1  typehash = WorldMetaAttribute
            for (uint32_t k = 0; ok && k < n; ++k) {
                // byte reader sub_40CF60(stream, dest, typeinfo, count) (as in Wce2Deserialize)
                uint8_t flag = 0xFF;
                WMD_STEP("attr flag",
                    reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, &flag, nullptr, 1));
                if (!ok) break;
                if (flag == 0) {
                    uint32_t hdr[2] = { 0, 0 };          // [uid][typehash]
                    WMD_STEP("attr nested hdr",
                        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, hdr, 2));
                    // WorldMetaAttribute (0xC90C2AC1) has no fields: the 8-byte header is the whole element; anything
                    // else is reported
                    if (ok && hdr[1] != 0xC90C2AC1u)
                        Log("[dlc] WorldMetaData: element %u has typehash %08x (expected "
                            "WorldMetaAttribute C90C2AC1) -- body NOT consumed, may desync",
                            k, hdr[1]);
                } else if (flag == 2) {
                    uint32_t uid = 0;
                    WMD_STEP("attr uid",
                        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &uid, 1));
                } else if (flag != 3) {
                    Log("[dlc] WorldMetaData: unknown refhelper flag %u at element %u", flag, k);
                    ok = false;
                }
            }
        }
    }
    if (trace) Log("[dlc] WorldMetaData: done, %u attribute(s), cursor=%p, ok=%d",
                   n, CursorOf(stream), ok ? 1 : 0);
    #undef WMD_STEP
}

// Diagnostic: sub_5137B0(this=mgr, uid, obj, flag), object-registry slot resolution:
//     eax = obj ? obj : sub_534F20(uid)
//     idx = (*(eax+4) & 0xE3FFFFFF) - 1
//     if (idx == -1) -> fallback slot = sub_6EAB00(mgr+0xB0, uid)
//     else            slot = 16*(idx & 0x3FFF) + *(mgr[0x70] + 12*(idx >> 14))
//     if (slot) sub_513680(slot, obj)
// A NULL page leaves only the in-page offset as the slot.
static uintptr_t g_resume5137B0 = EXE(0x005137B5);

extern "C" void __cdecl LogSlotResolve(void* mgr, uint32_t uid, void* obj) {
    static int n = 0;
    if (n >= 12) return;
    uint32_t f4 = 0; bool okf4 = false;
    if (obj && !IsBadReadPtr(reinterpret_cast<uint8_t*>(obj) + 4, 4)) {
        f4 = *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(obj) + 4);
        okf4 = true;
    }
    uint32_t idx = okf4 ? ((f4 & 0xE3FFFFFFu) - 1u) : 0xFFFFFFFFu;
    void* page = nullptr; uint32_t slot = 0; bool okpage = false;
    if (okf4 && idx != 0xFFFFFFFFu && mgr && !IsBadReadPtr(reinterpret_cast<uint8_t*>(mgr) + 0x70, 4)) {
        uint8_t* table = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(mgr) + 0x70);
        if (table && !IsBadReadPtr(table + 12 * (idx >> 14), 4)) {
            page = *reinterpret_cast<void**>(table + 12 * (idx >> 14));
            slot = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(page)) + 16 * (idx & 0x3FFF);
            okpage = true;
        }
    }
    // report on any of:
    //   * page == NULL
    //   * the page-table slot unreadable (idx past the table)
    //   * obj+4 pointer-shaped (e.g. the default reference 0xE484D0 where a packed index belongs)
    bool pointerShaped = okf4 && f4 >= 0x00C00000u;
    bool tableOverrun  = okf4 && idx != 0xFFFFFFFFu && !okpage;
    if ((okf4 && idx != 0xFFFFFFFFu && okpage && page == nullptr) || pointerShaped || tableOverrun) {
        ++n;
        // the vtable says whether it is ours (inside this DLL) or the engine's; slot 5 names the class
        void* vt = IsBadReadPtr(obj, 4) ? nullptr : *reinterpret_cast<void**>(obj);
        const char* nm = nullptr;
        __try {
            if (vt) {
                typedef void* (__thiscall* GetDescFn)(void*);
                void* d = reinterpret_cast<GetDescFn>(reinterpret_cast<void**>(vt)[5])(obj);
                if (d && !IsBadReadPtr(reinterpret_cast<uint8_t*>(d) + 0x20, 4))
                    nm = *reinterpret_cast<const char**>(reinterpret_cast<uint8_t*>(d) + 0x20);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { nm = nullptr; }
        MEMORY_BASIC_INFORMATION mbi; char who[64] = "?";
        if (vt && VirtualQuery(vt, &mbi, sizeof(mbi))) {
            HMODULE self = nullptr;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(vt), &self);
            HMODULE me = nullptr;
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&VtableNoOpStub), &me);
            sprintf_s(who, sizeof(who), (self && self == me) ? "OUR DLL" : "exe/other");
        }
        Log("[dlc] SLOT RESOLVE BAD (%s): uid=%08x obj=%p obj+4=%08x idx=%u page#=%u -> slot=%08x",
            pointerShaped ? "obj+4 is a POINTER, not an index"
                          : (tableOverrun ? "page index past end of table" : "page NULL"),
            uid, obj, f4, idx, idx >> 14, slot);
        {
            // the immediate return address pins the engine call site
            uintptr_t* fr = reinterpret_cast<uintptr_t*>(_AddressOfReturnAddress());
            for (int i = 0, shownRa = 0; i < 64 && shownRa < 4; ++i)
                if (IsExeCode(fr[i])) { Log("[dlc]     caller[%d] = %08x", shownRa++, fr[i]); }
        }
        Log("[dlc]     vtable=%p (%s) class=%s", vt, who,
            (nm && !IsBadReadPtr(nm, 1)) ? nm : "(unnamed)");
    } else if (n < 4) {
        ++n;
        Log("[dlc] SLOT RESOLVE ok : uid=%08x obj=%p obj+4=%08x idx=%d page=%p slot=%08x",
            uid, obj, f4, okf4 ? (int)idx : -1, page, slot);
    }
}

__declspec(naked) void SlotResolveHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+44]           // arg_4 = the object
        push eax
        mov eax, [esp+44]           // arg_0 = the uid (+4 for the push above)
        push eax
        mov eax, [esp+36]           // saved ECX = the manager (28 + 8)
        push eax
        call LogSlotResolve
        add esp, 12
        popfd
        popad
        push ebx                    // the displaced prologue
        mov ebx, [esp+8]
        jmp [g_resume5137B0]
    }
}

// Diagnostic: sub_5017B0, resource-stream setup. At 0x50180A it reads a u32 length and skips it;
// record which resource is being set up.
static uintptr_t g_resume5017B0 = EXE(0x005017B5);
static volatile uint32_t g_curResUid = 0;
static volatile int      g_resSeq = 0;

extern "C" void __cdecl LogResSetup(uint32_t uid) {
    g_curResUid = uid;
    ++g_resSeq;
}

__declspec(naked) void ResSetupHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+40]           // arg_0 = the resource uid
        push eax
        call LogResSetup
        add esp, 4
        popfd
        popad
        mov eax, 1060h              // the displaced prologue
        jmp [g_resume5017B0]
    }
}

// Diagnostic: block-table stream sub_4F44F0(this, n):
//     this+32 table base, this+36 packed count, this+40 current block index,
//     this+48 block end, this+56 position
// The read `*(u16*)(*(this+32) + 4*(*(this+40)) + 2)` happens before the bound check. Logs when the
// index reaches the count.
static uintptr_t g_resume4F44F0 = EXE(0x004F44F5);

extern "C" void __cdecl LogBlockStream(uint8_t* self, uint32_t want) {
    static int nBad = 0, nOk = 0;
    if (!self || IsBadReadPtr(self + 56, 4)) return;
    uint32_t table  = *reinterpret_cast<uint32_t*>(self + 32);
    uint32_t packed = *reinterpret_cast<uint32_t*>(self + 36);
    uint32_t idx    = *reinterpret_cast<uint32_t*>(self + 40);
    uint32_t count  = packed & 0x3FFFu;
    uint8_t  flags  = *(self + 81);
    if (idx >= count) {
        if (nBad++ < 8)
            Log("[dlc] BLOCK STREAM OOB: this=%p table=%08x count=%u index=%u (>=count) "
                "flags=%02x want=%u end=%08x pos=%08x",
                self, table, count, idx, flags, want,
                *reinterpret_cast<uint32_t*>(self + 48), *reinterpret_cast<uint32_t*>(self + 56));
    } else if (want > 256u) {
        // sub_5017B0 reads [typehash][size][namelen] and skips namelen: anything over 256 means the stream
        // was already misaligned; log the first ones
        if (nBad++ < 20)
            Log("[dlc] BAD SKIP: want=%u (0x%08x) resource_uid=%08x seq=%d index=%u pos=%u "
                "end=%u flags=%02x  => approx body offset %u (0x%x)",
                want, want, g_curResUid, g_resSeq, idx,
                *reinterpret_cast<uint32_t*>(self + 56), *reinterpret_cast<uint32_t*>(self + 48),
                flags,
                idx * 32768u + *reinterpret_cast<uint32_t*>(self + 56),
                idx * 32768u + *reinterpret_cast<uint32_t*>(self + 56));
    } else if (nOk++ < 3) {
        Log("[dlc] BLOCK STREAM ok : this=%p table=%08x count=%u index=%u flags=%02x want=%u",
            self, table, count, idx, flags, want);
    }
}

// probe right before the read at 0x4F4523 (the index advances inside the loop). Displaces
// `mov eax,[esi+28h]` + `mov ebp,[esi+20h]` (6 bytes) and resumes at the read.
static uintptr_t g_resumeBlockRead = EXE(0x004F4523);

extern "C" void __cdecl LogBlockRead(uint8_t* self) {
    static int n = 0;
    if (!self || IsBadReadPtr(self + 56, 4)) return;
    uint32_t table = *reinterpret_cast<uint32_t*>(self + 32);
    uint32_t count = *reinterpret_cast<uint32_t*>(self + 36) & 0x3FFFu;
    uint32_t idx   = *reinterpret_cast<uint32_t*>(self + 40);
    uintptr_t addr = table + 4u * idx + 2u;
    bool readable  = table && !IsBadReadPtr(reinterpret_cast<void*>(addr), 2);
    if ((idx >= count || !readable) && n++ < 8) {
        Log("[dlc] BLOCK READ BAD: this=%p table=%08x count=%u index=%u -> addr=%08x %s",
            self, table, count, idx, (uint32_t)addr,
            idx >= count ? "INDEX>=COUNT" : "unreadable");
        // end(+48) vs pos(+56) vs end marker(+72): past the count the engine sets end = *(this+72); if that
        // equals pos the loop makes no progress
        Log("[dlc]     end(+48)=%08x pos(+56)=%08x endmarker(+72)=%08x flags(+81)=%02x",
            *reinterpret_cast<uint32_t*>(self + 48), *reinterpret_cast<uint32_t*>(self + 56),
            *reinterpret_cast<uint32_t*>(self + 72), *(self + 81));
    } else if (n < 3) {
        ++n;
        Log("[dlc] BLOCK READ ok : this=%p table=%08x count=%u index=%u", self, table, count, idx);
    }
}

__declspec(naked) void BlockReadHook() {
    __asm {
        pushad
        pushfd
        push esi                    // esi == `this` throughout sub_4F44F0
        call LogBlockRead
        add esp, 4
        popfd
        popad
        mov eax, [esi+28h]          // the displaced 6 bytes
        mov ebp, [esi+20h]
        jmp [g_resumeBlockRead]
    }
}

__declspec(naked) void BlockStreamHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+40]           // arg_0 = n (bytes wanted)
        push eax
        mov eax, [esp+32]           // saved ECX = this (28, +4 for the push above)
        push eax
        call LogBlockStream
        add esp, 8
        popfd
        popad
        sub esp, 10h                // the displaced prologue
        push ebx
        push ebp
        jmp [g_resume4F44F0]
    }
}

// DLCGamePlayAddon (0x5939F4B8), slot 2. Ported from PS3 sub_503130 (descriptor 0x141da70, 148
// bytes -> ctor sub_4FF460 -> vtable 0x012F1550 -> slot 3):
//     1. parent DLCAddon::Deserialize (sub_1D37E0), 0 bytes
//     2. u32 -> this+8
//     3. sub_139DE8(stream, 0x5AF7C612 /*TutorialMenuInfo*/, ..., this+28), embedded object
// The other five descriptor fields have fl = 0x08000000 (runtime-only, not serialized).
// Resource in DLCWorld (107 bytes):
//     0x15 0000000a  this+8 (10, the ctor default)
//     0x19 00000000  nested uid       0x1d 5af7c612  nested typehash = TutorialMenuInfo
//     0x21.. TutorialMenuInfo's body ("DLCCollectedFrescoText", "TUT_FIGHT_ELIKA_KO_EXIT", ...)
// The embedded reader, from PC call sites reading this class (sub_6F9E60 @0x6F9E84, sub_7C7B70
// @0x7C7BA6):
//     mov eax, off_E7C288 / push eax        ; typeinfo
//     push <dest address>                   ; the embedded sub-object
//     push offset sub_79D320                ; TutorialMenuInfo's deserialize fn
//     push 5AF7C612h                        ; its typehash
//     mov ecx, <stream> / call sub_473CA0
// i.e. sub_473CA0(typehash, fn, dest, typeinfo) with ecx = stream.
static const uintptr_t ADDR_SUB_473CA0  = EXE(0x00473CA0);   // read an embedded object in place
static const uintptr_t ADDR_TMI_DESER   = EXE(0x0079D320);   // TutorialMenuInfo::Deserialize
static const uintptr_t ADDR_TMI_TYPEINFO_CELL = EXE(0x00E7C288);  // holds the field typeinfo pointer
typedef void (__thiscall* ReadEmbeddedFn)(void* stream, uint32_t typehash, void* fn,
                                          void* dest, void* typeinfo);

static int g_dgpaCount = 0;

extern "C" void __fastcall DlcGamePlayAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_dgpaCount < 3);
    if (trace) ++g_dgpaCount;
    bool ok = true;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);

    #define DGPA_STEP(label, expr)                                                             \
        if (ok) { if (trace) Log("[dlc] DLCGamePlayAddon: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCGamePlayAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // no parent call: DLCAddon has no fields; the u32 follows the object header directly
    DGPA_STEP("u32 -> this+8",
              reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 8, 1));
    // this+28 is an embedded TutorialMenuInfo (PS3's ctor builds it in place: sub_8E2EC8(v0+28)), so
    // the in-place reader, not sub_515B50 (which constructs into a pointer slot)
    void* tmiTypeInfo = *reinterpret_cast<void**>(ADDR_TMI_TYPEINFO_CELL);
    DGPA_STEP("embedded TutorialMenuInfo -> this+28",
              reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
                  stream, 0x5AF7C612u, reinterpret_cast<void*>(ADDR_TMI_DESER),
                  o + 28, tmiTypeInfo));
    if (trace) Log("[dlc] DLCGamePlayAddon: done, cursor=%p ok=%d", CursorOf(stream), ok ? 1 : 0);
    #undef DGPA_STEP
}

// forward declarations for DLCLoadOnDemandAddon
static void* MakeDArray(uint8_t* o, uint32_t dataOff, uint32_t count, uint32_t elemSize,
                        const char* what);
static void  SeedRefSlot(void* slot);
typedef void (__thiscall* ReadUidFn)(void* stream, uint32_t typeHash, void* dest, uint32_t* ti);

// DLCLoadOnDemandAddon (0xBD6D533B), slot 2. Ported from PS3 sub_AD0CF8 (descriptor 0x147cce8, 16
// bytes -> allocator sub_A533E0, which also inits the DArray at obj+8 -> vtable 0x01311118 -> slot 3):
//     1. nullsub_1: parent DLCAddon, zero bytes
//     2. u32 count
//     3. count x sub_13D168(): 4-byte uid reader
// One serialized field (fl=0x02000001, off 8, tr=0x091e0000, array of ManagedObject). Resource in
// DLCWorld: 73 bytes = 21 header + 4 + 12*4.
static int g_dlodCount = 0;

extern "C" void __fastcall DlcLoadOnDemandAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    (void)obj;
    bool trace = (g_dlodCount < 3);
    if (trace) ++g_dlodCount;
    bool ok = true;

    #define DLOD_STEP(label, expr)                                                             \
        if (ok) { if (trace) Log("[dlc] DLCLoadOnDemandAddon: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCLoadOnDemandAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    uint32_t n = 0;
    DLOD_STEP("count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n) {
        if (n > 65536) {
            Log("[dlc] DLCLoadOnDemandAddon: implausible count %u -- refusing to consume", n);
        } else {
            // LoadOnDemandObjects (obj+8) holds the 12 handles, as on PS3; the Mourning King's actor package
            // (8df08066 -> ACT_King_Cor in DataPC_lod_dlc.forge) comes from this list
            uint8_t* o8 = reinterpret_cast<uint8_t*>(obj);
            uint32_t* buf = reinterpret_cast<uint32_t*>(
                MakeDArray(o8, 8, n, 4, "DLCLoadOnDemandAddon LoadOnDemandObjects"));
            uint32_t scratch[64];
            for (uint32_t i = 0; ok && i < n; ++i) {
                if (buf) {
                    uint8_t* dest = reinterpret_cast<uint8_t*>(buf + i);
                    SeedRefSlot(dest);
                    // The loading ref reader, not the plain one:
                    //   sub_4464B0 = plain      read uid, resolve a handle
                    //   sub_517890 = loading    read uid, resolve, then deserialize an embedded object (policy bit
                    //                           0x4000) or call sub_501700(uid) =
                    //                           `if (!sub_534F20(uid)) sub_4FCB10({0,uid},0)`, an on-demand load request
                    // Retail ObjectPack::Deserialize reads Objects and Dependencies with sub_517890 and only the handle
                    // list ObjectsHnd with sub_4464B0. Policy bit 0x4000 clear: request branch. Both consume one u32.
                    static const uint32_t kLoadPolicy = 0;
                    DLOD_STEP("ref+request", reinterpret_cast<ReadRefFn>(ADDR_SUB_517890)(
                        stream, 0xBB96607Du /*ManagedObject*/, dest,
                        const_cast<uint32_t*>(&kLoadPolicy)));
                } else {
                    DLOD_STEP("uid(scratch)", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(
                        stream, &scratch[0], 1));
                }
            }
            // Diagnostic: sub_517890 -> sub_501700(this=*stream, uid) -> sub_4FCB10 appends {0,uid} to the
            // pending-request list on the stream (`mov ecx,[esi]` at 0x517990); log its count around our requests
            if (buf) {
                uint32_t* reqList = *reinterpret_cast<uint32_t**>(stream);
                if (reqList && !IsBadReadPtr(reqList, 12))
                    Log("[mk] LoD: request list=%p  data=%08x count=%u cap=%08x (AFTER 12 requests)",
                        reqList, reqList[0], reqList[1], reqList[2]);
                else
                    Log("[mk] LoD: stream[0]=%p is NOT a readable request list", reqList);
            }
            if (buf && trace) {
                for (uint32_t i = 0; i < n && i < 12; ++i) {
                    uint32_t* h = reinterpret_cast<uint32_t*>(buf[i]);
                    if (h && !IsBadReadPtr(h, 16))
                        Log("[dlc]   LoD[%u] handle=%p uid=%08x obj=%08x %s",
                            i, h, h[3], h[0], (h[2] & 0x10000000u) ? "RESOLVED" : "unresolved");
                }
            }
        }
    }
    if (trace) Log("[dlc] DLCLoadOnDemandAddon: done, %u uid(s), cursor=%p ok=%d",
                   n, CursorOf(stream), ok ? 1 : 0);
    #undef DLOD_STEP
}

// DLCGraphAddon (0x68587BF5), slot 2. Ported from PS3 sub_AD0E68 (descriptor 0x147cc00, 24 bytes,
// parent DLCAddon -> ctor sub_A5B1E0 -> vtable 0x01311168 -> slot 3):
//     1. nullsub_1                                  parent DLCAddon, 0 bytes
//     2. sub_13C928(stream, 0x4A77CEFE, obj+8, ..)  Book, a GraphRuleBook reference
//     3. sub_13D168(..)                             Graph, a 4-byte uid -> obj+12
//     4. u32 count, then count x sub_13BCE0(stream, &elem, ..) into the DArray at obj+16
// Field flags: 0x02000000 = serialized (every field the PS3 deserializers read has it);
// 0x08000000 = runtime-managed, independent of it (Variables, fl=0x0A000201, has both).
// Resource in DLCWorld (84 bytes, header 21):
//     0x15  ab5d411b            Book   uid
//     0x19  da22e3a4            Graph  uid
//     0x1d  00000003            Variables count
//     0x21  00 d4598006 d74a1b74 00000000 00000000    flag 0 + [uid][typehash] + 2 fields, x3
// 0xD74A1B74 is GraphVariable (retail, two u32 fields).
// sub_517640 = PS3 sub_13BCE0: 1-byte flag, then 0 -> nested object via sub_515B50, 1/2 -> 4-byte
// uid through sub_4FFA50, 3 -> null. Its third argument is dereferenced (`*a3 & 0x30000`): pass a
// pointer to zero.
static const uintptr_t ADDR_SUB_517640 = EXE(0x00517640);   // read one reference-helper element
typedef void (__thiscall* ReadRefHelperFn)(void* stream, void* dest, uint32_t* typeinfo);

static int g_dgraCount = 0;

// every DLCGraphAddon deserialized; ApplyToTarget runs from the tick once its Graph ref resolves
// (refs are not resolved at deserialize time)
static void*    g_dlcGraphAddons[32];
static uint8_t  g_dlcGraphApplied[32];
static uint8_t  g_dlcGraphMerged[32];
static uint8_t  g_dlcGraphMergeTries[32];
static int      g_dlcGraphAddonN = 0;
// what we put into retail objects, so it can be taken out (see Graph addon undo)
struct GraphUndo { uint32_t addon; uint32_t container; uint32_t value; uint8_t kind; };   // kind 0 rule, 1 variable
static GraphUndo g_graphUndo[2048];
static int       g_graphUndoN = 0;
static void GraphUndoRecord(uint32_t addon, uint32_t container, uint32_t value, uint8_t kind) {
    if (g_graphUndoN < 2048) g_graphUndo[g_graphUndoN++] = { addon, container, value, kind };
}

extern "C" void __fastcall DlcGraphAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_dgraCount < 3);
    if (trace) ++g_dgraCount;
    bool ok = true;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);

    #define DGRA_STEP(label, expr)                                                             \
        if (ok) { if (trace) Log("[dlc] DLCGraphAddon: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCGraphAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // seed both ref slots (sub_4464B0 releases the old value), as PS3's ctor sub_A5B1E0 does: obj+8
    // with sub_13C5A8 (PC sub_513BC0), obj+12 with sub_13CD00 (PC sub_513B60)
    __try {
        void* mgr = reinterpret_cast<void*>(ADDR_DWORD_E483B0);
        if (!*reinterpret_cast<void**>(o + 8))
            *reinterpret_cast<void**>(o + 8)  = reinterpret_cast<MakeObjFn>(ADDR_SUB_513BC0)(mgr, 0, 0);
        if (!*reinterpret_cast<void**>(o + 12))
            *reinterpret_cast<void**>(o + 12) = reinterpret_cast<MakeObjFn>(ADDR_SUB_513B60)(mgr, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] DLCGraphAddon: reference pre-init threw (code %08X)", GetExceptionCode());
    }

    DGRA_STEP("Book ref (GraphRuleBook) -> this+8",
              reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, 0x4A77CEFEu, o + 8, nullptr));
    DGRA_STEP("Graph ref -> this+12",
              reinterpret_cast<ReadRefFn>(ADDR_SUB_4464B0)(stream, 0xC8842AD8u, o + 12, nullptr));

    uint32_t n = 0;
    DGRA_STEP("Variables count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n > 65536) {
        Log("[dlc] DLCGraphAddon: implausible Variables count %u -- refusing to consume", n);
        ok = false;
    }
    if (ok && n) {
        // 8-byte packed DArray: data at +16, `count | capacity << 14` at +20. EngineAlloc, never
        // HeapAlloc (shutdown asks sub_ACF310 for the owning arena)
        void** slots = reinterpret_cast<void**>(EngineAlloc(n * 4));
        if (slots) {
            memset(slots, 0, n * 4);
            *reinterpret_cast<void**>(o + 16)   = slots;
            *reinterpret_cast<uint32_t*>(o + 20) = n | (n << 14);
            Log("[dlc] DLCGraphAddon: Variables buf=%p count=%u", slots, n);
        } else {
            Log("[dlc] DLCGraphAddon: EngineAlloc(%u) failed -- reading elements into a scratch"
                " slot so the stream stays in sync (Variables will be empty)", n * 4);
        }
        uint32_t typeinfoZero = 0;
        void* scratch = nullptr;
        for (uint32_t i = 0; ok && i < n; ++i) {
            void** dest = slots ? (slots + i) : &scratch;
            if (!slots) scratch = nullptr;
                    if (trace) Log("[dlc]   DLCGraphAddon var[%u] dest=%p *dest=%08x", i, dest,
                           *reinterpret_cast<uint32_t*>(dest));
            DGRA_STEP("Variables element",
                      reinterpret_cast<ReadRefHelperFn>(ADDR_SUB_517640)(
                          stream, dest, &typeinfoZero));
        }
    }
    if (ok && g_dlcGraphAddonN < 32) {
        bool seen = false;
        for (int i = 0; i < g_dlcGraphAddonN; ++i) if (g_dlcGraphAddons[i] == obj) seen = true;
        if (!seen) {
            g_dlcGraphAddons[g_dlcGraphAddonN] = obj;
            g_dlcGraphApplied[g_dlcGraphAddonN] = 0;
            ++g_dlcGraphAddonN;
        }
    }
    if (trace) Log("[dlc] DLCGraphAddon: done, %u variable(s), cursor=%p ok=%d",
                   n, CursorOf(stream), ok ? 1 : 0);
    #undef DGRA_STEP
}

// DLCBehaviorAddon (0xBC5F0E3F), slot 2. PS3: descriptor 0x141d618 (80 bytes, parent
// DLCManagedObjectAddon 0x1C186AC7) -> ctor sub_4E0600 -> vtable 0x012F1670 -> slot 3 sub_51C978:
//     sub_AACB70(this)                                   parent, see below
//     sub_13C928(stream, 0x3C8945B7, this+36, ti)        BaseDuelPack, 4-byte uid
//     sub_139C60(stream, this+40, ti)                    GoDuelDataAddon, reference helper
//     u32 count -> DArray this+44, count x uid 0xEF82FCE4 (ActionBlock)
//     u32 count -> DArray this+52, count x uid 0xEF82FCE4 (ActionBlock)
//     sub_13C928(stream, 0x31984F55, this+60, ti)        AnimSet, 4-byte uid
//     u32 count -> DArray this+64, count x AnimPair (0x9DE9A987)
// The parent DLCManagedObjectAddon is DLC-only: PS3 sub_AACB70 = nullsub_1 for DLCAddon, then a u32
// count and that many raw u32s into the DArray at this+8 (plain dwords, no refcounting).
// Shapes in the six resources: parent count 1 or 4; GoDuelDataAddon flag 3 (null) in 3 and a full
// nested object (273/413 bytes) in 3; ActionBlock[0] 0 or 1, ActionBlock[1] always 0; AnimPair[]
// empty except one with 12.
// DArray: data pointer, then `count | capacity << 14` (retail sub_4751A0 reads `*(this+40) & 0x3FFF`
// with data at this+36).
static const uintptr_t ADDR_ANIMPAIR_DESER = EXE(0x009D4590);         // AnimPair::Deserialize
static const uintptr_t ADDR_ANIMPAIR_TYPEINFO_CELL = EXE(0x00ECCC94); // holds AnimPair's FieldDesc

// sub_517890(stream@ecx, typehash, dest, typeinfo); typeinfo is dereferenced (`*ti & 0x4000`
// inline object, `*ti & 0x30000` no allocation), so pass a pointer to zero for the plain-uid path
typedef void (__thiscall* ReadUidFn)(void* stream, uint32_t typeHash, void* dest, uint32_t* ti);

static int g_dbaCount = 0;

// Every uid slot must hold a real reference first (sub_517890 / sub_4464B0 release the old value).
// Array buffers we allocate ourselves are not seeded by sub_403030, so this does it.
static void SeedRefSlot(void* slot) {
    if (*reinterpret_cast<void**>(slot)) return;
    __try {
        *reinterpret_cast<void**>(slot) = reinterpret_cast<MakeObjFn>(ADDR_SUB_513BC0)(
            reinterpret_cast<void*>(ADDR_DWORD_E483B0), 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] SeedRefSlot(%p) threw (code %08X)", slot, GetExceptionCode());
    }
}

// Slot-21 stub, a reference getter. sub_86B850 (per element of sub_8B4C80's loop) does
//     mov eax,[ecx] / mov eax,[eax+54h] / lea edx,[esp+var_14] / push edx / call eax
//     mov eax,[esp+var_14] / test dword ptr [eax+8],10000000h
// so slot 21 takes one out-parameter that the caller dereferences. Write the engine's empty
// reference (resolved bit clear): the caller takes its own "no ref" path at 0x86B8A0.
__declspec(naked) void VtableRefGetterStub() {
    __asm {
        push ebp
        mov  ebp, esp
        pushad
        mov  eax, [ebp+8]           // the out-parameter
        push eax
        call SeedRefSlot
        add  esp, 4
        popad
        mov  eax, [ebp+8]
        mov  eax, [eax]             // return the ref as well; harmless if unread
        pop  ebp
        retn 4
    }
}

// Allocate a count-element DArray through the engine's arena and publish it into the object.
// Returns the buffer, or null (the caller still reads the stream into a scratch slot).

// our EnergizeObject vtable, captured at registration, so the energize tick can verify the class
static void* g_energizeObjectVtable = nullptr;

static void WeakStateNoteTarget(void* entity, uint8_t* behaviorAddon);   // see "DLC PER-DIFFICULTY WEAK STATES"

static void* MakeDArray(uint8_t* o, uint32_t dataOff, uint32_t count, uint32_t elemSize,
                        const char* what) {
    void* buf = EngineAlloc(count * elemSize);
    if (!buf) {
        Log("[dlc] %s: EngineAlloc(%u) failed -- reading into scratch, array will be empty",
            what, count * elemSize);
        return nullptr;
    }
    memset(buf, 0, count * elemSize);
    *reinterpret_cast<void**>(o + dataOff)        = buf;
    *reinterpret_cast<uint32_t*>(o + dataOff + 4) = count | (count << 14);
    Log("[dlc] %s: DArray buf=%p count=%u elem=%u -> obj+%u", what, buf, count, elemSize, dataOff);
    return buf;
}

// captured DLCBehaviorAddon instances (six in DLCWorld: Prince and Elika variants, Hunter,
// Big_Defense, the Mourning King, Monster_X)
static uint8_t* g_bhvAddons[16] = {0};
static int      g_bhvAddonN = 0;
static void RecordBehaviorAddon(uint8_t* o) {
    if (g_bhvAddonN >= 16) return;
    for (int i = 0; i < g_bhvAddonN; ++i) if (g_bhvAddons[i] == o) return;
    g_bhvAddons[g_bhvAddonN++] = o;
    uint32_t* arr = *reinterpret_cast<uint32_t**>(o + 8);
    uint32_t  n   = (*reinterpret_cast<uint32_t*>(o + 12)) & 0x3FFF;
    uint32_t  dp  = *reinterpret_cast<uint32_t*>(o + 36);
    uint32_t r[4] = {0,0,0,0};
    if (dp && !IsBadReadPtr(reinterpret_cast<void*>(dp), 16))
        for (int q = 0; q < 4; ++q) r[q] = *reinterpret_cast<uint32_t*>(dp + 4 * q);
    Log("[duel] captured DLCBehaviorAddon #%d obj=%p targets=%u NewDuelPack ref=%08x "
        "[obj=%08x idx=%08x flags=%08x uid=%08x]",
        g_bhvAddonN - 1, o, n, dp, r[0], r[1], r[2], r[3]);
    if (arr && n && n <= 16 && !IsBadReadPtr(arr, n * 4))
        for (uint32_t i = 0; i < n; ++i) Log("[duel]     target[%u]=%08x", i, arr[i]);

    // Pack / ActionBlock pairing. The installed DuelPack references animations by uid, and those uids
    // live in the addon's ActionBlock (sub_A56F50 -> sub_A22A50 silently plays nothing on a miss).
    // In DataPC_DLCWorld.forge:
    //     b7394004 (Prince intro) -> pack b6d041ae   and ActionBlock b6d04430
    //     b739403f (MK intro)     -> pack b6d0435a   and ActionBlock b6d04434 (MourningKing_Addon)
    // Logs what each addon carries. A ref slot's uid is at +12.
    struct RefPeek {
        static uint32_t Uid(uint32_t slot) {
            if (!slot || IsBadReadPtr(reinterpret_cast<void*>(slot), 16)) return 0;
            return *reinterpret_cast<uint32_t*>(slot + 12);
        }
    };
    static const uint32_t kBlockArr[2] = { 44, 52 };
    for (int a = 0; a < 2; ++a) {
        uint32_t* bd = *reinterpret_cast<uint32_t**>(o + kBlockArr[a]);
        uint32_t  bn = (*reinterpret_cast<uint32_t*>(o + kBlockArr[a] + 4)) & 0x3FFF;
        Log("[duel]     ActionBlocks@%u: count=%u data=%p", kBlockArr[a], bn, bd);
        if (bd && bn && bn <= 64 && !IsBadReadPtr(bd, bn * 4))
            for (uint32_t i = 0; i < bn; ++i)
                Log("[duel]       block[%u] slot=%08x uid=%08x", i, bd[i], RefPeek::Uid(bd[i]));
    }
    Log("[duel]     AnimSet@60 slot=%08x uid=%08x   AnimPair count=%u",
        *reinterpret_cast<uint32_t*>(o + 60),
        RefPeek::Uid(*reinterpret_cast<uint32_t*>(o + 60)),
        (*reinterpret_cast<uint32_t*>(o + 68)) & 0x3FFF);
}

extern "C" void __fastcall DlcBehaviorAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_dbaCount < 3);
    if (trace) ++g_dbaCount;
    bool ok = true;
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    uint32_t tiZero = 0;

    #define DBA_STEP(label, expr)                                                              \
        if (ok) { if (trace) Log("[dlc] DLCBehaviorAddon: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCBehaviorAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // parent: DLCManagedObjectAddon (DLC-only, ported inline)
    uint32_t np = 0;
    DBA_STEP("parent count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &np, 1));
    if (ok && np > 65536) { Log("[dlc] DLCBehaviorAddon: implausible parent count %u", np); ok = false; }
    if (ok && np) {
        void* buf = MakeDArray(o, 8, np, 4, "DLCBehaviorAddon parent array");
        uint32_t scratch[64];
        uint32_t left = np, at = 0;
        while (ok && left) {
            uint32_t chunk = (left > 64) ? 64 : left;
            void* dst = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + at * 4)
                            : static_cast<void*>(scratch);
            DBA_STEP("parent dwords",
                     reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, dst, static_cast<int>(chunk)));
            left -= chunk; at += chunk;
        }
    }

    // own fields
    SeedRefSlot(o + 36);
    DBA_STEP("BaseDuelPack uid -> this+36",
             reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(stream, 0x3C8945B7u, o + 36, &tiZero));
    if (trace) Log("[dlc]   DLCBehaviorAddon this+40 holds %08x before refhelper",
                   *reinterpret_cast<uint32_t*>(o + 40));
    DBA_STEP("GoDuelDataAddon refhelper -> this+40",
             reinterpret_cast<ReadRefHelperFn>(ADDR_SUB_517640)(stream, o + 40, &tiZero));

    static const uint32_t kActionBlockArrays[2] = { 44, 52 };
    for (int a = 0; ok && a < 2; ++a) {
        uint32_t n = 0;
        DBA_STEP("ActionBlock count",
                 reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
        if (ok && n > 65536) { Log("[dlc] DLCBehaviorAddon: implausible ActionBlock count %u", n); ok = false; }
        if (ok && n) {
            void* buf = MakeDArray(o, kActionBlockArrays[a], n, 4, "DLCBehaviorAddon ActionBlock");
            void* scratch = nullptr;
            for (uint32_t i = 0; ok && i < n; ++i) {
                void* dest = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + i * 4)
                                 : static_cast<void*>(&scratch);
                SeedRefSlot(dest);
                DBA_STEP("ActionBlock uid",
                         reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(
                             stream, 0xEF82FCE4u, dest, &tiZero));
            }
        }
    }

    SeedRefSlot(o + 60);
    DBA_STEP("AnimSet uid -> this+60",
             reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(stream, 0x31984F55u, o + 60, &tiZero));

    uint32_t na = 0;
    DBA_STEP("AnimPair count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &na, 1));
    if (ok && na > 65536) { Log("[dlc] DLCBehaviorAddon: implausible AnimPair count %u", na); ok = false; }
    if (ok && na) {
        // An AnimPair is 8 bytes in memory but 16 in the stream: an 8-byte [uid][typehash] header, then
        // two Animation uids. Retail sub_A5B340 reads the same array:
        //     sub_473CA0(0x9DE9A987, sub_9D4590, data + 8*i, off_ECCC94)
        // with sub_9D4590 = AnimPair::Deserialize (two sub_517890 reads of 0x0FA3067F) and an 8-byte stride
        // (`sub_4E9D70(4, 8 * count)`).
        void* buf = MakeDArray(o, 64, na, 8, "DLCBehaviorAddon AnimPair");
        uint8_t scratch[8];
        void* apTypeInfo = *reinterpret_cast<void**>(ADDR_ANIMPAIR_TYPEINFO_CELL);
        for (uint32_t i = 0; ok && i < na; ++i) {
            uint8_t* dest = buf ? (reinterpret_cast<uint8_t*>(buf) + i * 8) : scratch;
            if (!buf) memset(scratch, 0, sizeof(scratch));
            // AnimPair::Deserialize reads through sub_517890 (release first): seed both halves
            SeedRefSlot(dest);
            SeedRefSlot(dest + 4);
            DBA_STEP("AnimPair (embedded)",
                     reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
                         stream, 0x9DE9A987u, reinterpret_cast<void*>(ADDR_ANIMPAIR_DESER),
                         dest, apTypeInfo));
        }
    }

    if (trace) Log("[dlc] DLCBehaviorAddon: done, parent=%u animpairs=%u, cursor=%p ok=%d",
                   np, na, CursorOf(stream), ok ? 1 : 0);

    // keep the instance pointer: sub_534F20 never finds these by uid
    if (ok) RecordBehaviorAddon(o);
    #undef DBA_STEP
}

// GoalDifficultySettingsAddon (0x5D158EE4) and GoDuelDataAddon (0xE5330C8D).
//
// GoDuelDataAddon: PS3 descriptor 0x142e450 (264 bytes, parent 0x00000002, one field
// DifficultySettings tr=0x0B170005 at +4) -> ctor sub_566F68 -> vtable 0x012F4858 -> slot 3
// sub_5662C0, five embedded reads:
//     sub_139DE8(stream, 0x5D158EE4, GoalDifficultySettings::Deserialize, this+N, ti)
//     for N in 4, 56, 108, 160, 212
// (tr low byte 0x05 = fixed count, 0x17 = inline struct array: 4 + 5*52 = 264.)
//
// GoalDifficultySettingsAddon: descriptor 0x142e740 (52 bytes, parent 0x00000001, 12 fields), a
// plain value type with no vtable (ctor sub_5628B0), hence the explicit deserialize function.
// sub_584FD8's wire order (the bool at +48 is third):
//     u32 -> +0,  u32 -> +4,  BYTE -> +48,
//     u32 -> +8, +12, +16, +20, +24, +28, +32, +36,          (ten floats in total)
//     u32 count -> DArray at +40, then count x sub_139C60 (the reference helper)
// The leading sub_146E60(stream, this, ..) consumes nothing: 41 + 4 = 45 bytes per struct with an
// empty array, and the DifficultySettings block measures 265 = 5 * (8 + 45).
static int g_gdsCount = 0;
static int g_gddCount = 0;

// __thiscall(this = the 52-byte struct, stream), the signature sub_473CA0 calls
extern "C" void __fastcall GoalDifficultySettingsDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_gdsCount < 3);
    if (trace) ++g_gdsCount;
    bool ok = true;

    #define GDS_STEP(label, expr)                                                              \
        if (ok) { __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] GoalDifficultySettings FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    void* start = CursorOf(stream);
    GDS_STEP("f0",   reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 0, 1));
    GDS_STEP("f4",   reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 4, 1));
    GDS_STEP("bool", reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 48, nullptr, 1));
    for (uint32_t off = 8; ok && off <= 36; off += 4)
        GDS_STEP("float", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + off, 1));

    uint32_t n = 0;
    GDS_STEP("count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n > 65536) {
        Log("[dlc] GoalDifficultySettings: implausible count %u -- refusing to consume", n);
        ok = false;
    }
    if (ok && n) {
        void** slots = reinterpret_cast<void**>(MakeDArray(o, 40, n, 4,
                                                           "GoalDifficultySettings array"));
        uint32_t ti = 0;
        void* scratch = nullptr;
        for (uint32_t i = 0; ok && i < n; ++i) {
            void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
            if (!slots) scratch = nullptr;
            GDS_STEP("element",
                     reinterpret_cast<ReadRefHelperFn>(ADDR_SUB_517640)(stream, dest, &ti));
        }
    }
    if (trace) Log("[dlc] GoalDifficultySettings: %u element(s), %d bytes consumed, ok=%d",
                   n, static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                       reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
    #undef GDS_STEP
}

extern "C" void __fastcall GoDuelDataAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_gddCount < 3);
    if (trace) ++g_gddCount;
    static const uint32_t kOffsets[5] = { 4, 56, 108, 160, 212 };
    uint32_t ti = 0;
    void* start = CursorOf(stream);
    for (int i = 0; i < 5; ++i) {
        __try {
            reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
                stream, 0x5D158EE4u,
                reinterpret_cast<void*>(&GoalDifficultySettingsDeserialize),
                o + kOffsets[i], &ti);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] GoDuelDataAddon FAULT on block %d at +%u (code %08X)",
                i, kOffsets[i], GetExceptionCode());
            break;
        }
    }
    if (trace) Log("[dlc] GoDuelDataAddon: done, %d bytes consumed, cursor=%p",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream));
}

// DLCMissionAddon (0xFB98F9B8), slot 2. PS3 descriptor 0x147d028 (16 bytes, parent DLCAddon,
// 2 fields) -> allocator sub_A64BA8, which seeds both ref slots (+8, +12) with sub_13C5A8 and stores
// the vtable r2 - 0x90558 = 0x01311020 (from `addis r9, r2, -9; addic r9, r9, -0x558`). Slot 3 =
// sub_A4A5D0:
//     nullsub_1(this)                                  DLCAddon, zero bytes
//     sub_13C928(stream, 0xEFBB8B74, this+12, ti)      one 4-byte uid
// Only the field at +12 is serialized (fl=0x02000009); +8 (fl=0) is runtime-only.
static int g_dmaCount = 0;

extern "C" void __fastcall DlcMissionAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_dmaCount < 3);
    if (trace) ++g_dmaCount;
    uint32_t ti = 0;
    void* start = CursorOf(stream);
    // seeded as the ctor does: sub_517890 releases the old value
    SeedRefSlot(o + 8);
    SeedRefSlot(o + 12);
    __try {
        reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(stream, 0xEFBB8B74u, o + 12, &ti);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] DLCMissionAddon FAULT reading the mission uid (code %08X)", GetExceptionCode());
    }
    if (trace) Log("[dlc] DLCMissionAddon: done, %d bytes consumed, cursor=%p",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream));
}

// DLCGameplaySettingsAddon (0x4252BF9C), slot 2. PS3 descriptor 0x141dda8 (248 bytes, parent
// DLCAddon, 13 fields) -> allocator sub_4E5100 -> ctor sub_4CCCD8, vtable r2 - 0xB0078 = 0x012F1500.
// Slot 3 = sub_502970:
//     sub_1D37E0(this)                                    parent, zero bytes
//     5 x embedded GlobalDifficultySettings (0x6F0B095C) at +56, +92, +128, +164, +200
//     u32 -> +16,  u32 -> +20,  eight bytes -> +8,  u32 -> +24,  u32 -> +28
//     u32 count -> DArray at +32, then count x raw u32
//     u32 -> +40,  u32 -> +44,  u32 -> +48
//     u32 count -> DArray at +236, then count x embedded StateMovementRange (0x763FF24D)
//     u32 -> +52
//     byte -> +244
// Both embedded types are retail value classes; retail sub_6F8DB0 reads the same arrays:
//     sub_473CA0(1862994268, sub_6C2C60, base + 36*i, off_E62F14)   GlobalDifficultySettings
//     sub_473CA0(1983902285, sub_9D4C20, base +  8*i, off_E62F68)   StateMovementRange
// Resource in DLCWorld (462 bytes, header 21):
//     0x15..0xf1   DifficultySettings   220 = 5 * (8-byte header + 36-byte body)
//     0xf1..0x109  six scalars           24 = 4 + 4 + 8 + 4 + 4
//     0x109..0x129 count 7 + 7 raw u32   32
//     0x129..0x135 three scalars         12
//     0x135..0x1c9 StateMovementRange   148 = 4 + 9 * (8-byte header + 8-byte body)
//     0x1c9..0x1ce u32 + byte             5
static const uintptr_t ADDR_GDIFF_DESER = EXE(0x006C2C60);   // GlobalDifficultySettings::Deserialize
static const uintptr_t ADDR_SMR_DESER   = EXE(0x009D4C20);   // StateMovementRange::Deserialize
static int g_gpsaCount = 0;

extern "C" void __fastcall DlcGameplaySettingsAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_gpsaCount < 3);
    if (trace) ++g_gpsaCount;
    bool ok = true;
    uint32_t ti = 0;
    void* start = CursorOf(stream);

    #define GPSA_STEP(label, expr)                                                             \
        if (ok) { __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCGameplaySettingsAddon FAULT at %s (code %08X)",            \
                          label, GetExceptionCode()); } }

    static const uint32_t kDiff[5] = { 56, 92, 128, 164, 200 };
    for (int i = 0; ok && i < 5; ++i)
        GPSA_STEP("GlobalDifficultySettings",
                  reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
                      stream, 0x6F0B095Cu, reinterpret_cast<void*>(ADDR_GDIFF_DESER),
                      o + kDiff[i], &ti));

    GPSA_STEP("+16", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 16, 1));
    GPSA_STEP("+20", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 20, 1));
    // one eight-byte field (PS3 stores it with a single 64-bit write)
    GPSA_STEP("+8 (8 bytes)", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 8, 2));
    GPSA_STEP("+24", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 24, 1));
    GPSA_STEP("+28", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 28, 1));

    uint32_t n1 = 0;
    GPSA_STEP("int list count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n1, 1));
    if (ok && n1 > 65536) { Log("[dlc] DLCGameplaySettingsAddon: implausible int count %u", n1); ok = false; }
    if (ok && n1) {
        void* buf = MakeDArray(o, 32, n1, 4, "DLCGameplaySettingsAddon int list");
        uint32_t scratch[64];
        uint32_t left = n1, at = 0;
        while (ok && left) {
            uint32_t chunk = (left > 64) ? 64 : left;
            void* dst = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + at * 4)
                            : static_cast<void*>(scratch);
            GPSA_STEP("int list",
                      reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, dst, static_cast<int>(chunk)));
            left -= chunk; at += chunk;
        }
    }

    GPSA_STEP("+40", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 40, 1));
    GPSA_STEP("+44", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 44, 1));
    GPSA_STEP("+48", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 48, 1));

    uint32_t n2 = 0;
    GPSA_STEP("StateMovementRange count",
              reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n2, 1));
    if (ok && n2 > 65536) { Log("[dlc] DLCGameplaySettingsAddon: implausible range count %u", n2); ok = false; }
    if (ok && n2) {
        void* buf = MakeDArray(o, 236, n2, 8, "DLCGameplaySettingsAddon StateMovementRange");
        uint8_t scratch[8];
        for (uint32_t i = 0; ok && i < n2; ++i) {
            uint8_t* dest = buf ? (reinterpret_cast<uint8_t*>(buf) + i * 8) : scratch;
            if (!buf) memset(scratch, 0, sizeof(scratch));
            GPSA_STEP("StateMovementRange",
                      reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
                          stream, 0x763FF24Du, reinterpret_cast<void*>(ADDR_SMR_DESER),
                          dest, &ti));
        }
    }

    GPSA_STEP("+52",  reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 52, 1));
    GPSA_STEP("+244", reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 244, nullptr, 1));

    if (trace) Log("[dlc] DLCGameplaySettingsAddon: done, ints=%u ranges=%u, %d bytes consumed, ok=%d",
                   n1, n2, static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                            reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
    #undef GPSA_STEP
}

// DLCExtraOasisInfoAddon (0xAFF019C1), slot 2. PS3 descriptor 0x141d710 (16 bytes, parent DLCAddon,
// one field at +8: fl=0x02000201, fth=0x50ED52F8 ExtraOasisInfo, tr=0x0A9E0000) -> ctor sub_4F8348,
// vtable 0x012F1620, slot 3 = sub_509120:
//     sub_1D37E0(this)                     parent, zero bytes
//     u32 count -> DArray at +8 (pointer elements)
//     count x sub_1396D8(stream, 0x50ED52F8, ExtraOasisInfo::Deserialize, slot, ti)
// sub_1396D8 allocates an object and stores the pointer; PC twin sub_517790. Retail sub_7EB430 reads
// the same array:
//     sub_517790(1357730552, sub_7D1810, *(this+2) + 4*i, off_E853BC)
// (sub_7D1810 = ExtraOasisInfo::Deserialize). Element slots stay zero: they hold owned pointers,
// and the allocating reader constructs only into an empty slot.
static const uintptr_t ADDR_SUB_517790     = EXE(0x00517790);   // allocate nested object, store pointer
static const uintptr_t ADDR_OASISINFO_DESER = EXE(0x007D1810);  // ExtraOasisInfo::Deserialize
static int g_deoiCount = 0;
void OasisNoteAddon(void* obj);   // see "DLC EXTRA OASIS INFO" -- records the addon instance

extern "C" void __fastcall DlcExtraOasisInfoAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_deoiCount < 3);
    if (trace) ++g_deoiCount;
    bool ok = true;
    uint32_t ti = 0;
    void* start = CursorOf(stream);

    #define DEOI_STEP(label, expr)                                                             \
        if (ok) { __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCExtraOasisInfoAddon FAULT at %s (code %08X)",              \
                          label, GetExceptionCode()); } }

    uint32_t n = 0;
    DEOI_STEP("count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n > 65536) { Log("[dlc] DLCExtraOasisInfoAddon: implausible count %u", n); ok = false; }
    if (ok && n) {
        void** slots = reinterpret_cast<void**>(MakeDArray(o, 8, n, 4,
                                                           "DLCExtraOasisInfoAddon ExtraOasisInfo"));
        void* scratch = nullptr;
        for (uint32_t i = 0; ok && i < n; ++i) {
            void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
            if (!slots) scratch = nullptr;
            DEOI_STEP("ExtraOasisInfo",
                      reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_517790)(
                          stream, 0x50ED52F8u, reinterpret_cast<void*>(ADDR_OASISINFO_DESER),
                          dest, &ti));
        }
    }
    if (trace) Log("[dlc] DLCExtraOasisInfoAddon: done, %u entr(ies), %d bytes consumed, ok=%d",
                   n, static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                       reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
    if (ok) OasisNoteAddon(obj);   // slot 12 (register with the manager) is ours now too
    #undef DEOI_STEP
}

void LocNoteAddon(void* obj);            // see "DLC SUBTITLES" -- records the addon instance
static bool g_noSubs = false;            // cfg DLC_NO_SUBTITLES
// cleared by ResetPerWorldState: a rebuilt world has a rebuilt LocalizationPackage
static uint32_t g_locMergedPkg = 0;      // the live package we merged into
static uint32_t g_locMergedCnt = 0;      // and the count we left it at

// DLCLocalizationAddon (0x4CF9455E), slot 2. Same shape as DLCExtraOasisInfoAddon: PS3 descriptor
// 0x147cdf8 (20 bytes, parent DLCAddon; serialized field fl=0x02000201, fth=0xEC8671D9
// SuppPackagesHandle, tr=0x0A9E0000 at +8; the second field is runtime-only) -> ctor sub_A69F60,
// vtable 0x013110C8, slot 3 = sub_AB2830:
//     nullsub_1(this)                      parent, zero bytes
//     u32 count -> DArray at +8 (pointer elements)
//     count x sub_1396D8(stream, 0xEC8671D9, SuppPackagesHandle::Deserialize, slot, ti)
// Retail sub_9C3540:
//     sub_517790(-326733351, sub_99FAA0, *(this+2) + 4*i, off_EBC890)
// (-326733351 = 0xEC8671D9; sub_99FAA0 = SuppPackagesHandle::Deserialize).
static const uintptr_t ADDR_SUPPPKG_DESER = EXE(0x0099FAA0);  // SuppPackagesHandle::Deserialize
static int g_dlocCount = 0;

extern "C" void __fastcall DlcLocalizationAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_dlocCount < 3);
    if (trace) ++g_dlocCount;
    bool ok = true;
    uint32_t ti = 0;
    void* start = CursorOf(stream);

    #define DLOC_STEP(label, expr)                                                             \
        if (ok) { __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCLocalizationAddon FAULT at %s (code %08X)",                \
                          label, GetExceptionCode()); } }

    uint32_t n = 0;
    DLOC_STEP("count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n > 65536) { Log("[dlc] DLCLocalizationAddon: implausible count %u", n); ok = false; }
    if (ok && n) {
        void** slots = reinterpret_cast<void**>(MakeDArray(o, 8, n, 4,
                                                           "DLCLocalizationAddon SuppPackagesHandle"));
        void* scratch = nullptr;
        for (uint32_t i = 0; ok && i < n; ++i) {
            void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
            if (!slots) scratch = nullptr;
            DLOC_STEP("SuppPackagesHandle",
                      reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_517790)(
                          stream, 0xEC8671D9u, reinterpret_cast<void*>(ADDR_SUPPPKG_DESER),
                          dest, &ti));
        }
    }
    if (trace) Log("[dlc] DLCLocalizationAddon: done, %u handle(s), %d bytes consumed, ok=%d",
                   n, static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                       reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
    if (ok) LocNoteAddon(obj);     // the subtitle apply needs this object (slot 12 is ours now)
    #undef DLOC_STEP
}

// DLCCreditsAddon (0xA7FE6E4F), slot 2. PS3 descriptor 0x147cac0 (16 bytes, parent DLCAddon, one
// field fl=0x02000001, fth=0x1B6D6BC8, tr=0x0E1E0000 at +8) -> ctor sub_A52A10, vtable 0x013111B8,
// slot 3 = sub_AB80B8:
//     nullsub_1(this)                                  parent, zero bytes
//     u32 count -> DArray at +8
//     count x sub_13C928(stream, 0x1B6D6BC8, elem, ti) 4-byte uids
// Same uid-array kind as DLCBehaviorAddon's ActionBlock arrays: sub_517890 per seeded element.
static int g_dcaCount = 0;
void CreditsNoteAddon(void* obj);       // world_state.inc: the credits screen reads this addon's list

extern "C" void __fastcall DlcCreditsAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_dcaCount < 3);
    if (trace) ++g_dcaCount;
    bool ok = true;
    uint32_t ti = 0;
    void* start = CursorOf(stream);

    #define DCA_STEP(label, expr)                                                              \
        if (ok) { __try { expr; }                                                              \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                       \
                      ok = false;                                                              \
                      Log("[dlc] DLCCreditsAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    uint32_t n = 0;
    DCA_STEP("count", reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
    if (ok && n > 65536) { Log("[dlc] DLCCreditsAddon: implausible count %u", n); ok = false; }
    if (ok && n) {
        void* buf = MakeDArray(o, 8, n, 4, "DLCCreditsAddon uid list");
        void* scratch = nullptr;
        for (uint32_t i = 0; ok && i < n; ++i) {
            void* dest = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + i * 4)
                             : static_cast<void*>(&scratch);
            SeedRefSlot(dest);
            DCA_STEP("credits uid",
                     reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(stream, 0x1B6D6BC8u, dest, &ti));
        }
    }
    if (ok) CreditsNoteAddon(obj);
    if (trace) Log("[dlc] DLCCreditsAddon: done, %u uid(s), %d bytes consumed, ok=%d",
                   n, static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                       reinterpret_cast<uint8_t*>(start)), ok ? 1 : 0);
    #undef DCA_STEP
}

// DuelPackAddon (0x44E9940B) and the four DLC-only classes it uses. 2800 bytes; the first 1836 are
// a retail DuelPack (PC descriptor 0xE89420, size 1836). PS3 wire order (slot 3 = sub_589220, ctor
// sub_5B1668 -> vtable 0x012F6500):
//     sub_5879E0(this)                                  DuelPack parent
//     5 x embedded AIDataDifficultySettingsAddon        at +2780,+2784,+2788,+2792,+2796
//     in-place embedded ChargeAction                    at +1836
//     in-place embedded ShapeShift                      at +2624
//     u32 count -> DArray +2740, count x reference helper (StruggleActionAddon)
//     u32 count -> DArray +2760, count x reference helper (StruggleActionAddon)
// PS3's two embedded readers (sub_139DE8 with an explicit function, sub_1399A8 through the object's
// slot 3) consume the same bytes, so both map onto PC's sub_473CA0 with the function passed
// explicitly. ChargeAction, ShapeShift, AIDataDifficultySettingsAddon and StruggleActionAddon do
// not exist in the PC exe; DuelPack, DuelAction, DuelAttackData and BaseDuelPack are retail.

// one embedded object ([uid][typehash] header + body); sub_473CA0 calls `fn` itself
static void ReadEmbeddedInPlace(void* stream, uint32_t typeHash, uintptr_t fn, void* dest) {
    uint32_t ti = 0;
    reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_473CA0)(
        stream, typeHash, reinterpret_cast<void*>(fn), dest, &ti);
}

// DuelAction::Deserialize (sub_83B3B0) dispatches through the vtable of its sub-object at +12, which
// only the DuelAction ctor installs (sub_8012A0 sets *obj and obj[3]). PS3's ChargeAction/ShapeShift
// ctors build their embedded DuelActions; ours are zeroed, so each is constructed in place first.
// sub_8012A0 is __cdecl(obj, arg1, arg2).
static const uintptr_t ADDR_DUELACTION_CTOR = EXE(0x008012A0);
typedef void* (__cdecl* DuelActionCtorFn)(void* obj, int a2, int a3);

static void ConstructDuelAction(void* dest) {
    __try {
        reinterpret_cast<DuelActionCtorFn>(ADDR_DUELACTION_CTOR)(dest, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] DuelAction ctor at %p threw (code %08X)", dest, GetExceptionCode());
    }
}

static void ReadDuelAction(void* stream, void* dest) {
    ConstructDuelAction(dest);
    ReadEmbeddedInPlace(stream, 0xEB50E97Fu, ADDR_DUELACTION_DESER, dest);
}

// AIDataDifficultySettingsAddon (0xDD844BA4), 4 bytes. PS3 sub_580098: the zero-byte sub_146E60
// preamble, then one u32 into this+0 (12 bytes per embedded block on the wire).
extern "C" void __fastcall AIDataDifficultySettingsDeserialize(void* obj, void* /*edx*/, void* stream) {
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, obj, 1);
}

// AttackByEnemy (0xD357417D), 12 bytes. Descriptor 0x1426908: TargetNPCSubType (enum, +0) and Attack
// (uid -> DuelAttackData, +8) are serialized; TargetDuelPack (+4, fl=0) is runtime-only.
extern "C" void __fastcall AttackByEnemyDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    uint32_t ti = 0;
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 0, 1);
    SeedRefSlot(o + 8);
    reinterpret_cast<ReadUidFn>(ADDR_SUB_517890)(stream, 0x51A14FC8u, o + 8, &ti);
}

// ShapeShift (0x5CEA7B3A), 116 bytes. PS3 sub_580148: three in-place DuelActions (0xEB50E97F) at +4,
// +40, +76 (stride 36), then a float at +112.
extern "C" void __fastcall ShapeShiftDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    for (uint32_t off = 4; off <= 76; off += 36)
        ReadDuelAction(stream, o + off);
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 112, 1);
}

// StruggleActionAddon (0x326FB7E9), 44 bytes. Descriptor 0x1426c80: IngredientType (enum, +4), then
// an in-place DuelAction at +8. Reached through the reference helper (the engine constructs it and
// calls slot 2), so it is installed in the vtable table.
extern "C" void __fastcall StruggleActionAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 4, 1);
    ReadDuelAction(stream, o + 8);
}

// ChargeAction (0xC44DB2E8), 788 bytes, 29 fields. PS3 sub_580218:
//     19 x in-place DuelAction at +4 .. +652, stride 36 (AttackerIntroTransition and friends)
//     QuickStepTime      tr=0x051E0000 at +688   u32 count then count raw dwords
//     QuickStepTimeWeak  tr=0x051E0000 at +712   (PS3 bulk-copies with sub_F23C8)
//     7 floats at +736 .. +760
//     Attacks tr=0x0A9E0000 at +764              u32 count then count x allocate-and-store AttackByEnemy
static int g_chargeCount = 0;

extern "C" void __fastcall ChargeActionDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    uint32_t ti = 0;

    for (uint32_t off = 4; off <= 652; off += 36)
        ReadDuelAction(stream, o + off);

    // the two bulk dword arrays: plain values, no seeding
    static const uint32_t kBulk[2] = { 688, 712 };
    for (int a = 0; a < 2; ++a) {
        uint32_t n = 0;
        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1);
        if (n > 65536) { Log("[dlc] ChargeAction: implausible bulk count %u", n); return; }
        if (!n) continue;
        void* buf = MakeDArray(o, kBulk[a], n, 4, "ChargeAction bulk");
        uint32_t scratch[64];
        uint32_t left = n, at = 0;
        while (left) {
            uint32_t chunk = (left > 64) ? 64 : left;
            void* dst = buf ? static_cast<void*>(reinterpret_cast<uint8_t*>(buf) + at * 4)
                            : static_cast<void*>(scratch);
            reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, dst, static_cast<int>(chunk));
            left -= chunk; at += chunk;
        }
    }

    for (uint32_t off = 736; off <= 760; off += 4)
        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + off, 1);

    uint32_t na = 0;
    reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &na, 1);
    if (na > 65536) { Log("[dlc] ChargeAction: implausible Attacks count %u", na); return; }
    if (na) {
        void** slots = reinterpret_cast<void**>(MakeDArray(o, 764, na, 4, "ChargeAction Attacks"));
        void* scratch = nullptr;
        for (uint32_t i = 0; i < na; ++i) {
            void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
            if (!slots) scratch = nullptr;
            reinterpret_cast<ReadEmbeddedFn>(ADDR_SUB_517790)(
                stream, 0xD357417Du, reinterpret_cast<void*>(&AttackByEnemyDeserialize),
                dest, &ti);
        }
    }
    if (g_chargeCount < 3) {
        ++g_chargeCount;
        Log("[dlc]   ChargeAction: %u attack(s), cursor=%p", na, CursorOf(stream));
    }
}

// DuelPackAddon (0x44E9940B)
static int g_dpaCount = 0;

// every DuelPackAddon, in deserialization order (sub_534F20 never finds DLC-only objects by uid)
static void* g_duelPacks[16] = {0};
static int   g_duelPackN = 0;
// the vptr a constructed DuelPackAddon carries; the struggle port checks a record's pack
// (record+0x248) against it before reading StruggleAtt/StruggleDef (a plain DuelPack, vtable
// 0xD6D204, is 1836 bytes)
static void* g_dpaVptr = nullptr;

extern "C" void __fastcall DuelPackAddonDeserialize(void* obj, void* /*edx*/, void* stream) {
    if (obj && !g_dpaVptr && !IsBadReadPtr(obj, 4)) {
        g_dpaVptr = *reinterpret_cast<void**>(obj);
        Log("[duel] DuelPackAddon object vptr=%p (registered table %p, DuelPack 00D6D204)",
            g_dpaVptr, g_duelPackAddonVtable);
    }
    if (g_duelPackN < 16) {
        bool seen = false;
        for (int i = 0; i < g_duelPackN; ++i) if (g_duelPacks[i] == obj) seen = true;
        if (!seen) {
            g_duelPacks[g_duelPackN++] = obj;
            Log("[duel] captured DuelPackAddon #%d obj=%p", g_duelPackN - 1, obj);
        }
    }
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    bool trace = (g_dpaCount < 3);
    if (trace) ++g_dpaCount;
    bool ok = true;
    uint32_t ti = 0;
    void* start = CursorOf(stream);
    // Not validated against the stream's end pointer (+20): resources up to 46307 bytes span several
    // 32 KB blocks, and sub_4F08F0 resets the cursor to each block start, so +20 is a block boundary.

    #define DPA_STEP(label, expr)                                                                \
        if (ok) { if (trace) Log("[dlc] DuelPackAddon: %s (cursor=%p)", label, CursorOf(stream)); \
                  __try { expr; }                                                                \
                  __except (EXCEPTION_EXECUTE_HANDLER) {                                         \
                      ok = false;                                                                \
                      Log("[dlc] DuelPackAddon FAULT at %s (code %08X)", label, GetExceptionCode()); } }

    // the 1836-byte DuelPack part goes to the engine's own deserializer
    __try {
        reinterpret_cast<DeserFn>(ADDR_DUELPACK_DESER)(obj, stream);
    } __except (FaultFilter(GetExceptionInformation())) {
        ok = false;
        Log("[dlc] DuelPackAddon FAULT in DuelPack::Deserialize at %08x (%s %08x), cursor=%p,"
            " %d bytes in", g_faultAt, g_faultKind == 1 ? "write" : "read", g_faultAddr,
            CursorOf(stream),
            static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                             reinterpret_cast<uint8_t*>(start)));
    }

    for (uint32_t i = 0; ok && i < 5; ++i)
        DPA_STEP("AIDataDifficultySettings",
                 ReadEmbeddedInPlace(stream, 0xDD844BA4u,
                                     reinterpret_cast<uintptr_t>(&AIDataDifficultySettingsDeserialize),
                                     o + 2780 + i * 4));

    DPA_STEP("ChargeAction @+1836",
             ReadEmbeddedInPlace(stream, 0xC44DB2E8u,
                                 reinterpret_cast<uintptr_t>(&ChargeActionDeserialize), o + 1836));
    DPA_STEP("ShapeShift @+2624",
             ReadEmbeddedInPlace(stream, 0x5CEA7B3Au,
                                 reinterpret_cast<uintptr_t>(&ShapeShiftDeserialize), o + 2624));

    static const uint32_t kStruggle[2] = { 2740, 2760 };
    for (int a = 0; ok && a < 2; ++a) {
        uint32_t n = 0;
        DPA_STEP("StruggleActionAddon count",
                 reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, &n, 1));
        if (ok && n > 65536) { Log("[dlc] DuelPackAddon: implausible struggle count %u", n); ok = false; }
        if (ok && n) {
            void** slots = reinterpret_cast<void**>(
                MakeDArray(o, kStruggle[a], n, 4, "DuelPackAddon StruggleActionAddon"));
            void* scratch = nullptr;
            for (uint32_t i = 0; ok && i < n; ++i) {
                // reference-helper slots must be zero: sub_515B50 reuses a non-null *dest
                void* dest = slots ? static_cast<void*>(slots + i) : static_cast<void*>(&scratch);
                if (!slots) scratch = nullptr;
                DPA_STEP("StruggleActionAddon element",
                         reinterpret_cast<ReadRefHelperFn>(ADDR_SUB_517640)(stream, dest, &ti));
            }
        }
    }

    {   // ALIGNMENT PROOF, for every pack (the byte-count below only works for one-block resources).
        // Read last are the ShapeShift tail float and the two struggle lists; the charge floats and Attacks
        // count are in the middle, so matching the authored values shows the whole resource was walked:
        //   Prince        0.25 5 6.25 3 0.7 1.5 2   tail 0.1  struggle (2,2)  attacks 4
        //   Lover         0.25 5 6.25 3 0.5 1.5 2   tail 0.1  struggle (0,0)  attacks 0
        //   Hunter        0.25 0.5 6.25 3 0.5 1.5 2 tail 0.1  struggle (0,0)  attacks 1
        //   BigDefense    0.25 1 6.25 2 0.5 1.5 2   tail 0.1  struggle (0,0)  attacks 1
        //   MourningKing  0.25 0.5 6.25 3 0.5 1.5 2 tail 0.1  struggle (2,2)  attacks 1
        //   MonsterX      0.25 1 6.25 3 0.5 1.5 2   tail 0.1  struggle (0,0)  attacks 1
        float t[7] = {0,0,0,0,0,0,0}, tail = -1.0f;
        uint32_t sn0 = 0, sn1 = 0, na = 0;
        __try {
            for (int i = 0; i < 7; ++i) t[i] = *reinterpret_cast<float*>(o + 2572 + 4 * i);
            tail = *reinterpret_cast<float*>(o + 2736);
            sn0  = *reinterpret_cast<uint32_t*>(o + 2744) & 0x3FFF;
            sn1  = *reinterpret_cast<uint32_t*>(o + 2764) & 0x3FFF;
            na   = *reinterpret_cast<uint32_t*>(o + 2604) & 0x3FFF;
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
        Log("[duel] pack #%d verify: tuning %.2f %.2f %.2f %.2f %.2f %.2f %.2f | tail %.2f | "
            "struggle (%u,%u) | attacks %u | ok=%d",
            g_duelPackN - 1, t[0], t[1], t[2], t[3], t[4], t[5], t[6], tail, sn0, sn1, na, ok ? 1 : 0);
    }
    if (trace) Log("[dlc] DuelPackAddon: done, %d bytes consumed, cursor=%p ok=%d",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream), ok ? 1 : 0);
    #undef DPA_STEP
}

// EnableGraphRuleExecution2 (0x66EEAEBE), slot 2. PS3 descriptor 0x147df08 (104 bytes, parent
// EnableGraphRuleExecution 0xE7FF04CE, one field AutoStop, a byte) -> ctor sub_A58918 (parent ctor
// sub_A52348, vtable 0x01310C50, byte at +104 defaults to 1). Slot 3 = sub_AD0C78:
//     sub_AD0BA0(this)          parent Deserialize
//     one byte                  AutoStop
// PC parent (retail): EnableGraphRuleExecution, descriptor 0xE97E00, ctor sub_864170
// (__cdecl(obj,0,0), vtable 0xD76260, seeds +88/+92 with sub_513B60), Deserialize = slot 2
// sub_869950.
//
// Shared helper for thin "2" subclasses: the parent's Deserialize, then one trailing scalar. The
// parent ctor must run over the object first (kDlcParentCtors).
static void DeserializeParentPlusScalar(void* obj, void* stream, uintptr_t parentDeser,
                                        uint32_t off, uint32_t width, const char* what) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    __try {
        reinterpret_cast<DeserFn>(parentDeser)(obj, stream);
        if (width == 1)
            reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + off, nullptr, 1);
        else
            reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + off, 1);
    } __except (FaultFilter(GetExceptionInformation())) {
        Log("[dlc] %s FAULT at %08x (%s %08x)", what, g_faultAt,
            g_faultKind == 1 ? "write" : "read", g_faultAddr);
    }
}

// forward declaration (defined with the charge code)
static bool ChargeReadU32(uint32_t addr, uint32_t* out);

static const uintptr_t ADDR_EGRE_DESER = EXE(0x00869950);   // EnableGraphRuleExecution::Deserialize
static int g_egr2Count = 0;

// EnableGraphRuleExecution2 slots 13 and 14, ported from X360. The parent-seeded vtable has the base
// Execute in slot 13 and nullsub_3 in slot 14.
//
// X360 sub_8218A720 (slot 13, Execute):
//     if (*(BYTE *)(this + 104)) {
//         rule = <resolve this+88 then this+92>;
//         if (rule) *(BYTE *)(this + 105) = (*(BYTE *)(rule + 28) & 8) != 0;   // save
//     }
//     return sub_8218A6A0(this);                   // base Execute
//
// X360 sub_8218A780 (slot 14, OnExit; the base's is nullsub):
//     if (*(BYTE *)(this + 104)) {
//         rule = <same resolve>;
//         if (rule) return sub_823E0FB8(rule, *(BYTE *)(this + 105));          // restore
//     }
//
// "Enable rule X while my conditions hold, put it back when they stop." Execute runs on the rising
// edge, OnExit on the falling one.
//
// The builds flip different bits:
//     X360 sub_823E0FB8:  *(BYTE *)(rule + 28) = (8  * v) & 8  | old & 0xF7    -> bit 3, Enabled
//     PC   sub_9642D0:    *(BYTE *)(rule + 28) ^= ((old ^ (16 * v)) & 0x10)    -> bit 4, RuntimeEnabled
// (both builds' IGraphRule field tables agree that bit 3 = Enabled, bit 4 = RuntimeEnabled). The DLC
// authors gated rules as Enabled=1 / RuntimeEnabled=0 (2 of 96 merged rules), so we chain to PC's
// base and save/restore bit 4.
static const uintptr_t ADDR_EGRE_EXECUTE  = EXE(0x00846090);   // EnableGraphRuleExecution::Execute
static const uintptr_t ADDR_SET_RULE_RTEN = EXE(0x009642D0);   // SetRuleRuntimeEnabled(rule, bool)
static const uint32_t  RULE_RUNTIME_MASK  = 0x10;         // bit 4 at rule + 0x1C

static int g_egr2Fired = 0, g_egr2Exited = 0;

// the same two-step walk as PC's sub_846090: this+88 -> graph, this+92 -> rule; 0 unless both resolve
static uint32_t Egre2TargetRule(uint32_t self) {
    uint32_t ref = 0, fl = 0, obj = 0, rule = 0;
    if (!ChargeReadU32(self + 88, &ref) || !ref) return 0;
    if (!ChargeReadU32(ref + 8, &fl) || !(fl & 0x10000000)) return 0;
    if (!ChargeReadU32(ref, &obj) || !obj) return 0;
    if (!ChargeReadU32(self + 92, &ref) || !ref) return 0;
    if (!ChargeReadU32(ref + 8, &fl) || !(fl & 0x10000000)) return 0;
    if (!ChargeReadU32(ref, &rule) || !rule) return 0;
    if (IsBadReadPtr(reinterpret_cast<void*>(rule), 32)) return 0;
    return rule;
}

extern "C" void __fastcall EnableGraphRuleExecution2Execute(void* obj, void* /*edx*/) {
    const uint32_t self = reinterpret_cast<uint32_t>(obj);
    uint32_t rule = 0, before = 0;
    uint8_t remember = 0;
    __try { remember = *reinterpret_cast<uint8_t*>(self + 104); }
    __except (EXCEPTION_EXECUTE_HANDLER) { remember = 0; }
    if (remember) {
        rule = Egre2TargetRule(self);
        if (rule && ChargeReadU32(rule + 0x1C, &before)) {
            __try {
                *reinterpret_cast<uint8_t*>(self + 105) =
                    ((before & RULE_RUNTIME_MASK) != 0) ? 1 : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    __try {
        reinterpret_cast<void (__thiscall*)(void*)>(ADDR_EGRE_EXECUTE)(obj);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[rules] EnableGraphRuleExecution2::Execute -- base sub_846090 FAULTED %08X",
            GetExceptionCode());
        return;
    }
    if (g_egr2Fired < 24) {
        ++g_egr2Fired;
        uint32_t after = 0, mode = 0;
        ChargeReadU32(self + 96, &mode);
        if (rule) ChargeReadU32(rule + 0x1C, &after);
        Log("[rules] *** EnableGraphRuleExecution2::Execute exec=%08x mode=%u remember=%u "
            "target rule=%08x bits %08x -> %08x (RuntimeEnabled %u -> %u), saved=%u ***",
            self, mode, remember, rule, before, after,
            (before & RULE_RUNTIME_MASK) ? 1 : 0, (after & RULE_RUNTIME_MASK) ? 1 : 0,
            remember ? ((before & RULE_RUNTIME_MASK) ? 1 : 0) : 0);
    }
}

extern "C" void __fastcall EnableGraphRuleExecution2OnExit(void* obj, void* /*edx*/) {
    const uint32_t self = reinterpret_cast<uint32_t>(obj);
    uint8_t remember = 0, saved = 0;
    __try {
        remember = *reinterpret_cast<uint8_t*>(self + 104);
        saved    = *reinterpret_cast<uint8_t*>(self + 105);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!remember) return;                       // the base's slot 14 is a no-op; so are we
    uint32_t rule = Egre2TargetRule(self);
    if (!rule) return;
    uint32_t before = 0, after = 0;
    ChargeReadU32(rule + 0x1C, &before);
    __try {
        reinterpret_cast<void (__thiscall*)(uint32_t, char)>(ADDR_SET_RULE_RTEN)(
            rule, static_cast<char>(saved ? 1 : 0));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[rules] EnableGraphRuleExecution2::OnExit -- sub_9642D0 FAULTED %08X",
            GetExceptionCode());
        return;
    }
    if (g_egr2Exited < 24) {
        ++g_egr2Exited;
        ChargeReadU32(rule + 0x1C, &after);
        Log("[rules] *** EnableGraphRuleExecution2::OnExit exec=%08x target rule=%08x RESTORED to "
            "saved=%u -- bits %08x -> %08x ***", self, rule, saved, before, after);
    }
}

extern "C" void __fastcall EnableGraphRuleExecution2Deserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_egr2Count < 3);
    if (trace) ++g_egr2Count;
    void* start = CursorOf(stream);
    // X360's ctor sets +104 = 1 (remember-and-restore) and +105 = 0; ours comes from the parent's ctor,
    // so seed them; the stream then overwrites +104
    __try {
        *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(obj) + 104) = 1;
        *reinterpret_cast<uint8_t*>(reinterpret_cast<uint8_t*>(obj) + 105) = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    // offset 104 (X360 descriptor 0x68), right after the 104-byte parent; Execute reads +104 and saves
    // to +105
    DeserializeParentPlusScalar(obj, stream, ADDR_EGRE_DESER, 104, 1, "EnableGraphRuleExecution2");
    if (trace) Log("[dlc] EnableGraphRuleExecution2: done, %d bytes consumed, cursor=%p",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream));
}

// The IRuleCondition (0x5F45D02D) family: every DLC PopAchievement* class. PS3 descriptor 0x1448e18
// (PopAchievementTheBestOffenceIsGoodDefence) -> ctor sub_81A160 -> vtable 0x012FF7C8 -> slot 3 =
// sub_4CE730, a forwarder to sub_324A50, IRuleCondition's own Deserialize: two bytes, into this+4
// and this+5. Subclasses add a tail after it (e.g. sub_4759C0). Of the ten registered, two have one:
//     PopAchievementIOnlyNeedAHandOrTen  MaxSaveMeCount  tr=0x00030000 (byte) at +7
//     PopAchievementNoTimeToWaste        TimeInSeconds   tr=0x00070000 (u32)  at +8
// These are nested objects, so a wrong byte count would desync without tripping a count guard.
static int g_ruleCondCount = 0;

static void RuleConditionBase(uint8_t* o, void* stream) {
    reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 4, nullptr, 1);
    reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 5, nullptr, 1);
}

extern "C" void __fastcall IRuleConditionDeserialize(void* obj, void* /*edx*/, void* stream) {
    __try { RuleConditionBase(reinterpret_cast<uint8_t*>(obj), stream); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] IRuleCondition FAULT (code %08X)", GetExceptionCode());
    }
    if (g_ruleCondCount < 3) { ++g_ruleCondCount; Log("[dlc] IRuleCondition: 2 bytes"); }
}

extern "C" void __fastcall RuleCondPlusByteDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    __try {
        RuleConditionBase(o, stream);
        reinterpret_cast<ReadNFn>(ADDR_SUB_40CF60)(stream, o + 7, nullptr, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] IRuleCondition+byte FAULT (code %08X)", GetExceptionCode());
    }
}

extern "C" void __fastcall RuleCondPlusDwordDeserialize(void* obj, void* /*edx*/, void* stream) {
    uint8_t* o = reinterpret_cast<uint8_t*>(obj);
    __try {
        RuleConditionBase(o, stream);
        reinterpret_cast<ReadCountFn>(ADDR_SUB_40C070)(stream, o + 8, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] IRuleCondition+dword FAULT (code %08X)", GetExceptionCode());
    }
}

// variant: 0 = base only, 1 = extra byte at +7, 2 = extra u32 at +8
struct RuleCondEntry { uint32_t hash; int variant; const char* name; };
static const RuleCondEntry kRuleConds[] = {
    { 0x522CB8FEu, 0, "PopAchievementBornDead" },
    { 0x747CBE0Eu, 0, "PopAchievementBouncingFromHereToThere" },
    { 0xACCEA586u, 0, "PopAchievementChangeOnceThenDie" },
    { 0x2764F7C0u, 0, "PopAchievementCollectedAllFrescos" },
    { 0x576C53B5u, 0, "PopAchievementCollectedFirstFresco" },
    { 0x2756F2B1u, 1, "PopAchievementIOnlyNeedAHandOrTen" },
    { 0x532C1ED1u, 0, "PopAchievementLeavingTheStorm" },
    { 0xD12E2A4Fu, 2, "PopAchievementNoTimeToWaste" },
    { 0xAF568EE6u, 0, "PopAchievementTheBestOffenceIsGoodDefence" },
    { 0xDE75A0B3u, 0, "PopAchievementWhatOnceWasThere" },
};

// PlayVocalizationExecution2 (0xB0625D9A), slot 2. PS3 descriptor 0x1446bd0 (136 bytes, parent
// PlayVocalizationExecution 0xBDAFC86E, one field PlayAsOno, a byte) -> ctor sub_817100 (parent ctor
// sub_C8D308, byte defaults to 1, vtable 0x01300320). Slot 3 = sub_829798:
//     sub_CC7538(this)          parent Deserialize
//     one byte                  PlayAsOno
// PC parent (retail): PlayVocalizationExecution, descriptor 0xEA1480, ctor sub_8C0750
// (__cdecl(obj,0,0); 0x8C2C70 is only the allocator), vtable 0xD7B0F8, Deserialize = slot 2
// sub_90AD70.
static const uintptr_t ADDR_PVX_DESER = EXE(0x0090AD70);   // PlayVocalizationExecution::Deserialize
static int g_pvx2Count = 0;

extern "C" void __fastcall PlayVocalizationExecution2Deserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_pvx2Count < 3);
    if (trace) ++g_pvx2Count;
    void* start = CursorOf(stream);
    // offset 136 (X360 descriptor 0x88), right after the parent
    DeserializeParentPlusScalar(obj, stream, ADDR_PVX_DESER, 136, 1, "PlayVocalizationExecution2");
    if (trace) Log("[dlc] PlayVocalizationExecution2: done, %d bytes consumed, cursor=%p",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream));
}

// FXPopTargetEntityOperator2 (0xE815C799), slot 2. PS3 descriptor: parent FXPopTargetEntityOperator
// (0xA279DA53), 40 bytes, one serialized field KeepRunningWhenNoTarget (byte) at +0x24. PC parent
// (retail): descriptor 0xE8BF70, 36 bytes, ctor sub_7EE6F0 -> sub_7E5A80 (vtable 0xD6BD30), slot 2 =
// sub_7D2D20. It sits in FX_DLC_ShapeShifter_Loop's MetaOperator.Operators[]; a zero-byte
// Deserialize desynced the next element header (crash at 0x515BD3).
static const uintptr_t ADDR_FXPOPTEO_DESER = EXE(0x007D2D20);   // FXPopTargetEntityOperator::Deserialize
static int g_fxPopTeo2Count = 0;

extern "C" void __fastcall FXPopTargetEntityOperator2Deserialize(void* obj, void* /*edx*/, void* stream) {
    bool trace = (g_fxPopTeo2Count < 3);
    if (trace) ++g_fxPopTeo2Count;
    void* start = CursorOf(stream);
    DeserializeParentPlusScalar(obj, stream, ADDR_FXPOPTEO_DESER, 0x24, 1,
                                "FXPopTargetEntityOperator2");
    {   // DIAGNOSTIC (read-only): every op2 object, to match against [fxcmp] mode-4 lines
        static int n = 0;
        if (n++ < 120 && obj && !IsBadReadPtr(obj, 40)) {
            uint8_t* o = reinterpret_cast<uint8_t*>(obj);
            Log("[fxcmp] op2 loaded obj=%p vt=%08x mode=%u keepRunning=%u", obj,
                *reinterpret_cast<uint32_t*>(o), *reinterpret_cast<uint32_t*>(o + 32), o[36]);
            __try {   // the is-a interval the effect code tests (sub_96A8C0: desc+100/+102 inside *off_EB8838's)
                typedef uint32_t (__thiscall* DescFn)(void*);
                void** vt = *reinterpret_cast<void***>(obj);
                const uint32_t d = reinterpret_cast<DescFn>(vt[5])(obj);
                const uint32_t base = *reinterpret_cast<uint32_t*>(EXE(0x00EB8838));
                const uint32_t pop = *reinterpret_cast<uint32_t*>(EXE(0x00E8660C));
                Log("[fxcmp]   op2 desc=%08x interval [%u,%u] | FXTargetEntityOperator desc=%08x [%u,%u] | "
                    "FXPopTargetEntityOperator desc=%08x [%u,%u]",
                    d, d ? *reinterpret_cast<uint16_t*>(d + 100) : 0, d ? *reinterpret_cast<uint16_t*>(d + 102) : 0,
                    base, base ? *reinterpret_cast<uint16_t*>(base + 100) : 0, base ? *reinterpret_cast<uint16_t*>(base + 102) : 0,
                    pop, pop ? *reinterpret_cast<uint16_t*>(pop + 100) : 0, pop ? *reinterpret_cast<uint16_t*>(pop + 102) : 0);
            } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[fxcmp]   op2 descriptor read faulted"); }
        }
    }
    if (trace) Log("[dlc] FXPopTargetEntityOperator2: done, %d bytes consumed, cursor=%p",
                   static_cast<int>(reinterpret_cast<uint8_t*>(CursorOf(stream)) -
                                    reinterpret_cast<uint8_t*>(start)), CursorOf(stream));
}

// Diagnostic, read-only: FX_DLC_ShapeShifter_Loop's FXPopTargetEntityOperator2 (mode 4 = the fight's
// current enemy, KeepRunningWhenNoTarget=1) when its target goes:
//   [fxloop] GET   operator GetTarget (slot 16, PC sub_7E2EC0): first result and every change
//   [fxloop] HAS   target-entity instance HasTarget (vtable 0xD8A3F8 slot 16, sub_96A8C0) for
//                  instances with an FXPopTargetEntityOperator2: first result and every change
//   [fxloop] DTOR  that instance destroyed (instance slot 0, 0x9A41F0)
// The wrappers call the original and return its result.
static void** g_fxl_op2Vt = nullptr;
struct FxlTrack { uint32_t obj; int32_t last; };
static FxlTrack g_fxlGet[64];
static FxlTrack g_fxlHas[64];
static int g_fxlLines = 0;
