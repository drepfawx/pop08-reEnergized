// A reference slot points to a ref object whose target is valid only with bit 0x10000000 in
// word[2] (sub_6DEC90's idiom)
static void* DerefRefSlot(void* slotValue) {
    uint32_t* r = reinterpret_cast<uint32_t*>(slotValue);
    if (!r) return nullptr;
    if ((r[2] & 0x10000000) == 0) return nullptr;
    return reinterpret_cast<void*>(r[0]);
}

// uid registry lookup: sub_534F20 is __thiscall with ecx = *0xF0E864
static const uintptr_t ADDR_FIND_BY_UID        = EXE(0x00534F20);
static const uintptr_t ADDR_UID_REGISTRY       = EXE(0x00F0E864);   // holds the registry pointer

// Lighting tweakers: inspect and edit the DLC world's light casters live. g_lightDump prints each
// object's head as dwords and floats; put a field's byte offset in g_lightOffset and the writes go
// there. (The forge data matches PS3 and retail PC byte for byte; the Ballroom sun is authored
// R=1 G=29 B=71 at intensity 2.0.)
extern "C" {
    __declspec(dllexport) uint32_t g_lightDump      = 0;   // write 1: dump every light object below
    __declspec(dllexport) uint32_t g_lightDumpWords = 80;  // dwords per object (max 128)
    __declspec(dllexport) uint32_t g_lightQuiet     = 1;   // 1 = only print resident objects
    __declspec(dllexport) uint32_t g_lightApply     = 0;   // write 1: apply the values below
    __declspec(dllexport) uint32_t g_lightTargetUid = 0;   // which uid to write (0 = all in table)
    __declspec(dllexport) uint32_t g_lightOffset    = 0;   // byte offset to write at
    __declspec(dllexport) uint32_t g_lightKind      = 0;   // 0 = 4 floats, 1 = 4 bytes (IColor), 2 = 1 float
    __declspec(dllexport) float    g_lightF0        = 1.0f;
    __declspec(dllexport) float    g_lightF1        = 1.0f;
    __declspec(dllexport) float    g_lightF2        = 1.0f;
    __declspec(dllexport) float    g_lightF3        = 1.0f;
    __declspec(dllexport) uint32_t g_lightB0        = 255; // IColor bytes, written in struct order
    __declspec(dllexport) uint32_t g_lightB1        = 255;
    __declspec(dllexport) uint32_t g_lightB2        = 255;
    __declspec(dllexport) uint32_t g_lightB3        = 255;
}

