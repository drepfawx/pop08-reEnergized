static void MountSlotArchive(int slot, const char* filename, void*& outReader, uint8_t* outBigFileMem, bool& outInit) {
    char inDlc[MAX_PATH];
    if (GetFileAttributesA(filename) == INVALID_FILE_ATTRIBUTES &&
        (!DlcSiblingA(filename, inDlc, MAX_PATH) || GetFileAttributesA(inDlc) == INVALID_FILE_ATTRIBUTES)) {
        Log("[dlc] streamed mount: %s not present, slot %d left unmounted", filename, slot);
        return;
    }

    char gamePath[256];
    _snprintf_s(gamePath, sizeof(gamePath), _TRUNCATE, "game:%s", filename);

    void* reader = reinterpret_cast<OpenReaderFn>(ADDR_SUB_AE04F0)(gamePath);
    if (!reader) {
        Log("[dlc] streamed mount: failed to open reader for %s (slot %d)", filename, slot);
        return;
    }
    outReader = reader;

    memset(outBigFileMem, 0, 408);
    void* bf = reinterpret_cast<ConstructBigFileFn>(ADDR_SUB_51B0E0)(outBigFileMem, filename, 0);
    if (bf) {
        // close the synchronous temp handle at +300
        reinterpret_cast<CloseSyncHandleFn>(ADDR_SUB_4EAEE0)(outBigFileMem + 300);
        outInit = true;
        Log("[dlc] streamed mount: mounted %s into native slot %d (reader=%p, bigfile=%p)",
            filename, slot, reader, bf);
    } else {
        Log("[dlc] streamed mount: failed to construct BigFile for %s (slot %d)", filename, slot);
    }
}

static void MountDlcStreamedForges(void* soundSys) {
    if (!soundSys) {
        Log("[dlc] streamed mount: sound system is null, skipped");
        return;
    }

    // slot 3: common DLC sounds and music
    MountSlotArchive(3, "DataPC_StreamedSounds_dlc.forge", g_slot3Reader, g_slot3BigFile, g_slot3BigFileInit);

    // slot 4: localized DLC dialogue
    char suffix[4] = "Eng";
    __try {
        int lang = reinterpret_cast<CurLangFn>(ADDR_CUR_LANG_ID)();
        const char* s = reinterpret_cast<LangSuffixFn>(ADDR_LANG_SUFFIX)(lang);
        if (s && *s) {
            strncpy_s(suffix, sizeof(suffix), s, _TRUNCATE);
        }
        Log("[dlc] streamed mount: language id=%d suffix='%s'", lang, suffix);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] streamed mount: language query faulted, falling back to '%s'", suffix);
    }

    char dialogueName[128];
    _snprintf_s(dialogueName, sizeof(dialogueName), _TRUNCATE, "DataPC_StreamedSounds%s_dlc.forge", suffix);
    MountSlotArchive(4, dialogueName, g_slot4Reader, g_slot4BigFile, g_slot4BigFileInit);
}

__declspec(naked) void StreamedMountHook() {
    __asm {
        pushad
        pushfd
        push ecx                        // ecx = Sound::System::Streaming object
        call MountDlcStreamedForges
        add  esp, 4
        popfd
        popad
        jmp  ADDR_SUB_AC7880            // fall through to the engine's own slot-2 mount
    }
}

