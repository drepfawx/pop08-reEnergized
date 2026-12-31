extern "C" void __cdecl LogNullVtable(uint8_t* dest, uintptr_t ret) {
    static int shown = 0;
    if (shown >= 12) return;
    __try {
        // hot path (every embedded object): test the common case first
        if (dest && *reinterpret_cast<uint32_t*>(dest) != 0) return;   // normal: a real vtable
        if (!dest) { ++shown; Log("[dlc] sub_473C00: dest is null, ret=%08x", ret); return; }
        ++shown;
        Log("[dlc] *** NULL VTABLE at dest=%p (ret=%08x)  dwords: %08x %08x %08x %08x",
            dest, ret,
            *reinterpret_cast<uint32_t*>(dest), *reinterpret_cast<uint32_t*>(dest + 4),
            *reinterpret_cast<uint32_t*>(dest + 8), *reinterpret_cast<uint32_t*>(dest + 12));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] LogNullVtable threw (code %08X)", GetExceptionCode());
    }
}

__declspec(naked) void Sub473C00Hook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        push eax
        mov eax, [esp+44]           // dest (a2); esp shifted by the push above
        push eax
        call LogNullVtable
        add esp, 8
        popfd
        popad
        push ebp                    // displaced prologue
        push esi
        mov esi, ecx
        mov eax, [esi+16]
        jmp [g_resume473C00]
    }
}

// Diagnostic: DirectSound fill sub_CB1330(this, src, numBytes): Lock (vtable +44, two segments),
// memcpy in chunks of at most 0x10480, Unlock (+76). sub_C96950 takes numBytes from the sound
// descriptor and src from soundDataTable[a4[18]].ptr + offset. Logs every fill whose source runs past
// its committed region (VirtualQuery), the condition the memcpy faults on (0xB1BC2D).
static uintptr_t g_resumeCB1330 = EXE(0x00CB1336);   // 83 EC 14 8B 41 68 = 6 displaced bytes

static int g_nullFillCount2 = 0;

