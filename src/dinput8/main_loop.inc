// PeekMessageA IAT hook (0xD25394): our per-frame tick on the game's main thread
typedef BOOL (WINAPI* PeekMessageA_t)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageA_t g_realPeekMessageA = nullptr;

// Window title: the exe pushes "Prince of Persia" (0xD29B6C) for CreateWindowExA at 0x4018BA; point it at our
// title. The class name stays.
static const char kWindowTitle[] = "Prince of Persia: reEnergized";
static void PatchWindowTitle() {
    static const uintptr_t kPush = EXE(0x004018BA);
    static const uint8_t want[5] = { 0x68, 0x6C, 0x9B, 0xD2, 0x00 };   // push 0xD29B6C
    uint8_t* p = reinterpret_cast<uint8_t*>(kPush);
    if (memcmp(p, want, sizeof want) != 0) {
        Log("[dlc] window title: unexpected bytes at %08x -- title unchanged", static_cast<unsigned>(kPush));
        return;
    }
    DWORD old;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) return;
    const uintptr_t title = reinterpret_cast<uintptr_t>(kWindowTitle);
    memcpy(p + 1, &title, 4);
    VirtualProtect(p, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    Log("[dlc] window title: \"%s\"", kWindowTitle);
}

static BOOL WINAPI MyPeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg) {
    static uint32_t s_lastCheck = 0;
    uint32_t now = GetTickCount();
    if (now - s_lastCheck > 50) {
        s_lastCheck = now;
        MissionWatchTick();
        EnergizeHostTick();
        LightTweakTick();
    }
    EnergizeHostFrameTick();
    // A window-mode wrapper (dxwnd for example) replaces the import slot after us: call whatever it holds now, so the wrapper still runs. If the slot is still ours, call the real function.
    PeekMessageA_t next = *reinterpret_cast<PeekMessageA_t volatile*>(EXE(0x00D25394));
    if (next == &MyPeekMessageA || !next) next = g_realPeekMessageA;
    return next(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
}

static PeekMessageA_t g_peekThunk = &MyPeekMessageA;
static void PatchPeekMessageCallSite() {
    static const uintptr_t kLoad = EXE(0x00846118);
    static const uint8_t want[6] = { 0x8B, 0x3D, 0x94, 0x53, 0xD2, 0x00 };
    if (memcmp(reinterpret_cast<void*>(kLoad), want, sizeof want) != 0) {
        Log("[dlc] message pump: unexpected bytes at %08x -- tick stays on the import slot", static_cast<unsigned>(kLoad));
        return;
    }
    DWORD old;
    uint8_t* p = reinterpret_cast<uint8_t*>(kLoad);
    if (!VirtualProtect(p, 6, PAGE_EXECUTE_READWRITE, &old)) return;
    const uintptr_t slot = reinterpret_cast<uintptr_t>(&g_peekThunk);
    memcpy(p + 2, &slot, 4);
    VirtualProtect(p, 6, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 6);
    Log("[dlc] message pump: PeekMessageA load at %08x points at the tick (DxWnd-proof)", static_cast<unsigned>(kLoad));
}

static bool HookMainLoop() {
    DWORD oldProtect;
    uintptr_t* iat = reinterpret_cast<uintptr_t*>(EXE(0x00D25394));
    if (!VirtualProtect(iat, sizeof(uintptr_t), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] HookMainLoop: VirtualProtect failed %lu", GetLastError());
        return false;
    }
    g_realPeekMessageA = reinterpret_cast<PeekMessageA_t>(*iat);
    *iat = reinterpret_cast<uintptr_t>(&MyPeekMessageA);
    VirtualProtect(iat, sizeof(uintptr_t), oldProtect, &oldProtect);
    Log("[dlc] HookMainLoop: PeekMessageA hooked at IAT 0x00D25394");
    return true;
}


// Shader permutation miss probe.
//
// sub_4E70A0 looks the 64-bit key up twice (as requested, then reduced by sub_48F3F0); it
// reaches 0x4E725A only when both miss, i.e. the permutation is not in the bank. There:
//   esi = key object (byte [esi] is also the effect index)
//   ebp = shader system; +0x88 = effect records (76 bytes, std::string name at +4), +0x8C count
// The patch replays the two covered instructions (movzx eax,[esi]; mov ecx,[ebp+8Ch]) and
// resumes at 0x4E7263.
static const uintptr_t ADDR_SHADER_MISS        = EXE(0x004E725A);
static const uintptr_t ADDR_SHADER_MISS_RESUME = EXE(0x004E7263);

static uint64_t g_missKeys[1024];
static int      g_missCount   = 0;
static int      g_missTotal   = 0;

// Per-effect key field table, as decoded by sub_4AB430:
//   effRec = *(sys+0x88) + 76*effect          (+60 = descriptor index)
//   desc   = *(sys+0x90) + 24 * *(effRec+60)
//   fields = *desc + 32, count = *(desc+4) & 0x3FFF, 64 bytes each:
//            mask @0, shift @4, weight @24, exactFlag @25
//   value  = mask & (key >> shift)
// Each field is one .fx preprocessor switch; the dump maps a key to its #define set.
static int g_dumpedEffects[64];
static int g_dumpedCount = 0;