// BigFile lookup with fallback across the DLC slots
static int DoAllocFallback(void* primaryBf, uint32_t streamId, void* pOffset, void* pSize, int currentSlot) {
    typedef char (__cdecl* BigFileLookupFn)(void*, uint32_t, void*, void*);
    BigFileLookupFn lookup = reinterpret_cast<BigFileLookupFn>(ADDR_SUB_509BD0);

    if (primaryBf && lookup(primaryBf, streamId, pOffset, pSize)) {
        return currentSlot; // Unchanged: 0 or 2
    }

    if (currentSlot == 2) {
        // dialogue: slot 4 first, then slot 3
        if (g_slot4BigFileInit && lookup(g_slot4BigFile, streamId, pOffset, pSize)) {
            Log("[dlc] STREAM ALLOC: streamId 0x%08X allocated to native Slot 4 (dialogue)", streamId);
            return 4;
        }
        if (g_slot3BigFileInit && lookup(g_slot3BigFile, streamId, pOffset, pSize)) {
            Log("[dlc] STREAM ALLOC: streamId 0x%08X allocated to native Slot 3 (cross-slot music/common)", streamId);
            return 3;
        }
    } else {
        // music/common: slot 3 first, then slot 4
        if (g_slot3BigFileInit && lookup(g_slot3BigFile, streamId, pOffset, pSize)) {
            Log("[dlc] STREAM ALLOC: streamId 0x%08X allocated to native Slot 3 (music/common)", streamId);
            return 3;
        }
        if (g_slot4BigFileInit && lookup(g_slot4BigFile, streamId, pOffset, pSize)) {
            Log("[dlc] STREAM ALLOC: streamId 0x%08X allocated to native Slot 4 (cross-slot dialogue)", streamId);
            return 4;
        }
    }

    return -1; // Not found in either
}

static char DoProbeFallback(void* primaryBf, uint32_t streamId, void* pOffset, void* pSize, char isDialogue) {
    typedef char (__cdecl* BigFileLookupFn)(void*, uint32_t, void*, void*);
    BigFileLookupFn lookup = reinterpret_cast<BigFileLookupFn>(ADDR_SUB_509BD0);

    if (primaryBf && lookup(primaryBf, streamId, pOffset, pSize)) {
        return 1;
    }

    if (isDialogue) {
        if (g_slot4BigFileInit && lookup(g_slot4BigFile, streamId, pOffset, pSize)) {
            return 1;
        }
        if (g_slot3BigFileInit && lookup(g_slot3BigFile, streamId, pOffset, pSize)) {
            return 1;
        }
    } else {
        if (g_slot3BigFileInit && lookup(g_slot3BigFile, streamId, pOffset, pSize)) {
            return 1;
        }
        if (g_slot4BigFileInit && lookup(g_slot4BigFile, streamId, pOffset, pSize)) {
            return 1;
        }
    }

    return 0;
}

// Probe lookup in sub_AC7500 (call at 0xAC752C).
__declspec(naked) void Hook_ProbeBigFile() {
    __asm {
        // args: primaryBf, streamId, pOffset, pSize (= &is_dialogue in sub_AC7500)

        // read the dialogue flag first; lookup zeroes *pSize on a miss
        mov  eax, [esp + 16]        // eax = &arg_4
        movzx eax, byte ptr [eax]   // eax = isDialogue

        push eax                    // arg 5: isDialogue
        push dword ptr [esp + 20]   // arg 4: pSize
        push dword ptr [esp + 20]   // arg 3: pOffset
        push dword ptr [esp + 20]   // arg 2: streamId
        push dword ptr [esp + 20]   // arg 1: primaryBf
        call DoProbeFallback
        add  esp, 20                // clean up our own 5 arguments!
        ret                         // caller (sub_AC7500) will execute `add esp, 10h`
    }
}

// Stream allocation lookup in sub_AC8740 (call at 0xAC87B0).
__declspec(naked) void Hook_AllocBigFile() {
    __asm {
        // args: primaryBf, streamId, pOffset, pSize; ebp = slot (0 common/music, 2 dialogue)

        push ebp                    // arg 5: currentSlot
        push dword ptr [esp + 20]   // arg 4: pSize
        push dword ptr [esp + 20]   // arg 3: pOffset
        push dword ptr [esp + 20]   // arg 2: streamId
        push dword ptr [esp + 20]   // arg 1: primaryBf
        call DoAllocFallback
        add  esp, 20                // clean up our own 5 arguments!

        cmp  eax, -1
        je   alloc_fail

        mov  ebp, eax               // Record slot (0, 2, 3, or 4) into ebp!
        mov  al, 1                  // al = 1 (success)
        ret                         // caller (sub_AC8740) will execute `add esp, 10h`

    alloc_fail:
        xor  al, al                 // al = 0 (failure)
        ret                         // caller (sub_AC8740) will execute `add esp, 10h`
    }
}