// Play attempt on a BAO whose audio is not resident. First 8 in full, then every 200th. `desc` is
// sub_C96950's sound descriptor (ebx at the call; +0x48 indexes the BAO table), logged raw.
extern "C" void __cdecl LogNullSoundFill(uint32_t byteCount, uint32_t* desc) {
    ++g_nullFillCount2;
    if (g_nullFillCount2 <= 40) {
        Log("[dlc] sound fill SKIPPED: source BAO not resident, %u bytes (occurrence %d)",
            byteCount, g_nullFillCount2);
        __try {
            if (desc && !IsBadReadPtr(desc, 128))
                Log("[dlc]     desc=%p: %08x %08x %08x %08x %08x %08x %08x %08x | %08x %08x %08x %08x %08x %08x %08x %08x"
                    " | %08x %08x %08x %08x %08x %08x %08x %08x | %08x %08x %08x %08x %08x %08x %08x %08x",
                    desc, desc[0], desc[1], desc[2], desc[3], desc[4], desc[5], desc[6], desc[7],
                    desc[8], desc[9], desc[10], desc[11], desc[12], desc[13], desc[14], desc[15],
                    desc[16], desc[17], desc[18], desc[19], desc[20], desc[21], desc[22], desc[23],
                    desc[24], desc[25], desc[26], desc[27], desc[28], desc[29], desc[30], desc[31]);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    else if ((g_nullFillCount2 % 200) == 0)
        Log("[dlc] sound fill SKIPPED: %d occurrences so far", g_nullFillCount2);
}

extern "C" bool __cdecl LogSoundFill(void* self, uint8_t* src, uint32_t count, uintptr_t ret) {
    static int shown = 0, calls = 0;
    ++calls;
    __try {
        if (!src || count == 0) return false;
        uintptr_t curr = reinterpret_cast<uintptr_t>(src);
        uintptr_t need = curr + count;
        bool allCommitted = true;

        while (curr < need) {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(reinterpret_cast<void*>(curr), &mbi, sizeof(mbi))) {
                allCommitted = false;
                break;
            }
            if (mbi.State != MEM_COMMIT ||
                (mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) == 0) {
                allCommitted = false;
                break;
            }
            uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
            if (regionEnd <= curr) {
                allCommitted = false;
                break;
            }
            curr = regionEnd;
        }

        if (allCommitted) return true;          // fine! Entire buffer is committed & readable

        ++shown;
        if (shown <= 16) {
            Log("[dlc] *** SOUND FILL OVERRUN GUARD (call #%d): this=%p src=%p count=%u (0x%x)",
                calls, self, src, count, count);
            Log("[dlc]     caller=%08x (ABORTING fill to prevent overrun crash)", ret);
            if (!IsBadReadPtr(self, 64)) {
                uint32_t* w = reinterpret_cast<uint32_t*>(self);
                Log("[dlc]     this[0..7]=%08x %08x %08x %08x %08x %08x %08x %08x",
                    w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7]);
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] LogSoundFill threw (code %08X)", GetExceptionCode());
        return false;
    }
}

__declspec(naked) void SubCB1330Hook() {
    __asm {
        // Null source: sub_C96950 takes the audio straight from the global BAO table without checking
        // that the BAO is resident, so src can be NULL. Return "did not fill" (one silent sound) instead of
        // faulting. Lives in the probe hook because sub_CB1330's first bytes are already redirected here.
        // At entry esp = [ret][a2=src][a3=count]; every return in sub_CB1330 is `retn 8`.
        cmp  dword ptr [esp+4], 0
        jne  haveSource
        pushad
        pushfd
        mov  eax, [esp + 20]        // ebx from the pushad frame = sub_C96950's descriptor
        push eax
        mov  eax, [esp + 36 + 8 + 4] // a3 = byte count, past pushad(32)+pushfd(4)+push(4)
        push eax
        call LogNullSoundFill
        add  esp, 8
        popfd
        popad
        xor  eax, eax
        retn 8
    haveSource:
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        push eax
        mov eax, [esp+48]           // a3 = count   (esp shifted by 4)
        push eax
        mov eax, [esp+48]           // a2 = src     (orig +40, esp shifted by 8)
        push eax
        mov eax, [esp+40]           // ecx (this) from the pushad frame (+28, shifted by 12)
        push eax
        call LogSoundFill
        add esp, 16
        test al, al
        jz abortFill
        popfd
        popad
        sub esp, 20                 // displaced prologue: 83 EC 14
        mov eax, [ecx+0x68]         //                     8B 41 68
        jmp [g_resumeCB1330]
    abortFill:
        popfd
        popad
        xor eax, eax
        retn 8
    }
}

typedef void (*FreeFn_t)(void* ptr, int a2, int a3, int a4);
static FreeFn_t g_EngineFree = reinterpret_cast<FreeFn_t>(EXE(0x00CDE510));

extern "C" void __cdecl SubCB0B00Safe(void* self) {
    if (!self || IsBadWritePtr(self, 28)) return;
    uint32_t* thisPtr = reinterpret_cast<uint32_t*>(self);
    const int offsets[2] = {5, 6};
    for (int i = 0; i < 2; ++i) {
        int offset = offsets[i];
        void* child = reinterpret_cast<void*>(thisPtr[offset]);
        if (child) {
            thisPtr[offset] = 0; // Clear immediately so nobody can double-free
            __try {
                if (!IsBadReadPtr(child, 4)) {
                    void** vtable = *reinterpret_cast<void***>(child);
                    if (!IsBadReadPtr(vtable, 4)) {
                        uintptr_t fn = reinterpret_cast<uintptr_t>(vtable[0]);
                        if (fn >= 0x00401000 && fn <= 0x01100000) {
                            typedef void (__thiscall *DtorFn_t)(void* obj, int flag);
                            reinterpret_cast<DtorFn_t>(fn)(child, 0);
                            g_EngineFree(child, 8, 0, 0);
                        } else {
                            Log("[dlc] AUDIO GUARD: prevented invalid dtor call on %p (offset %d, vtable=%p, fn=%08x)",
                                child, offset, vtable, fn);
                        }
                    } else {
                        Log("[dlc] AUDIO GUARD: prevented invalid vtable dereference on %p (offset %d, vtable=%p)",
                            child, offset, vtable);
                    }
                } else {
                    Log("[dlc] AUDIO GUARD: child pointer %p is bad memory (offset %d)", child, offset);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("[dlc] AUDIO GUARD: exception %08x caught while cleaning up child %p (offset %d)",
                    GetExceptionCode(), child, offset);
            }
        }
    }
}

__declspec(naked) void SubCB0B00Hook() {
    __asm {
        push ecx
        call SubCB0B00Safe
        pop  ecx
        ret
    }
}

// Retail double free in the DirectSound stream-voice builder sub_C965C0 (PC-only backend).
// sub_CB0A70 stores the new buffer in channel+0x18; on a later failure (sub_CB37C0 / sub_CB1890 / the
// Lock) the path at 0xC968E5 destroys and frees it, then sub_C95410 -> sub_CB0B00 destroys
// channel+0x18 again. After the path frees the buffer, channel+0x18 is cleared.
// Displaced: 8B 7C 24 44 (mov edi,[esp+44h] = the channel)  83 C4 18 (add esp,18h).
static uintptr_t g_resumeC96907 = EXE(0x00C96907);

__declspec(naked) void SubC965C0FailHook() {
    __asm {
        mov  edi, [esp+44h]
        add  esp, 18h
        test edi, edi
        jz   done
        mov  dword ptr [edi+18h], 0
    done:
        jmp  [g_resumeC96907]
    }
}

static void PatchC965C0DoubleFree() {
    static const uint8_t kExpect[7] = { 0x8B, 0x7C, 0x24, 0x44, 0x83, 0xC4, 0x18 };
    if (memcmp(reinterpret_cast<void*>(EXE(0x00C96900)), kExpect, 7) != 0) {
        Log("[dlc] sub_C965C0 failure path: unexpected bytes at 00C96900 -- double-free fix not installed");
        return;
    }
    PatchJmp(EXE(0x00C96900), &SubC965C0FailHook, 7, "sub_C965C0 failure path (clear channel+0x18 after freeing the buffer)");
}

// GoDuelData teardown guard (quit crash). sub_50E2B0 -> sub_846B20 -> sub_6556F0 -> sub_655A60 ->
// sub_654740 -> GoDuelData vt[8] (sub_7DBF50) -> sub_51EE80 = element->vt[8]() on a freed element.
// vt[8] releases the elements of the five per-difficulty lists (this+0xC8, stride 0x88, DArray at
// +0x44) and of the list at this+0x64; one element is owned twice in the converted data. This is
// sub_7DBF50 with one check before each release: the element's vt[8] must lie in a loaded image.
// Failures are skipped and logged.
static bool CodeInImage(uint32_t fn) {
    if (!fn) return false;
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!VirtualQuery(reinterpret_cast<void*>(fn), &mbi, sizeof(mbi))) return false;
    return mbi.Type == MEM_IMAGE && (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                                    PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}

static void GddReleaseList(uint32_t gdd, uint32_t dar, int list) {
    uint32_t data = 0, packed = 0;
    if (!ChargeReadU32(dar, &data) || !ChargeReadU32(dar + 4, &packed) || !data) return;
    const uint32_t n = packed & 0x3FFF;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t el = 0, vt = 0, fn = 0;
        if (!ChargeReadU32(data + 4 * i, &el) || !el) continue;
        if (!ChargeReadU32(el, &vt) || !vt || !ChargeReadU32(vt + 32, &fn) || !CodeInImage(fn)) {
            uint32_t w1 = 0, w2 = 0, w3 = 0;
            ChargeReadU32(el + 4, &w1); ChargeReadU32(el + 8, &w2); ChargeReadU32(el + 12, &w3);
            Log("[quit] GoDuelData %08x list %d [%u/%u]: element %08x vt=%08x vt[8]=%08x is not live code "
                "-- NOT released (words %08x %08x %08x)", gdd, list, i, n, el, vt, fn, w1, w2, w3);
            continue;
        }
        __try { reinterpret_cast<void (__thiscall*)(uint32_t)>(fn)(el); }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[quit] GoDuelData %08x list %d [%u]: element %08x vt[8] FAULTED %08X", gdd, list, i, el,
                GetExceptionCode());
        }
    }
}

