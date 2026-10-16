// PeekMessageA IAT hook (0xD25394): our per-frame tick on the game's main thread
typedef BOOL (WINAPI* PeekMessageA_t)(LPMSG, HWND, UINT, UINT, UINT);
static PeekMessageA_t g_realPeekMessageA = nullptr;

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
    return g_realPeekMessageA(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
}

static bool HookMainLoop() {
    DWORD oldProtect;
    uintptr_t* iat = reinterpret_cast<uintptr_t*>(0x00D25394);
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
static const uintptr_t ADDR_SHADER_MISS        = 0x004E725A;
static const uintptr_t ADDR_SHADER_MISS_RESUME = 0x004E7263;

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
