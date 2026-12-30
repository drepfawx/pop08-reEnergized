
// "kind=1" string-buffer allocator: diagnostics for a failed allocation.
//
// reason 1 = a pointer guard rejected the delegation chain (the real allocator never ran);
// reason 2 = the real allocator ran and returned 0. Either way this logs the arena state and
// returns 0, exactly as if there were no hook. (sub_522AC0 is not an allocator: it selects a pool
// and returns its tag on failure, so it must never be used as a fallback.)
//
// Arena fields, from sub_ADCFA0: +12 top remaining, +24 top chunk, +428 footprint, +432 peak,
// +436 flags.
extern "C" void* __cdecl Kind1AllocFallbackImpl(uint32_t reason, uint32_t kind, uint32_t size,
                                                void* tag, void* q, void* resolved) {
    Log("[dlc]   ALLOC FAILED (%s): kind=%u size=%u tag=%p Q=%p resolved_fn=%p",
        reason == 1 ? "guard rejected chain" : "allocator returned 0", kind, size, tag, q, resolved);
    uintptr_t t = reinterpret_cast<uintptr_t>(tag);
    if (t >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(tag, 16)) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(t);
        Log("[dlc]     tag[0..3] = %08x %08x %08x %08x", w[0], w[1], w[2], w[3]);
    }
    uintptr_t qq = reinterpret_cast<uintptr_t>(q);
    if (qq >= MIN_PLAUSIBLE_POINTER && !IsBadReadPtr(q, 16)) {
        const uint32_t* w = reinterpret_cast<const uint32_t*>(qq);
        Log("[dlc]     Q[0..3]   = %08x %08x %08x %08x", w[0], w[1], w[2], w[3]);
    }
    return nullptr;
}

// Replacement for slot 1 of the string-allocator delegate vtable. The stock handler
// sub_4EECF0 (mov ecx,[ecx+8]; mov eax,[ecx]; mov eax,[eax+4]; jmp eax) TAIL-JUMPS, so the target
// (e.g. sub_AE8C30, which reads [esp+0xC] and ends in retn 0x20) expects the original caller's
// frame. Using `call` instead shifts every argument by 4 bytes (that was the ecx=0xBC boot crash).
//
// So: resolve the target without touching esp, push a copy of the caller's 8 argument dwords and
// call. The callee's retn 0x20 pops the copy, which lets us check the result; then retn 0x20
// ourselves. ebp holds the frame across the call.
__declspec(naked) void Kind1VtableSlot1Trampoline() {
    __asm {
        push ebp
        mov ebp, esp
        // [ebp+4] = outer caller's return address
        // [ebp+8 .. ebp+0x24] = the outer caller's 8 argument dwords
        // ecx = Q

        mov [g_lastQ], ecx
        mov edx, [ecx+8]                   // R = Q's list link (sub_4EECF0's ecx after its own
                                            // "mov ecx,[ecx+8]")
        cmp edx, MIN_PLAUSIBLE_POINTER
        jb guard_failed
        mov eax, [edx]                     // *R
        cmp eax, MIN_PLAUSIBLE_POINTER
        jb guard_failed
        mov eax, [eax+4]                   // the function sub_4EECF0 would have jmp'ed to
        cmp eax, MIN_PLAUSIBLE_POINTER
        jb guard_failed
        mov [g_lastResolved], eax

        // Duplicate the outer caller's 8 argument dwords, in reverse so they land in order.
        push dword ptr [ebp+24h]
        push dword ptr [ebp+20h]
        push dword ptr [ebp+1Ch]
        push dword ptr [ebp+18h]
        push dword ptr [ebp+14h]
        push dword ptr [ebp+10h]
        push dword ptr [ebp+0Ch]
        push dword ptr [ebp+8]
        mov ecx, edx                       // "this" for that function, matching sub_4EECF0's own
                                            // ecx at the point of its jmp
        call eax                            // callee's `retn 0x20` pops our 8 duplicates
        test eax, eax                       // esp == ebp again here
        jnz done
        mov [g_lastReason], 2               // real allocator ran and returned 0
        jmp report
    guard_failed:
        mov [g_lastResolved], 0
        mov [g_lastReason], 1               // a guard rejected the chain; allocator never ran
    report:
        push [g_lastResolved]
        push [g_lastQ]
        push dword ptr [ebp+10h]           // the memory tag this request is served under
        push dword ptr [ebp+0Ch]           // the requested size
        push dword ptr [ebp+8]             // the operation kind
        push [g_lastReason]
        call Kind1AllocFallbackImpl         // cdecl, result -> eax
        add esp, 24
    done:
        pop ebp
        retn 20h                            // discard the ORIGINAL 8 argument dwords
    }
}