// Diagnostic, read-only: who shares a GoDuelData per-difficulty element. The clone (sub_806860)
// copies each 0x88-byte block with sub_7FFD30, which deep-copies its list (+0x44) through
// element->vt[4](0, flags). Logs each element once per source block: pointer, class (vt[5] ->
// descriptor +32), vt[4], and the clone's result (equal to the source = shared).
static const char* RtObjClass(uint32_t obj) {
    uint32_t vt = 0, fn = 0;
    if (!obj || !ChargeReadU32(obj, &vt) || !vt || !ChargeReadU32(vt + 20, &fn) || !fn) return "?";
    __try {
        const uint32_t desc = reinterpret_cast<uint32_t (__thiscall*)(uint32_t)>(fn)(obj);
        uint32_t name = 0;
        if (desc && ChargeReadU32(desc + 32, &name) && name && !IsBadReadPtr(reinterpret_cast<void*>(name), 4))
            return reinterpret_cast<const char*>(name);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return "?";
}
static uint8_t* g_gddBlkTramp = nullptr;                    // 53 55 56 57 8B 7C 24 14 + jmp 0x7FFD38
static uint32_t g_gddBlkSeen[64];
static int      g_gddBlkSeenN = 0;
extern "C" void __stdcall GddBlockCloneProbe(uint32_t src, uint32_t dst) {
    for (int i = 0; i < g_gddBlkSeenN; ++i) if (g_gddBlkSeen[i] == src) return;
    if (g_gddBlkSeenN < 64) g_gddBlkSeen[g_gddBlkSeenN++] = src;
    uint32_t sd = 0, sp = 0, dd = 0;
    ChargeReadU32(src + 0x44, &sd); ChargeReadU32(src + 0x48, &sp); if (dst) ChargeReadU32(dst + 0x44, &dd);
    const uint32_t n = sp & 0x3FFF;
    if (!n) return;
    for (uint32_t i = 0; i < n && i < 16; ++i) {
        uint32_t se = 0, de = 0, vt = 0, f4 = 0;
        ChargeReadU32(sd + 4 * i, &se); if (dd) ChargeReadU32(dd + 4 * i, &de);
        if (se) { ChargeReadU32(se, &vt); if (vt) ChargeReadU32(vt + 16, &f4); }
        Log("[gdd] block clone src %08x -> dst %08x [%u/%u]: element %08x \"%s\" vt=%08x vt[4]=%08x -> copy %08x%s",
            src, dst, i, n, se, RtObjClass(se), vt, f4, de, (de && de == se) ? "   *** SHARED ***" : "");
    }
}
__declspec(naked) void GddBlockCloneHook() {
    __asm {
        push ecx                    // src block
        push dword ptr [esp+12]     // a3
        push dword ptr [esp+12]     // a2
        mov  eax, g_gddBlkTramp
        call eax                    // the original, ecx still src; retn 8 -> eax = dst
        pop  ecx
        push eax
        push eax                    // dst
        push ecx                    // src
        call GddBlockCloneProbe
        pop  eax
        ret  8
    }
}

// Owned-list destroy pre-filter. sub_8C0160 = __thiscall(DArray* list, char keep) destroys each
// element (`(**el)(el, 0)`, then free); GoDuelData's destructor (sub_7FFA20) runs it on the same
// lists. Elements whose vt[0] is not live code are logged and nulled first (the original skips
// nulls).
static uintptr_t g_darResume = EXE(0x008C0169);
extern "C" void __stdcall OwnedListPrefilter(uint32_t list) {
    uint32_t data = 0, packed = 0;
    if (!ChargeReadU32(list, &data) || !ChargeReadU32(list + 4, &packed) || !data) return;
    const uint32_t n = packed & 0x3FFF;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t el = 0, vt = 0, fn = 0;
        if (!ChargeReadU32(data + 4 * i, &el) || !el) continue;
        if (ChargeReadU32(el, &vt) && vt && ChargeReadU32(vt, &fn) && CodeInImage(fn)) continue;
        Log("[quit] owned list %08x [%u/%u]: element %08x vt=%08x vt[0]=%08x is not live code -- dropped, "
            "not destroyed again", list, i, n, el, vt, fn);
        __try { *reinterpret_cast<uint32_t*>(data + 4 * i) = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}
__declspec(naked) void OwnedListDestroyHook() {
    __asm {
        pushad
        pushfd
        push ecx
        call OwnedListPrefilter
        popfd
        popad
        push ecx                    // displaced: 51
        mov  eax, [ecx+4]           // displaced: 8B 41 04
        and  eax, 3FFFh             // displaced: 25 FF 3F 00 00
        jmp  dword ptr [g_darResume]
    }
}

extern "C" void __stdcall GoDuelDataUninit(uint32_t gdd) {
    for (int b = 0; b < 5; ++b) GddReleaseList(gdd, gdd + 0xC8 + 0x88 * b + 0x44, b);   // 7DBF54..7DBFA2
    GddReleaseList(gdd, gdd + 0x64, 5);                                                   // 7DBFA5..7DBFD0
    // 7DBFDC: jmp nullsub_3
}

__declspec(naked) void GoDuelDataUninitHook() {
    __asm {
        push ecx
        call GoDuelDataUninit
        ret
    }
}

static void PatchBootProbes() {
    PatchC965C0DoubleFree();
    {   // GoDuelData vt[8] guard (see above): verify sub_7DBF50's head before taking it over
        static const uint8_t kGddHead[10] = { 0x51, 0x55, 0x56, 0x57, 0x8D, 0xB9, 0xC8, 0x00, 0x00, 0x00 };
        if (memcmp(reinterpret_cast<void*>(EXE(0x007DBF50)), kGddHead, 10) == 0)
            PatchJmp(EXE(0x007DBF50), &GoDuelDataUninitHook, 10, "sub_7DBF50 (GoDuelData vt[8], quit guard)");
        else
            Log("[quit] sub_7DBF50: unexpected bytes -- GoDuelData guard not installed");
    }
    {   // owned-list destroy pre-filter (quit crash, second site)
        static const uint8_t kDarHead[9] = { 0x51, 0x8B, 0x41, 0x04, 0x25, 0xFF, 0x3F, 0x00, 0x00 };
        if (memcmp(reinterpret_cast<void*>(EXE(0x008C0160)), kDarHead, 9) == 0)
            PatchJmp(EXE(0x008C0160), &OwnedListDestroyHook, 9, "sub_8C0160 (owned-list destroy, dead-element filter)");
        else
            Log("[quit] sub_8C0160: unexpected bytes -- owned-list filter not installed");
    }
    {   // [gdd] block-clone probe (diagnostic)
        static const uint8_t kBlkHead[8] = { 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x14 };
        if (memcmp(reinterpret_cast<void*>(EXE(0x007FFD30)), kBlkHead, 8) == 0) {
            g_gddBlkTramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE,
                                                               PAGE_EXECUTE_READWRITE));
            if (g_gddBlkTramp) {
                memcpy(g_gddBlkTramp, kBlkHead, 8);
                g_gddBlkTramp[8] = 0xE9;
                *reinterpret_cast<int32_t*>(g_gddBlkTramp + 9) =
                    static_cast<int32_t>(EXE(0x007FFD38) - (reinterpret_cast<uintptr_t>(g_gddBlkTramp) + 13));
                PatchJmp(EXE(0x007FFD30), &GddBlockCloneHook, 8, "sub_7FFD30 (GoDuelData block clone probe)");
            }
        }
    }
    PatchJmp(ADDR_SUB_407150, &Sub407150Hook,      5, "sub_407150 (world load)");
    PatchJmp(EXE(0x00CB1330), &SubCB1330Hook, 6, "sub_CB1330 (DirectSound fill)");
    PatchJmp(EXE(0x00CB0B00), &SubCB0B00Hook, 7, "sub_CB0B00 (audio channel destructor)");
    PatchJmp(EXE(0x00473C00), &Sub473C00Hook, 7, "sub_473C00 (in-place embedded)");
    PatchJmp(ADDR_SUB_96AD80, &Sub96AD80Hook,      6, "sub_96AD80 (name lookup)");
    PatchJmp(ADDR_SUB_9CA650, &Sub9CA650EntryHook, 8, "sub_9CA650 (registry deser)");
    PatchJmp(ADDR_SUB_956C60_FWD, &WorldDeserHook, 5, "sub_956C60 (World::Deserialize)");
    PatchJmp(ADDR_SUB_515B50_FWD, &NestedObjectHook, 5, "sub_515B50 (nested object)");
    PatchJmp(ADDR_SUB_509C50_FWD, &ConstructByUidHook, 5, "sub_509C50 (construct by uid)");
    PatchJmp(ADDR_SUB_5137B0_FWD, &SlotResolveHook, 5, "sub_5137B0 (slot resolve)");
    PatchJmp(ADDR_SUB_4F44F0_FWD, &BlockStreamHook, 5, "sub_4F44F0 (block stream)");
    PatchJmp(ADDR_BLOCKREAD_FWD, &BlockReadHook, 6, "0x4F451D (block table read)");
    PatchJmp(ADDR_SUB_5017B0_FWD, &ResSetupHook, 5, "sub_5017B0 (resource stream setup)");
}