extern "C" void __cdecl LogSlotReaderLookup(uint32_t streamId, uint32_t slot, void* reader) {
    Log("[dlc] GET SLOT READER: streamId=0x%08X slot=%u -> reader=%p", streamId, slot, reader);
}

// Reader lookup in sub_AC84A0 (0xAC84B2, 7 bytes). The caller keeps live values in eax
// (Sound::System::Streaming) and edx (dword_EE919C); only ecx may change.
__declspec(naked) void Hook_GetSlotReader() {
    __asm {
        mov  ecx, [edi + 4]          // ecx = channel->slot
        cmp  ecx, 3
        je   get_slot_3
        cmp  ecx, 4
        je   get_slot_4
        // slots 0..2: reader array in Sound::System::Streaming
        mov  ecx, [eax + ecx * 4 + 0x0C]
        ret

    get_slot_3:
        pushad
        pushfd
        push g_slot3Reader
        push dword ptr [edi + 4]
        push dword ptr [edi + 8]
        call LogSlotReaderLookup
        add  esp, 12
        popfd
        popad
        mov  ecx, g_slot3Reader
        ret

    get_slot_4:
        pushad
        pushfd
        push g_slot4Reader
        push dword ptr [edi + 4]
        push dword ptr [edi + 8]
        call LogSlotReaderLookup
        add  esp, 12
        popfd
        popad
        mov  ecx, g_slot4Reader
        ret
    }
}

// Stale DirectSound buffer locks. The streaming writer (vtable 0xDE3488: Lock sub_CB0E80, Unlock
// sub_CB0F80) defers the Unlock of a wrapped lock to a second pass. A voice destroyed between the
// two passes returns its DirectSound buffer to the reuse pool (sub_CB3710) still locked, and every
// later Lock on it fails with DSERR_INVALIDPARAM: each voice handed that buffer is refused
// (sub_C965C0 returns -2) and stays silent for the rest of the session. The Epilogue creates and
// destroys streamed sounds fast enough to hit this (voice lines dying mid-DLC).
// Fix: remember each buffer's last successful Lock; when a Lock fails on a buffer still recorded
// as locked, Unlock it with the saved pointers and retry once. Slots 11/19 of dsound's vtable.
typedef HRESULT (__stdcall* DsLockFn)(void* buf, DWORD off, DWORD bytes, void** p1, DWORD* n1, void** p2, DWORD* n2, DWORD flags);
typedef HRESULT (__stdcall* DsUnlockFn)(void* buf, void* p1, DWORD n1, void* p2, DWORD n2);
static DsLockFn   g_origDsLock = nullptr;
static DsUnlockFn g_origDsUnlock = nullptr;

struct DsLockRecord { void* buf; void* p1; DWORD n1; void* p2; DWORD n2; };
static DsLockRecord g_dsLocks[256];
static CRITICAL_SECTION g_dsLockCs;

static DsLockRecord* FindDsLock(void* buf, bool create) {
    DsLockRecord* freeSlot = nullptr;
    for (DsLockRecord& r : g_dsLocks) {
        if (r.buf == buf) return &r;
        if (!r.buf && !freeSlot) freeSlot = &r;
    }
    if (create && freeSlot) { freeSlot->buf = buf; return freeSlot; }
    return nullptr;
}

static HRESULT __stdcall DsUnlockHook(void* buf, void* p1, DWORD n1, void* p2, DWORD n2) {
    EnterCriticalSection(&g_dsLockCs);
    if (DsLockRecord* r = FindDsLock(buf, false)) r->buf = nullptr;
    LeaveCriticalSection(&g_dsLockCs);
    return g_origDsUnlock(buf, p1, n1, p2, n2);
}