// The same handler is also slot 1 of the base vtable (0xD3A6B8), which the destructor sub_4FA260
// installs during teardown. Both vtables are patched.
static const uintptr_t ADDR_Q_BASE_VTABLE_SLOT1 = EXE(0x00D3A6BC);

static bool PatchOneKind1Slot(uintptr_t addr) {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), 4, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] Kind1 fallback: VirtualProtect failed at %#x: %lu", addr, GetLastError());
        return false;
    }
    void* original = *reinterpret_cast<void**>(addr);
    *reinterpret_cast<void**>(addr) = reinterpret_cast<void*>(&Kind1VtableSlot1Trampoline);
    VirtualProtect(reinterpret_cast<void*>(addr), 4, oldProtect, &oldProtect);
    Log("[dlc] Kind1 fallback: patched vtable slot at %#x, original handler=%p, trampoline=%p",
        addr, original, &Kind1VtableSlot1Trampoline);
    return true;
}

static bool PatchKind1Fallback() {
    Log("[dlc] Kind1 fallback: about to patch slot1 (%#x)", ADDR_Q_VTABLE_SLOT1);
    bool ok1 = PatchOneKind1Slot(ADDR_Q_VTABLE_SLOT1);
    Log("[dlc] Kind1 fallback: slot1 result=%d, about to patch base-slot1 (%#x)", ok1, ADDR_Q_BASE_VTABLE_SLOT1);
    bool ok2 = PatchOneKind1Slot(ADDR_Q_BASE_VTABLE_SLOT1);
    Log("[dlc] Kind1 fallback: base-slot1 result=%d", ok2);
    return ok1 && ok2;
}

// sub_AE8C30 is also queued as an OS callback (reached from KERNEL32 after `call esi`), so the
// vtable patches don't cover every call. Its entry is patched to validate `this` before running
// the original body.
static const uintptr_t ADDR_SUB_AE8C30 = EXE(0x00AE8C30);
static uint8_t g_origSubAE8C30Bytes[5];

// Counters for the log; no calls, safe in this path.
static volatile uint32_t g_ae8c30HitCount = 0;
static volatile uint32_t g_ae8c30LastEcx = 0;
static volatile uint32_t g_ae8c30LastEdx = 0;
static volatile uint32_t g_ae8c30LastResolvedFn = 0;

__declspec(naked) void SubAE8C30Replacement() {
    __asm {
        inc dword ptr [g_ae8c30HitCount]
        mov ecx, [esp+0Ch]                 // "this"/arg_8, exactly as the original's own first
                                            // instruction (which this patch overwrites) computed it
        mov [g_ae8c30LastEcx], ecx
        mov edx, [esp+8]
        mov [g_ae8c30LastEdx], edx
        cmp ecx, 10000h
        jae valid
        retn 20h                           // implausible pointer -- do nothing rather than crash;
                                            // every original code path from here on dereferences
                                            // it, so there is no safe partial operation to perform
    valid:
        mov eax, [ecx]                     // reproduce the rest of the original body exactly
        mov edx, [esp+8]
        mov eax, [eax+4]
        mov [g_ae8c30LastResolvedFn], eax
        cmp eax, 10000h                    // same guard, one layer deeper: this resolved function
        jae valid2                         // pointer can be unpopulated as well
        retn 20h
    valid2:
        add dword ptr [ecx+4], 1
        push edx
        call eax
        retn 20h
    }
}

static bool PatchSubAE8C30() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_AE8C30), 5, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] sub_AE8C30 patch: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    memcpy(g_origSubAE8C30Bytes, reinterpret_cast<void*>(ADDR_SUB_AE8C30), 5);
    uint8_t* p = reinterpret_cast<uint8_t*>(ADDR_SUB_AE8C30);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&SubAE8C30Replacement)
                                        - (ADDR_SUB_AE8C30 + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SUB_AE8C30), 5, oldProtect, &oldProtect);
    Log("[dlc] sub_AE8C30 patch: redirected 0x%08x to %p", ADDR_SUB_AE8C30, &SubAE8C30Replacement);
    return true;
}