struct LightEntry { uint32_t uid; const char* name; };
static const LightEntry g_lightTable[] = {
    // every light-ish object in the DLC world
    { 0xBAB7B642u, "EnvArea    DLC_EnvArea_BallRoom_Corrupted" },
    { 0x8E0D4007u, "EnvArea    DLC_EnvArea_Chimney_Corrupted" },
    { 0xB6D48141u, "EnvArea    DLC_EnvArea_Corridor01_Corrupted" },
    { 0xBAB78E4Cu, "EnvArea    DLC_EnvArea_Corridor02_Corrupted" },
    { 0xBAB7AD31u, "EnvArea    DLC_EnvArea_Corridor03_Corrupted" },
    { 0x66484011u, "EnvArea    DLC_EnvArea_Corrupted" },
    { 0xB5ED849Fu, "EnvArea    DLC_EnvArea_EntranceFight_Corrupted" },
    { 0xBAB7983Au, "EnvArea    DLC_EnvArea_Garden_Corrupted" },
    { 0xBAB78371u, "EnvArea    DLC_EnvArea_HammamEntry_Corrupted" },
    { 0xBAB78E26u, "EnvArea    DLC_EnvArea_Hammam_Corrupted" },
    { 0xBAB7835Du, "EnvArea    DLC_EnvArea_ReservoirOutro_Corrupted" },
    { 0xBAB78000u, "EnvArea    DLC_EnvArea_Reservoir_Corrupted" },
    { 0xBAB7A693u, "EnvArea    DLC_EnvArea_Tomb_Corrupted" },
    { 0xBAB7A2A9u, "EnvArea    DLC_EnvArea_Tunnel_Corrupted" },
    { 0x2BD40004u, "OmniLight  (unnamed)" },
    { 0x497903D7u, "OmniLight  (unnamed)" },
    { 0x29ABC24Cu, "OmniLight  (unnamed)" },
    { 0xE8F528F0u, "OmniLight  (unnamed)" },
    { 0xE67A2791u, "OmniLight  (unnamed)" },
    { 0xE83B0615u, "OmniLight  (unnamed)" },
    { 0xE83301ABu, "OmniLight  (unnamed)" },
    { 0xE8330193u, "OmniLight  (unnamed)" },
    { 0xE833017Bu, "OmniLight  (unnamed)" },
    { 0xE8330117u, "OmniLight  (unnamed)" },
    { 0xE24AA22Eu, "OmniLight  (unnamed)" },
    { 0xE65C899Bu, "OmniLight  (unnamed)" },
    { 0xE6398FBBu, "OmniLight  (unnamed)" },
    { 0x4AAE0085u, "OmniLight  GFX_DynLight_Sparkle" },
    { 0x7961BE97u, "OmniLight  GFX_Generic_Healing_Explode_Begining_Light" },
    { 0x79618AC5u, "OmniLight  GFX_Generic_Healing_Explode_Light" },
    { 0x3905B34Cu, "OmniLight  GFX_MonsterX_Generic_OmniLight" },
    { 0xD75C4728u, "OmniLight  Light_Sword" },
    { 0xBAB7B649u, "PopEnvArea DLC_EnvArea_BallRoom_Healed" },
    { 0x8E0D4000u, "PopEnvArea DLC_EnvArea_Chimney_Healed" },
    { 0xB6D4813Au, "PopEnvArea DLC_EnvArea_Corridor01_Healed" },
    { 0xBAB78E53u, "PopEnvArea DLC_EnvArea_Corridor02_Healed" },
    { 0xBAB7AD38u, "PopEnvArea DLC_EnvArea_Corridor03_Healed" },
    { 0xB5ED8496u, "PopEnvArea DLC_EnvArea_EntranceFight_Healed" },
    { 0xBAB79841u, "PopEnvArea DLC_EnvArea_Garden_Healed" },
    { 0xBAB78378u, "PopEnvArea DLC_EnvArea_HammamEntry_Healed" },
    { 0xBAB78E2Du, "PopEnvArea DLC_EnvArea_Hammam_Healed" },
    { 0x82ABE2B2u, "PopEnvArea DLC_EnvArea_Healed" },
    { 0xBAB78364u, "PopEnvArea DLC_EnvArea_ReservoirOutro_Healed" },
    { 0xBAB78007u, "PopEnvArea DLC_EnvArea_Reservoir_Healed" },
    { 0xBAB7A69Au, "PopEnvArea DLC_EnvArea_Tomb_Healed" },
    { 0xBAB7A2B0u, "PopEnvArea DLC_EnvArea_Tunnel_Healed" },
    { 0x66484642u, "PostFX     Post Effects_DLCWorld_DLC_Corrupted" },
    { 0x66484660u, "SkyDome    SkyDome_DLCWORLD_DLC_Corrupted" },
    { 0xBAB7B643u, "SkyLight   DLC_Skylight_BallRoom_Corrupted" },
    { 0x8E0D400Eu, "SkyLight   DLC_Skylight_Chimney_Corrupted" },
    { 0xB6D48142u, "SkyLight   DLC_Skylight_Corridor01_Corrupted" },
    { 0xBAB78E4Du, "SkyLight   DLC_Skylight_Corridor02_Corrupted" },
    { 0xBAB7AD32u, "SkyLight   DLC_Skylight_Corridor03_Corrupted" },
    { 0x66484631u, "SkyLight   DLC_Skylight_Corrupted" },
    { 0xB5ED8497u, "SkyLight   DLC_Skylight_EntranceFight_Corrupted" },
    { 0xBAB7983Bu, "SkyLight   DLC_Skylight_Garden_Corrupted" },
    { 0xBAB78372u, "SkyLight   DLC_Skylight_HammamEntry_Corrupted" },
    { 0xBAB78E27u, "SkyLight   DLC_Skylight_Hammam_Corrupted" },
    { 0xBAB7835Eu, "SkyLight   DLC_Skylight_ReservoirOutro_Corrupted" },
    { 0xBAB78001u, "SkyLight   DLC_Skylight_Reservoir_Corrupted" },
    { 0xBAB7A694u, "SkyLight   DLC_Skylight_Tomb_Corrupted" },
    { 0xBAB7A2AAu, "SkyLight   DLC_Skylight_Tunnel_Corrupted" },
};
static const int g_lightCount = static_cast<int>(sizeof(g_lightTable) / sizeof(g_lightTable[0]));