static HRESULT __stdcall DsLockHook(void* buf, DWORD off, DWORD bytes, void** p1, DWORD* n1, void** p2, DWORD* n2, DWORD flags) {
    HRESULT hr = g_origDsLock(buf, off, bytes, p1, n1, p2, n2, flags);
    EnterCriticalSection(&g_dsLockCs);
    if (FAILED(hr)) {
        DsLockRecord* r = FindDsLock(buf, false);
        if (r) {
            DsLockRecord stale = *r;
            r->buf = nullptr;
            g_origDsUnlock(buf, stale.p1, stale.n1, stale.p2, stale.n2);
            hr = g_origDsLock(buf, off, bytes, p1, n1, p2, n2, flags);
            static int s_budget = 50;
            if (s_budget-- > 0)
                Log("[dlc] audio: released a stale DirectSound lock on buffer %p (retry hr=%08lX)", buf, hr);
        }
    }
    if (SUCCEEDED(hr) && p1) {
        if (DsLockRecord* r = FindDsLock(buf, true)) {
            r->p1 = *p1; r->n1 = n1 ? *n1 : 0;
            r->p2 = p2 ? *p2 : nullptr; r->n2 = n2 ? *n2 : 0;
        }
    }
    LeaveCriticalSection(&g_dsLockCs);
    return hr;
}

