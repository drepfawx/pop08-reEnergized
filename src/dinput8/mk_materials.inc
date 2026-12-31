// Mourning King material reset before each King spawn.
//
// The King's effects edit his shared materials while they play and restore them when they end
// (FXProperty MustRestoreValue): FX_CIN_Combat_King_Apparition / _Disparition multiply DiffuseColor,
// SpecColor, ReflectionColor and the RimLightingExtend's RimColor; FX_Weak_Stat_MK_DLC and
// FX_MK_Energie_State drive RimColor and RimLightingWidth. When an effect is cut off before it ends
// (the King leaving at the end of a fight), the restore never runs and the edited values stay in the
// materials. Our port keeps the King's lod_dlc bundle (ACT_King_Cor) resident after the first fight,
// so the next King spawns from the edited materials: measured in fight 2, corrupted_01 and the cape at
// 43-55 % of their authored diffuse, the rim colour at 36-47 % and its width 1.03-1.24 instead of 0.25.
// The effects then build on those values (the energy state's per-entity rim copy inherits the wide
// rim), which is the King rendering cyan with the cape dark. Loading a save loads the bundle fresh,
// which is why only consecutive fights showed it.
//
// The hit flash (ACT_Corrupted_king_hit_fx, unlit cyan overlay drawn over the whole King) is hidden by
// its alpha test at 255 and revealed by lowering it; left at 50 after fight 1 it showed as a cyan skull
// pattern over the King in the next fight's cutscene.
//
// So before each King spawn (the spawner asking for the King template, uid 0x8DF08066, which precedes
// the intro cutscene) the values the effects edit are put back to the ones authored in
// DataPC_lod_dlc.forge. Writing back authored values is idempotent, so a clean bundle is untouched.
// Checked live: restoring these values in a running game turns a leaked King back to the console look.
// DLC_NO_MK_MATERIAL_RESET disables it.
static bool g_noMkMaterialReset = false;

static const uint32_t VT_EKAPOPMATERIAL    = EXE(0x00DA1468);
static const uint32_t VT_RIMLIGHTINGEXTEND = EXE(0x00DA1758);
static const uint32_t UID_KING_TEMPLATE    = 0x8DF08066u;

// EKAPopMaterial: AlphaTestValue = byte +9 (in the flags at +8: BlendMode low bits of +8, TwoSided +0xC bit 0,
// Unlit/GlowEnabled/FogDisabled = +0xB bits 0x80/0x20/0x10), DiffuseColor +0x70, SpecColor +0x80,
// ReflectionColor +0x90 (r, g, b, a floats). The forge lists material colours as (a, r, g, b); these are the r, g, b.
struct KingMaterial { uint32_t uid; const char* name; uint8_t alphaTest; float diffuse[3]; float spec[3]; };
static const KingMaterial g_kingMaterials[] = {
    { 0x8DF08060u, "ACT_King_corrupted_01",       0, { 0.317647f, 0.427451f, 0.509804f }, { 0.509804f, 0.6f, 0.686275f } },
    { 0x8DF08061u, "ACT_King_corrupted_02",       0, { 0.329412f, 0.486275f, 0.6f      }, { 0.509804f, 0.6f, 0.686275f } },
    { 0x8DF08062u, "ACT_King_corrupted_03",       0, { 0.317647f, 0.427451f, 0.509804f }, { 0.509804f, 0.6f, 0.686275f } },
    { 0x337A000Cu, "ACT_Corrupted_King_cape",   128, { 0.329412f, 0.486275f, 0.6f      }, { 0.509804f, 0.6f, 0.686275f } },
    { 0x727504B3u, "ACT_King_Eye",              128, { 0.113725f, 0.835294f, 0.976471f }, { 0.5f, 0.5f, 0.5f } },
    { 0x86AB0014u, "ACT_Corrupted_king_hit_fx", 255, { 0.066667f, 0.733333f, 1.0f      }, { 0.5f, 0.5f, 0.5f } },
};