static void* LightFindObject(uint32_t uid) {
    typedef void* (__thiscall *FindByUidFn)(void* registry, uint32_t uid);
    __try {
        void* reg = *reinterpret_cast<void**>(ADDR_UID_REGISTRY);
        if (!reg || IsBadReadPtr(reg, 4)) return nullptr;
        return reinterpret_cast<FindByUidFn>(ADDR_FIND_BY_UID)(reg, uid);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

static void LightDumpOne(const LightEntry* e, bool quiet) {
    void* o = LightFindObject(e->uid);
    if (!o || IsBadReadPtr(o, 16)) {
        if (!quiet) Log("[dlc] lightdump %-52s uid=%08X  NOT RESIDENT", e->name, e->uid);
        return;
    }
    // Light is 272 bytes and OmniLight more; read what is asked, clamped to mapped memory
    uint32_t words = g_lightDumpWords ? g_lightDumpWords : 80;
    if (words > 128) words = 128;
    while (words > 8 && IsBadReadPtr(o, words * 4)) words -= 8;
    uint32_t* w = reinterpret_cast<uint32_t*>(o);
    float*    f = reinterpret_cast<float*>(o);
    // fields start at +0x10 (vtable, handle index, two more)
    Log("[dlc] lightdump %-52s uid=%08X obj=%p  (%u words)", e->name, e->uid, o, words);
    for (uint32_t i = 0; i + 8 <= words; i += 8) {
        Log("[dlc]    +%03X w: %08X %08X %08X %08X %08X %08X %08X %08X",
            i * 4, w[i], w[i+1], w[i+2], w[i+3], w[i+4], w[i+5], w[i+6], w[i+7]);
        Log("[dlc]    +%03X f: %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f",
            i * 4, f[i], f[i+1], f[i+2], f[i+3], f[i+4], f[i+5], f[i+6], f[i+7]);
    }
}

static void LightTweakTick() {
    if (g_lightDump) {
        g_lightDump = 0;
        Log("[dlc] lightdump: --- %d objects ---", g_lightCount);
        for (int i = 0; i < g_lightCount; ++i) LightDumpOne(&g_lightTable[i], g_lightQuiet != 0);
    }
    if (!g_lightApply) return;
    g_lightApply = 0;
    if (g_lightOffset > 1024) {
        Log("[dlc] lighttweak: refusing, g_lightOffset=%u out of range (run g_lightDump first)",
            g_lightOffset);
        return;
    }
    int n = 0;
    for (int i = 0; i < g_lightCount; ++i) {
        if (g_lightTargetUid && g_lightTable[i].uid != g_lightTargetUid) continue;
        void* o = LightFindObject(g_lightTable[i].uid);
        if (!o || IsBadReadPtr(o, g_lightOffset + 16)) continue;
        __try {
            uint8_t* p8 = reinterpret_cast<uint8_t*>(o) + g_lightOffset;
            if (g_lightKind == 1) {
                p8[0] = static_cast<uint8_t>(g_lightB0); p8[1] = static_cast<uint8_t>(g_lightB1);
                p8[2] = static_cast<uint8_t>(g_lightB2); p8[3] = static_cast<uint8_t>(g_lightB3);
            } else {
                float* pf = reinterpret_cast<float*>(p8);
                pf[0] = g_lightF0;
                if (g_lightKind == 0) { pf[1] = g_lightF1; pf[2] = g_lightF2; pf[3] = g_lightF3; }
            }
            ++n;
            Log("[dlc] lighttweak: wrote %s at +%u (kind=%u)", g_lightTable[i].name, g_lightOffset, g_lightKind);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[dlc] lighttweak: FAULT writing %s", g_lightTable[i].name);
        }
    }
    Log("[dlc] lighttweak: %d object(s) written", n);
}