// Diagnostic: nested-object trace. sub_515B50 reads one nested object:
//     sub_40C070(this,&v5,1);            // uid
//     sub_40C070(this,&v6,1);            // typehash
//     *a2 = sub_509C50(v6, v5);          // construct by typehash
//     return (*(*(void**)*a2 + 8))(*a2, this);   // slot 2 = Deserialize
// so nested objects are inline [uid][typehash][body]. At entry ecx is the stream (stream[4] =
// cursor); the last N pairs are kept in a ring and dumped on demand.
static uintptr_t g_resume515B50 = EXE(0x00515B55);

struct NestPair { uint32_t uid, th; };
static NestPair g_nestRing[48];
static int      g_nestPos = 0;
static int      g_nestTotal = 0;
static int      g_worldHits = 0;

// When *a2 is already set the stream's typehash is ignored and the existing object's slot 2 runs.
// A NULL construction makes the final dispatch fault at 0x515BD3. With g_traceNested every call is
// logged, so the last line names the class; very noisy (DLC_TRACE_NESTED).
static bool g_traceNested = false;

extern "C" void __cdecl LogPreBound(uint32_t* stream, uint32_t** a2, uintptr_t ret) {
    static int n = 0;
    if (!a2 || IsBadReadPtr(a2, 4)) return;
    uint32_t* obj = *a2;
    if (g_traceNested) {
        static int t = 0;
        if (t++ < 400000) {
            uint32_t* c2 = stream && !IsBadReadPtr(stream, 24)
                         ? reinterpret_cast<uint32_t*>(stream[4]) : nullptr;
            uint32_t u2 = 0, h2 = 0;
            if (c2 && !IsBadReadPtr(c2, 8)) { u2 = c2[0]; h2 = c2[1]; }
            Log("[n] %08x %08x %s %08x", u2, h2, obj ? "reuse" : "new", ret);
        }
    }
    if (!obj) return;                       // normal case: fresh construction
    if (n++ >= 10) return;
    uint32_t* cur = stream && !IsBadReadPtr(stream, 24) ? reinterpret_cast<uint32_t*>(stream[4]) : nullptr;
    uint32_t uid = 0, th = 0;
    if (cur && !IsBadReadPtr(cur, 8)) { uid = cur[0]; th = cur[1]; }
    void* vt = IsBadReadPtr(obj, 4) ? nullptr : *reinterpret_cast<void**>(obj);
    Log("[dlc] sub_515B50 PRE-BOUND #%d: *a2=%p vtable=%p  stream pair uid=%08x th=%08x  ret=%08x",
        n, obj, vt, uid, th, ret);
}

