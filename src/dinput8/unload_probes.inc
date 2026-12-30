// Logs the shutdown deferred-delete list (see PatchShutdownDeferredDelete). The cap is reset
// per world change so the list can be watched growing past its 20 inline slots.
extern "C" void __cdecl LogUnloadList(uint32_t espOrig, uint32_t obj) {
    if (g_unloadProbeCount >= 96) return;
    ++g_unloadProbeCount;
    const uint32_t* w = reinterpret_cast<const uint32_t*>(espOrig);
    // The append reads ptr/count/caps at esp+0x20/0x24/0x28; dump a window around them.
    if (g_unloadProbeCount == 20 || g_unloadProbeCount == 21)
        Log("[dlc] unload-append: at the 20-slot INLINE CAPACITY boundary -- the next append grows "
            "the list (sub_402E30/sub_4F86F0), which is where the shifted-triple corruption lives");
    Log("[dlc] unload-append #%d esp=%08X obj=%08X | +18=%08X +1C=%08X +20=%08X +24=%08X "
        "+28=%08X +2C=%08X +30=%08X",
        g_unloadProbeCount, espOrig, obj, w[6], w[7], w[8], w[9], w[10], w[11], w[12]);
}

__declspec(naked) void UnloadListProbe() {
    __asm {
        pushad
        pushfd
        // pushad + pushfd = 36 bytes, so the original esp is esp+36
        lea  eax, [esp + 36]              // the original esp at the patch point
        push ebx                          // the object being appended
        push eax
        call LogUnloadList
        add  esp, 8
        popfd
        popad
        // displaced instructions
        mov  eax, [esp + 0x24]
        mov  ecx, [esp + 0x20]
        jmp  ADDR_UNLOAD_RESUME
    }
}

static bool PatchUnloadProbe() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_UNLOAD_APPEND), 5,
                        PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] unload probe: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* q = reinterpret_cast<uint8_t*>(ADDR_UNLOAD_APPEND);
    if (q[0] != 0x8B || q[1] != 0x44 || q[2] != 0x24 || q[3] != 0x24) {
        VirtualProtect(reinterpret_cast<void*>(ADDR_UNLOAD_APPEND), 5, oldProtect, &oldProtect);
        Log("[dlc] unload probe: unexpected bytes %02X %02X %02X %02X, NOT patching",
            q[0], q[1], q[2], q[3]);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&UnloadListProbe)
                                       - (ADDR_UNLOAD_APPEND + 5));
    q[0] = 0xE9;
    memcpy(q + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_UNLOAD_APPEND), 5, oldProtect, &oldProtect);
    Log("[dlc] unload probe: installed at %#x", ADDR_UNLOAD_APPEND);
    return true;
}

// Shutdown deferred-delete crash (0x50E415).
//
// WinMain's teardown calls sub_50FCE0(&E483B0, 1) at 0x4026F9, which enables deferred delete
// and flushes the pending queue through sub_50E2E0. In deferred mode the flush appends to a local
// list, and that branch is broken in this build: the list is initialised at 0x50E313 but the
// append at 0x50E406 addresses it four bytes higher, so it reads ptr=0, count=0x80000014 and
// writes to 0x50. Retail never reaches it because its queue is empty at exit; DLC objects aren't.
//
// Fix: that one call passes 0 instead of 1 (6A 01 -> 6A 00), so sub_50FCE0 records the mode and
// skips the flush. Shutdown only.
static const uintptr_t ADDR_SHUTDOWN_DEFER = EXE(0x004026F9);   // push 1  (arg to sub_50FCE0)

static bool PatchShutdownDeferredDelete() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SHUTDOWN_DEFER), 2,
                        PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] shutdown-defer: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* q = reinterpret_cast<uint8_t*>(ADDR_SHUTDOWN_DEFER);
    if (q[0] != 0x6A || q[1] != 0x01) {          // must be exactly `push 1`
        VirtualProtect(reinterpret_cast<void*>(ADDR_SHUTDOWN_DEFER), 2, oldProtect, &oldProtect);
        Log("[dlc] shutdown-defer: unexpected bytes %02X %02X at %#x, NOT patching",
            q[0], q[1], ADDR_SHUTDOWN_DEFER);
        return false;
    }
    q[1] = 0x00;
    VirtualProtect(reinterpret_cast<void*>(ADDR_SHUTDOWN_DEFER), 2, oldProtect, &oldProtect);
    Log("[dlc] shutdown-defer: %#x `push 1` -> `push 0`; deferred-delete flush disabled at exit",
        ADDR_SHUTDOWN_DEFER);
    return true;
}