static void HookDsLock(void* buf) {
    if (g_origDsLock || !buf) return;
    __try {
        void** vt = *reinterpret_cast<void***>(buf);
        DWORD oldProtect;
        if (!VirtualProtect(vt + 11, 9 * 4, PAGE_READWRITE, &oldProtect)) return;
        InitializeCriticalSection(&g_dsLockCs);
        g_origDsUnlock = reinterpret_cast<DsUnlockFn>(vt[19]);
        g_origDsLock = reinterpret_cast<DsLockFn>(vt[11]);
        vt[19] = reinterpret_cast<void*>(&DsUnlockHook);
        vt[11] = reinterpret_cast<void*>(&DsLockHook);
        VirtualProtect(vt + 11, 9 * 4, oldProtect, &oldProtect);
        Log("[dlc] audio: DirectSound buffer Lock/Unlock hooked (stale-lock recovery)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// sub_C965C0 (streaming voice allocator) fetches its DirectSound buffer through sub_CB37C0 at
// 0xC9677C; the first buffer returned carries dsound's shared vtable, which HookDsLock patches.
typedef int (__fastcall* GetDsBufFn)(void* self, void* edx, int freq, int channels, int flags);
static int __fastcall GetDsBufWrap(void* self, void* edx, int freq, int channels, int flags) {
    int r = reinterpret_cast<GetDsBufFn>(EXE(0x00CB37C0))(self, edx, freq, channels, flags);
    HookDsLock(reinterpret_cast<void*>(r));
    return r;
}

static void InstallDsLockRecovery() {
    const uintptr_t site = EXE(0x00C9677C);
    uint8_t* p = reinterpret_cast<uint8_t*>(site);
    DWORD oldProtect;
    if (p[0] != 0xE8 || !VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] audio: stale-lock recovery NOT installed (unexpected code at %#x)", site);
        return;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&GetDsBufWrap) - (site + 5));
    memcpy(p + 1, &rel, 4);
    VirtualProtect(p, 5, oldProtect, &oldProtect);
}


static bool PatchStreamedMount() {
    DWORD oldProtect;

    // mount slots 3 and 4 from sub_AC8AD0
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_MOUNT_CALL), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] streamed mount: VirtualProtect failed at %#x: %lu", ADDR_MOUNT_CALL, GetLastError());
        return false;
    }
    uint8_t* pMount = reinterpret_cast<uint8_t*>(ADDR_MOUNT_CALL);
    if (pMount[0] != 0xE8) {
        VirtualProtect(reinterpret_cast<void*>(ADDR_MOUNT_CALL), 5, oldProtect, &oldProtect);
        Log("[dlc] streamed mount: unexpected opcode %02X at %#x", pMount[0], ADDR_MOUNT_CALL);
        return false;
    }
    int32_t relMount = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&StreamedMountHook) - (ADDR_MOUNT_CALL + 5));
    memcpy(pMount + 1, &relMount, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_MOUNT_CALL), 5, oldProtect, &oldProtect);
    Log("[dlc] streamed mount: mount call site %#x redirected to %p", ADDR_MOUNT_CALL, &StreamedMountHook);

    // probe lookup, sub_AC7500
    if (VirtualProtect(reinterpret_cast<void*>(ADDR_PROBE_LOOKUP_CALL), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        uint8_t* pProbe = reinterpret_cast<uint8_t*>(ADDR_PROBE_LOOKUP_CALL);
        int32_t relProbe = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_ProbeBigFile) - (ADDR_PROBE_LOOKUP_CALL + 5));
        pProbe[0] = 0xE8;
        memcpy(pProbe + 1, &relProbe, 4);
        VirtualProtect(reinterpret_cast<void*>(ADDR_PROBE_LOOKUP_CALL), 5, oldProtect, &oldProtect);
        Log("[dlc] streamed mount: probe fallback hooked at %#x", ADDR_PROBE_LOOKUP_CALL);
    } else {
        Log("[dlc] streamed mount: FAILED to hook probe fallback at %#x", ADDR_PROBE_LOOKUP_CALL);
    }

    // allocation lookup, sub_AC8740
    if (VirtualProtect(reinterpret_cast<void*>(ADDR_ALLOC_LOOKUP_CALL), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        uint8_t* pAlloc = reinterpret_cast<uint8_t*>(ADDR_ALLOC_LOOKUP_CALL);
        int32_t relAlloc = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_AllocBigFile) - (ADDR_ALLOC_LOOKUP_CALL + 5));
        pAlloc[0] = 0xE8;
        memcpy(pAlloc + 1, &relAlloc, 4);
        VirtualProtect(reinterpret_cast<void*>(ADDR_ALLOC_LOOKUP_CALL), 5, oldProtect, &oldProtect);
        Log("[dlc] streamed mount: alloc fallback hooked at %#x", ADDR_ALLOC_LOOKUP_CALL);
    } else {
        Log("[dlc] streamed mount: FAILED to hook alloc fallback at %#x", ADDR_ALLOC_LOOKUP_CALL);
    }

    // reader lookup, sub_AC84A0
    if (VirtualProtect(reinterpret_cast<void*>(ADDR_READER_LOOKUP_SITE), 7, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        uint8_t* pReader = reinterpret_cast<uint8_t*>(ADDR_READER_LOOKUP_SITE);
        int32_t relReader = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&Hook_GetSlotReader) - (ADDR_READER_LOOKUP_SITE + 5));
        pReader[0] = 0xE8;
        memcpy(pReader + 1, &relReader, 4);
        pReader[5] = 0x90; // nop
        pReader[6] = 0x90; // nop
        VirtualProtect(reinterpret_cast<void*>(ADDR_READER_LOOKUP_SITE), 7, oldProtect, &oldProtect);
        Log("[dlc] streamed mount: reader lookup hooked at %#x (7 bytes)", ADDR_READER_LOOKUP_SITE);
    } else {
        Log("[dlc] streamed mount: FAILED to hook reader lookup at %#x", ADDR_READER_LOOKUP_SITE);
    }


    InstallDsLockRecovery();
    Log("[dlc] streamed mount: Native Slots 3 & 4 streaming architecture fully INSTALLED");
    return true;
}



// Diagnostic on the deferred-delete flush sub_50E2E0 (ref manager 0xE483B0). Each append to
// the local release list {ptr, count, caps} is logged, to catch the list being corrupted
// (historic boot crash at 0x50E415). 0x50E406 is a jump target; the stub replays the two
// displaced loads and resumes at 0x50E40E.
static const uintptr_t ADDR_UNLOAD_APPEND = EXE(0x0050E406);
static const uintptr_t ADDR_UNLOAD_RESUME = EXE(0x0050E40E);