extern "C" void __cdecl LogNestedObject(uint32_t* stream) {
    if (!stream || IsBadReadPtr(stream, 24)) return;
    uint8_t* cur = reinterpret_cast<uint8_t*>(stream[4]);
    if (!cur || IsBadReadPtr(cur, 8)) return;
    uint32_t uid = *reinterpret_cast<uint32_t*>(cur);
    uint32_t th  = *reinterpret_cast<uint32_t*>(cur + 4);

    g_nestRing[g_nestPos % 48].uid = uid;
    g_nestRing[g_nestPos % 48].th  = th;
    ++g_nestPos; ++g_nestTotal;

    if (th == 0xFBB63E47u) {
        ++g_worldHits;
        Log("[dlc] NESTED World (#%d) at cursor=%p uid=%08x  (nested object #%d overall)",
            g_worldHits, cur, uid, g_nestTotal);
    }
}

// dump the recent [uid][typehash] pairs (driven from the World::Deserialize probe)
void DumpNestRing(const char* why) {
    Log("[dlc] --- nested-object trace (%s), %d objects seen ---", why, g_nestTotal);
    int n = g_nestPos < 48 ? g_nestPos : 48;
    for (int i = n; i > 0; --i) {
        const NestPair& e = g_nestRing[(g_nestPos - i) % 48];
        Log("[dlc]     -%2d  uid=%08x th=%08x", i - 1, e.uid, e.th);
    }
}