// RimLightingExtend_KingCorrupted (MaterialExtands of every King material): RimColor +0x20 (r, g, b),
// RimLightingWidth +0x30, RimLightingIntensity +0x34
static const uint32_t UID_KING_RIM = 0xE0104ADEu;
static const float    g_kingRimColor[3] = { 0.168627f, 0.321569f, 0.376471f };
static const float    g_kingRimWidth = 0.25f, g_kingRimIntensity = 0.5f;

static void* KingFindByUid(uint32_t uid) {
    typedef void* (__thiscall *FindByUidFn)(void* registry, uint32_t uid);
    __try {
        void* reg = *reinterpret_cast<void**>(EXE(0x00F0E864));
        if (!reg) return nullptr;
        return reinterpret_cast<FindByUidFn>(EXE(0x00534F20))(reg, uid);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

// writes n floats when any differs from the authored value; returns whether it wrote
static bool KingRestoreFloats(float* cur, const float* want, int n) {
    bool differs = false;
    for (int i = 0; i < n; ++i) if (fabsf(cur[i] - want[i]) > 0.0005f) differs = true;
    if (differs) for (int i = 0; i < n; ++i) cur[i] = want[i];
    return differs;
}

static const float kWhite[3] = { 1.0f, 1.0f, 1.0f };

static void ResetKingMaterials() {
    if (g_noMkMaterialReset) return;
    int fixed = 0;
    for (const KingMaterial& m : g_kingMaterials) {
        uint8_t* o = static_cast<uint8_t*>(KingFindByUid(m.uid));
        if (!o) continue;                                   // bundle not resident yet: loads authored
        __try {
            if (*reinterpret_cast<uint32_t*>(o) != VT_EKAPOPMATERIAL) {
                Log("[mkmat] %s uid=%08x obj=%p is not an EKAPopMaterial -- skipped", m.name, m.uid, o);
                continue;
            }
            float* d = reinterpret_cast<float*>(o + 0x70);
            const float before[3] = { d[0], d[1], d[2] };
            bool w = KingRestoreFloats(d, m.diffuse, 3);
            w |= KingRestoreFloats(reinterpret_cast<float*>(o + 0x80), m.spec, 3);
            w |= KingRestoreFloats(reinterpret_cast<float*>(o + 0x90), kWhite, 3);
            uint8_t* at = o + 9;
            const uint8_t atBefore = *at;
            if (atBefore != m.alphaTest) { *at = m.alphaTest; w = true; }
            if (w) {
                ++fixed;
                Log("[mkmat] %s restored (diffuse was %.3f %.3f %.3f, alpha test %u)", m.name,
                    before[0], before[1], before[2], atBefore);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[mkmat] %s obj=%p unreadable", m.name, o);
        }
    }
    if (uint8_t* r = static_cast<uint8_t*>(KingFindByUid(UID_KING_RIM))) {
        __try {
            if (*reinterpret_cast<uint32_t*>(r) == VT_RIMLIGHTINGEXTEND) {
                float* c = reinterpret_cast<float*>(r + 0x20);
                const float before[5] = { c[0], c[1], c[2], c[4], c[5] };
                const float wantWI[2] = { g_kingRimWidth, g_kingRimIntensity };
                bool w = KingRestoreFloats(c, g_kingRimColor, 3);
                w |= KingRestoreFloats(c + 4, wantWI, 2);
                if (w) {
                    ++fixed;
                    Log("[mkmat] RimLightingExtend_KingCorrupted restored (colour was %.3f %.3f %.3f, "
                        "width %.3f, intensity %.3f)", before[0], before[1], before[2], before[3], before[4]);
                }
            } else {
                Log("[mkmat] rim extension uid=%08x obj=%p has an unexpected vtable -- skipped", UID_KING_RIM, r);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[mkmat] rim extension obj=%p unreadable", r);
        }
    }
    if (fixed) Log("[mkmat] King spawn: %d leaked material value set(s) restored", fixed);
}