__declspec(naked) void NestedObjectHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address
        push eax
        mov eax, [esp+44]           // a2 (arg_0 at entry esp+4 -> +36+4, +4 for the push)
        push eax
        mov eax, [esp+36]           // saved ECX = the stream (28 + 8 for two pushes)
        push eax
        call LogPreBound
        add esp, 12
        mov eax, [esp+28]           // saved ECX = the stream
        push eax
        call LogNestedObject
        add esp, 4
        popfd
        popad
        sub esp, 8                  // the displaced prologue
        push ebx
        push esi
        jmp [g_resume515B50]
    }
}

// Diagnostic: sub_509C50(typehash, uid), construct-or-find by uid; logs World-typed requests.
// Args on the stack: [esp+4] typehash, [esp+8] uid.
static uintptr_t g_resume509C50 = EXE(0x00509C55);

extern "C" void __cdecl LogConstructByUid(uint32_t typehash, uint32_t uid) {
    static int worldHits = 0;
    static int total = 0;
    ++total;
    if (typehash == 0xFBB63E47u) {
        ++worldHits;
        Log("[dlc] sub_509C50 World request #%d: typehash=%08x uid=%08x  (call %d overall)",
            worldHits, typehash, uid, total);
    }
}

__declspec(naked) void ConstructByUidHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+44]           // uid      (arg_4)
        push eax
        mov eax, [esp+44]           // typehash (arg_0, +4 for the push above)
        push eax
        call LogConstructByUid
        add esp, 8
        popfd
        popad
        push ecx                    // the displaced prologue
        mov edx, [esp+8]
        jmp [g_resume509C50]
    }
}

// Diagnostic: cursor tracer for the World resource. sub_40C070(stream@ecx, out, count) is the u32
// read; only cursors inside the World resource's byte range (captured by LogWorldDeser2) are
// recorded, to compare against the converter's field offsets.
static uintptr_t g_resume40C070 = EXE(0x0040C076);
static uintptr_t g_worldLo = 0, g_worldHi = 0;
static uint32_t  g_curLog[400];
static int       g_curN = 0;

extern "C" void __cdecl LogCursor(uint32_t* stream) {
    if (!g_worldLo || !stream || IsBadReadPtr(stream, 24)) return;
    uintptr_t cur = stream[4];
    if (cur < g_worldLo || cur >= g_worldHi) return;
    if (g_curN < 400) g_curLog[g_curN++] = (uint32_t)(cur - g_worldLo);
}

extern "C" void __cdecl DumpCursors(void) {
    Log("[dlc] --- engine cursor trace inside the World resource (%d reads) ---", g_curN);
    char line[240]; line[0] = 0;
    int per = 0;
    for (int i = 0; i < g_curN; ++i) {
        char b[16]; sprintf_s(b, sizeof(b), "%04x ", g_curLog[i]);
        strcat_s(line, sizeof(line), b);
        if (++per == 16) { Log("[dlc]   %s", line); line[0] = 0; per = 0; }
    }
    if (per) Log("[dlc]   %s", line);
}

__declspec(naked) void CursorHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+28]           // saved ECX = the stream
        push eax
        call LogCursor
        add esp, 4
        popfd
        popad
        push esi                    // the displaced prologue (6 bytes)
        push edi
        mov edi, [esp+10h]
        jmp [g_resume40C070]
    }
}

// Diagnostic: World::Deserialize (sub_956C60, World slot 2, descriptor 0xEB53B8). Logs where the
// cursor is. Stream layout: a2[4] cursor, a2[5] end, a2[1] allocator.
static uintptr_t g_resume956C60 = EXE(0x00956C65);

void DumpNestRing(const char* why);

extern "C" void __cdecl LogWorldDeser2(void* self, uint32_t* a2, uintptr_t ret) {
    static int n = 0;
    extern void* g_worldThis;
    if (self) g_worldThis = self;           // WorldFxReport watches its +48 FX manager
    if (n++ >= 8) return;
    // which call site, and the same World object twice?
    Log("[dlc] World::Deserialize CALL #%d  this=%p  stream=%p  return_to=%08x", n, self, a2, ret);
    if (a2 && !IsBadReadPtr(a2, 24)) {
        if (n == 1) {                       // the legitimate walk: record its byte range
            g_worldLo = a2[4];
            g_worldHi = a2[5];
            Log("[dlc]   tracing cursors in [%08x, %08x)", g_worldLo, g_worldHi);
        } else {                            // the bogus re-entry: dump how we got here
            DumpCursors();
        }
    }
}

extern "C" void __cdecl LogWorldDeser(uint32_t* a2) {
    static int n = 0;
    if (n++ >= 8) return;
    if (!a2 || IsBadReadPtr(a2, 24)) { Log("[dlc] World::Deserialize: bad stream %p", a2); return; }
    uint8_t* cur = reinterpret_cast<uint8_t*>(a2[4]);
    uint8_t* end = reinterpret_cast<uint8_t*>(a2[5]);
    char hex[100]; hex[0] = 0;
    if (cur && !IsBadReadPtr(cur, 32)) {
        for (int i = 0; i < 32; ++i) {
            char b[4]; sprintf_s(b, sizeof(b), "%02x", cur[i]);
            strcat_s(hex, sizeof(hex), b);
        }
    }
    Log("[dlc] World::Deserialize #%d stream=%p cursor=%p end=%p remaining=%d\n"
        "[dlc]     bytes@cursor: %s", n, a2, cur, end,
        (int)(reinterpret_cast<uintptr_t>(end) - reinterpret_cast<uintptr_t>(cur)), hex);
    DumpNestRing("at World::Deserialize");
}

__declspec(naked) void WorldDeserHook() {
    __asm {
        pushad
        pushfd
        mov eax, [esp+36]           // return address -> identifies the call site
        push eax
        mov eax, [esp+44]           // arg_0 = the stream  (40 + 4 for the push above)
        push eax
        mov eax, [esp+36]           // saved ECX = `this` (28 + 8 for the two pushes)
        push eax
        call LogWorldDeser2
        add esp, 12
        mov eax, [esp+40]           // arg_0 = the stream
        push eax
        call LogWorldDeser
        add esp, 4
        popfd
        popad
        push esi                    // the displaced prologue
        mov esi, [esp+8]
        jmp [g_resume956C60]
    }
}

static bool PatchWorldRegistry() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_REGISTRY_TAIL), 7, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] world registry hook: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_REGISTRY_TAIL);
    if (p[0] != 0x5F || p[1] != 0x5E || p[2] != 0x5D || p[3] != 0x5B || p[4] != 0xC2) {
        Log("[dlc] world registry hook: unexpected bytes at %08x (%02x %02x %02x %02x %02x) -- not patching",
            ADDR_REGISTRY_TAIL, p[0], p[1], p[2], p[3], p[4]);
        VirtualProtect(reinterpret_cast<void*>(ADDR_REGISTRY_TAIL), 7, oldProtect, &oldProtect);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&RegistryTailHook)
                                       - (ADDR_REGISTRY_TAIL + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    p[5] = 0x90;
    p[6] = 0x90;
    VirtualProtect(reinterpret_cast<void*>(ADDR_REGISTRY_TAIL), 7, oldProtect, &oldProtect);
    Log("[dlc] world registry hook: redirected %08x to %p", ADDR_REGISTRY_TAIL, &RegistryTailHook);
    return true;
}

static bool PatchBootWorld() {
    char* str = reinterpret_cast<char*>(ADDR_DEFAULT_CMDLINE);
    if (IsBadReadPtr(str, 64) || strncmp(str, "/world:", 7) != 0) {
        Log("[dlc] boot world: unexpected default command line, not patching");
        return false;
    }
    size_t len = strlen(str);

    // Fallback: the numeric world id. sub_407150 resolves names through sub_96AD80(dword_F0E868, name)
    // but skips the table for `strstr(name, "0x")` (sub_520480). The id is the world resource's hash:
    // POP0WORLD bdf9c023, DLCWorld 0x60ae0000. POP0WORLD(9) -> 0x60ae0000(10) and pop0_root(9) ->
    // DLC_Root(8) cancel out, so the string keeps its size.
    char buf[512];
    if (len + 1 > sizeof(buf)) { Log("[dlc] boot world: command line too long"); return false; }
    strcpy_s(buf, sizeof(buf), str);

    // With PatchWorldRegistry adding "DLCWorld", the name is used, as on PS3. The numeric form leaves
    // no world name, and "Data%s.forge" is built from it.
    struct { const char* from; const char* to; } subs[] = {
        { "POP0WORLD", "DLCWorld" },
        { "pop0_root", "DLC_Root" },
    };
    for (auto& sub : subs) {
        char* at = strstr(buf, sub.from);
        if (!at) { Log("[dlc] boot world: \"%s\" not found", sub.from); continue; }
        size_t fromLen = strlen(sub.from), toLen = strlen(sub.to);
        size_t tailLen = strlen(at + fromLen);
        memmove(at + toLen, at + fromLen, tailLen + 1);
        memcpy(at, sub.to, toLen);
    }

    size_t newLen = strlen(buf);
    if (newLen > len) {
        Log("[dlc] boot world: rewritten command line is LONGER (%u > %u) -- refusing to overflow",
            static_cast<unsigned>(newLen), static_cast<unsigned>(len));
        return false;
    }
    while (newLen < len) buf[newLen++] = ' ';    // pad, never shrink the buffer
    buf[len] = 0;

    DWORD oldProtect;
    if (!VirtualProtect(str, len + 1, PAGE_READWRITE, &oldProtect)) {
        Log("[dlc] boot world: VirtualProtect failed (%lu)", GetLastError());
        return false;
    }
    memcpy(str, buf, len);
    VirtualProtect(str, len + 1, oldProtect, &oldProtect);
    Log("[dlc] boot world: default command line is now \"%s\"", str);
    return true;
}

// DLC streamed audio mount. The DLC ships 642 dialogue companions per language that retail lacks;
// convert_streamed_dlc.py writes them as streamed PCM into DataPC_StreamedSounds<Lang>_dlc.forge,
// which must be mounted for the "%08x.sbao" lookup (sub_C7CB10).
//
// Streaming slots, as on console:
//   Slot 0: DataPC_StreamedSounds.forge            base common sounds and music
//   Slot 1: unused (sub_AC8AD0 formats its name and never mounts it)
//   Slot 2: DataPC_StreamedSounds<Lang>.forge      base dialogue
//   Slot 3: DataPC_StreamedSounds_dlc.forge        DLC common sounds and music
//   Slot 4: DataPC_StreamedSounds<Lang>_dlc.forge  DLC dialogue
// Music / sfx: slot 0, then 3. Dialogue: slot 2, then 4.

static void* g_slot3Reader = nullptr;
static void* g_slot4Reader = nullptr;
static uint8_t g_slot3BigFile[408] = {};
static uint8_t g_slot4BigFile[408] = {};
static bool g_slot3BigFileInit = false;
static bool g_slot4BigFileInit = false;

static const uintptr_t ADDR_SUB_AC7880         = EXE(0x00AC7880); // __thiscall mount(slot, name)
static const uintptr_t ADDR_MOUNT_CALL         = EXE(0x00AC8D7F); // call sub_AC7880 (slot 2)
static const uintptr_t ADDR_CUR_LANG_ID        = EXE(0x0051F1F0); // __cdecl int currentLanguage()
static const uintptr_t ADDR_LANG_SUFFIX        = EXE(0x0051F230); // __cdecl const char* suffix(int)
static const uintptr_t ADDR_SUB_AE04F0         = EXE(0x00AE04F0); // __stdcall void* OpenReader(const char* path)
static const uintptr_t ADDR_SUB_51B0E0         = EXE(0x0051B0E0); // __thiscall void* ConstructBigFile(void* mem, const char* name, char flag)
static const uintptr_t ADDR_SUB_4EAEE0         = EXE(0x004EAEE0); // __thiscall bool CloseSyncHandle(void* pHandle)
static const uintptr_t ADDR_PROBE_LOOKUP_CALL  = EXE(0x00AC752C); // call sub_509BD0 in sub_AC7500
static const uintptr_t ADDR_ALLOC_LOOKUP_CALL  = EXE(0x00AC87B0); // call sub_509BD0 in sub_AC8740
static const uintptr_t ADDR_READER_LOOKUP_SITE = EXE(0x00AC84B2); // 7 bytes: mov ecx, [edi+4]; mov ecx, [eax+ecx*4+0Ch] in sub_AC84A0

typedef void* (__stdcall* OpenReaderFn)(const char* path);
typedef void* (__thiscall* ConstructBigFileFn)(void* mem, const char* name, char flag);
typedef bool  (__thiscall* CloseSyncHandleFn)(void* pHandle);
typedef int   (__cdecl* CurLangFn)();
typedef const char* (__cdecl* LangSuffixFn)(int);
