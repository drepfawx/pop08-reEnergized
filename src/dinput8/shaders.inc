// field descriptor name: std::string at +36 (inline when length < 16), length +52, capacity +56
static const char* FieldName(const uint8_t* f) {
    uint32_t len = *reinterpret_cast<const uint32_t*>(f + 52);
    uint32_t cap = *reinterpret_cast<const uint32_t*>(f + 56);
    const char* p = (cap < 16) ? reinterpret_cast<const char*>(f + 36)
                               : *reinterpret_cast<const char* const*>(f + 36);
    if (!p || len == 0) return "";
    return p;
}

// locate an effect's field table; false if anything looks wrong
static bool EffectFields(void* sys, uint32_t effIdx, uint32_t* outFields, uint32_t* outCount) {
    uint8_t*  sp     = reinterpret_cast<uint8_t*>(sys);
    uint32_t  effArr = *reinterpret_cast<uint32_t*>(sp + 0x88);
    uint32_t  effCnt = *reinterpret_cast<uint32_t*>(sp + 0x8C) & 0x3FFF;
    if (effIdx >= effCnt) return false;
    uint32_t descIdx = *reinterpret_cast<uint32_t*>(effArr + 76 * effIdx + 60);
    uint32_t desc    = *reinterpret_cast<uint32_t*>(sp + 0x90) + 24 * descIdx;
    *outFields = *reinterpret_cast<uint32_t*>(desc) + 32;
    *outCount  = *reinterpret_cast<uint32_t*>(desc + 4) & 0x3FFF;
    return *outCount <= 512;
}

// decode one key into its macro values: value = mask & (key >> shift), as sub_4AB430 does
static void DumpKeyDefines(void* sys, uint32_t effIdx, uint64_t key) {
    __try {
        uint32_t fields, count;
        if (!EffectFields(sys, effIdx, &fields, &count)) { Log("[dlc]   (no field table)"); return; }
        char line[900]; line[0] = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* f = reinterpret_cast<const uint8_t*>(fields + 64 * i);
            uint32_t mask = *reinterpret_cast<const uint32_t*>(f);
            if (!mask) continue;                       // not part of this effect's key
            uint32_t shift = *reinterpret_cast<const uint32_t*>(f + 4);
            uint32_t val   = static_cast<uint32_t>((key >> shift) & mask);
            const char* nm = FieldName(f);
            char t[96];
            if (nm && nm[0]) sprintf(t, "%s=%u ", nm, val);
            else             sprintf(t, "<s%u>=%u ", shift, val);
            if (strlen(line) + strlen(t) < sizeof(line) - 1) strcat(line, t);
        }
        Log("[dlc]   DEFINES %s", line);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc]   DEFINES decode FAULTED");
    }
}

static void DumpEffectFields(void* sys, uint32_t effIdx, const char* effName) {
    for (int i = 0; i < g_dumpedCount; ++i) if (g_dumpedEffects[i] == (int)effIdx) return;
    if (g_dumpedCount >= 64) return;
    g_dumpedEffects[g_dumpedCount++] = (int)effIdx;
    __try {
        uint8_t* sp = reinterpret_cast<uint8_t*>(sys);
        uint32_t effArr = *reinterpret_cast<uint32_t*>(sp + 0x88);
        uint32_t effCnt = *reinterpret_cast<uint32_t*>(sp + 0x8C) & 0x3FFF;
        if (effIdx >= effCnt) { Log("[dlc]   effect %u out of range (count %u)", effIdx, effCnt); return; }
        uint32_t descIdx = *reinterpret_cast<uint32_t*>(effArr + 76 * effIdx + 60);
        uint32_t desc    = *reinterpret_cast<uint32_t*>(sp + 0x90) + 24 * descIdx;
        uint32_t fields  = *reinterpret_cast<uint32_t*>(desc) + 32;
        uint32_t count   = *reinterpret_cast<uint32_t*>(desc + 4) & 0x3FFF;
        Log("[dlc] ==== EFFECT %u '%s' descIdx=%u fields=%u ====", effIdx, effName, descIdx, count);
        for (uint32_t i = 0; i < count && i < 128; ++i) {
            uint8_t* f = reinterpret_cast<uint8_t*>(fields + 64 * i);
            uint32_t mask  = *reinterpret_cast<uint32_t*>(f);
            uint32_t shift = *reinterpret_cast<uint32_t*>(f + 4);
            uint8_t  w     = f[24];
            uint8_t  ex    = f[25];
            char hex[3 * 40 + 1]; hex[0] = 0;
            for (int b = 8; b < 24; ++b) { char t[4]; sprintf(t, "%02X ", f[b]); strcat(hex, t); }
            char tail[3 * 40 + 1]; tail[0] = 0;
            for (int b = 26; b < 64; ++b) { char t[4]; sprintf(t, "%02X ", f[b]); strcat(tail, t); }
            // printable rendering of the whole descriptor
            char asc[65];
            for (int b = 0; b < 64; ++b) asc[b] = (f[b] >= 32 && f[b] < 127) ? (char)f[b] : '.';
            asc[64] = 0;
            uint32_t nlen = *reinterpret_cast<uint32_t*>(f + 52);
            uint32_t ncap = *reinterpret_cast<uint32_t*>(f + 56);
            Log("[dlc]   f%02u mask=%08X shift=%2u w=%3u exact=%u nlen=%u cap=%u name='%s' | %s| %s| \"%s\"",
                i, mask, shift, w, ex, nlen, ncap, FieldName(f), hex, tail, asc);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc]   effect %u field dump FAULTED", effIdx);
    }
}

// Diagnostic: dump every effect descriptor once. sub_4AB430 rewrites the key's byte 0 through a
// three-step descriptor chain before lookup, and the 76-byte effect record / 24-byte descriptor
// record may carry constant defines, so both are hexdumped whole.
static bool g_dumpedAll = false;

static void DumpAllEffects(void* sys) {
    if (g_dumpedAll) return;
    g_dumpedAll = true;
    __try {
        uint8_t*  sp     = reinterpret_cast<uint8_t*>(sys);
        uint32_t  effArr = *reinterpret_cast<uint32_t*>(sp + 0x88);
        uint32_t  effCnt = *reinterpret_cast<uint32_t*>(sp + 0x8C) & 0x3FFF;
        uint32_t  dscArr = *reinterpret_cast<uint32_t*>(sp + 0x90);
        uint32_t  dscCnt = *reinterpret_cast<uint32_t*>(sp + 0x94) & 0x3FFF;
        Log("[dlc] ######## ALL EFFECTS: count=%u effArr=%08X dscArr=%08X dscCnt=%u ########",
            effCnt, effArr, dscArr, dscCnt);
        for (uint32_t e = 0; e < effCnt && e < 256; ++e) {
            uint8_t* rec = reinterpret_cast<uint8_t*>(effArr + 76 * e);
            // effect name: std::string at +4 (inline when capacity < 16)
            uint32_t nlen = *reinterpret_cast<uint32_t*>(rec + 24);
            uint32_t ncap = *reinterpret_cast<uint32_t*>(rec + 28);
            const char* nm = (ncap < 16) ? reinterpret_cast<const char*>(rec + 4)
                                         : *reinterpret_cast<const char**>(rec + 4);
            if (!nm) nm = "<null>";
            uint32_t descIdx = *reinterpret_cast<uint32_t*>(rec + 60);
            char raw[76 * 3 + 1]; raw[0] = 0;
            for (int b = 0; b < 76; ++b) { char t[4]; sprintf(t, "%02X", rec[b]); strcat(raw, t); }
            Log("[dlc] EFF %3u '%s' nlen=%u descIdx=%u rec=%s", e, nm, nlen, descIdx, raw);
            // key canonicalization rules (sub_48F3F0): {maskLo, maskHi, valLo, valHi} at rec+68, count
            // rec+72 & 0x3FFF; a key matching (key & mask) == val keeps only val's bits
            {
                const uint32_t* rules = *reinterpret_cast<uint32_t**>(rec + 68);
                const uint32_t nrules = *reinterpret_cast<uint32_t*>(rec + 72) & 0x3FFF;
                for (uint32_t k = 0; rules && k < nrules && k < 512; ++k)
                    Log("[dlc]     canon %3u mask=%08X%08X val=%08X%08X", k,
                        rules[4 * k + 1], rules[4 * k], rules[4 * k + 3], rules[4 * k + 2]);
            }

            uint8_t* dsc = reinterpret_cast<uint8_t*>(dscArr + 24 * descIdx);
            char draw[24 * 3 + 1]; draw[0] = 0;
            for (int b = 0; b < 24; ++b) { char t[4]; sprintf(t, "%02X", dsc[b]); strcat(draw, t); }
            uint32_t fields = *reinterpret_cast<uint32_t*>(dsc) + 32;
            uint32_t count  = *reinterpret_cast<uint32_t*>(dsc + 4) & 0x3FFF;
            Log("[dlc]     desc[%u]=%s fields=%u", descIdx, draw, count);
            if (count > 512) continue;
            for (uint32_t i = 0; i < count; ++i) {
                uint8_t* f = reinterpret_cast<uint8_t*>(fields + 64 * i);
                uint32_t mask = *reinterpret_cast<uint32_t*>(f);
                uint32_t shift = *reinterpret_cast<uint32_t*>(f + 4);
                // every row, mask==0 included: the global row order lets names be cross-filled
                Log("[dlc]     r%03u m=%08X s=%2u w=%3u ex=%u nlen=%u cap=%u n='%s'",
                    i, mask, shift, f[24], f[25],
                    *reinterpret_cast<uint32_t*>(f + 52), *reinterpret_cast<uint32_t*>(f + 56),
                    FieldName(f));
            }
        }
        Log("[dlc] ######## END ALL EFFECTS ########");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] ALL EFFECTS dump FAULTED");
    }
}

extern "C" void __cdecl LogShaderMiss(uint32_t keyLo, uint32_t keyHi, void* sys) {
    ++g_missTotal;
    uint64_t key = (static_cast<uint64_t>(keyHi) << 32) | keyLo;
    for (int i = 0; i < g_missCount; ++i) if (g_missKeys[i] == key) return;   // dedupe: draw-time path
    if (g_missCount >= 1024) return;
    g_missKeys[g_missCount++] = key;

    const char* name = "<unresolved>";
    __try {
        uint8_t*  sp    = reinterpret_cast<uint8_t*>(sys);
        uint32_t  count = *reinterpret_cast<uint32_t*>(sp + 0x8C) & 0x3FFF;
        uint32_t  idx   = keyLo & 0xFF;                       // byte 0 == effect index
        uintptr_t rec;
        if (idx >= count) {
            rec = reinterpret_cast<uintptr_t>(sp + 0xA8);     // this+42, the default entry
        } else {
            rec = *reinterpret_cast<uint32_t*>(sp + 0x88) + 76 * idx + 4;
        }
        // std::string small-string layout, as the engine reads it
        name = (*reinterpret_cast<uint32_t*>(rec + 24) < 0x10)
             ? reinterpret_cast<const char*>(rec + 4)
             : *reinterpret_cast<const char**>(rec + 4);
        if (!name) name = "<null>";
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        name = "<fault>";
    }
    Log("[dlc] SHADER MISS key=%08X%08X effect=%u name=%s  (unique %d, total %d)",
        keyHi, keyLo, keyLo & 0xFF, name, g_missCount, g_missTotal);
    DumpAllEffects(sys);
    DumpEffectFields(sys, keyLo & 0xFF, name);
    DumpKeyDefines(sys, keyLo & 0xFF, key);
}

static inline int PopCount32(uint32_t v) {
    v = v - ((v >> 1) & 0x55555555);
    v = (v & 0x33333333) + ((v >> 2) & 0x33333333);
    return (((v + (v >> 4)) & 0x0F0F0F0F) * 0x01010101) >> 24;
}

extern "C" void* __cdecl TryResolveShaderMiss(uint32_t keyLo, uint32_t keyHi, void* sys, void* cache) {
    if (!sys) return nullptr;
    __try {
        uint8_t* masterReg = reinterpret_cast<uint8_t*>(sys) + 0x2C;
        typedef void* (__thiscall *LookupFn)(void* self, uint32_t lo, uint32_t hi);
        LookupFn lookup = reinterpret_cast<LookupFn>(EXE(0x004A5CF0));

        // 1. already in the master registry sys+0x2C?
        uint32_t* res = reinterpret_cast<uint32_t*>(lookup(masterReg, keyLo, keyHi));
        uint32_t endAddr = *reinterpret_cast<uint32_t*>(masterReg) + 16 * (*reinterpret_cast<uint32_t*>(masterReg + 4) & 0x3FFF);
        if (reinterpret_cast<uintptr_t>(res) != endAddr && res[0] == keyLo && res[1] == keyHi && res[2]) {
            Log("[dlc] SHADER RESOLVED (master registry): %08X%08X -> %p", keyHi, keyLo, reinterpret_cast<void*>(res[2]));
            return reinterpret_cast<void*>(res[2]);
        }

        // 2. load from EKShadersPC.BIN via sub_4E6E70 on dword_F30D40
        void* loader = *reinterpret_cast<void**>(EXE(0x00F30D40));
        if (loader) {
            typedef char (__thiscall *LoadShaderFn)(void* self, uint32_t lo, uint32_t hi);
            char ok = reinterpret_cast<LoadShaderFn>(EXE(0x004E6E70))(loader, keyLo, keyHi);
            if (ok) {
                res = reinterpret_cast<uint32_t*>(lookup(masterReg, keyLo, keyHi));
                endAddr = *reinterpret_cast<uint32_t*>(masterReg) + 16 * (*reinterpret_cast<uint32_t*>(masterReg + 4) & 0x3FFF);
                if (reinterpret_cast<uintptr_t>(res) != endAddr && res[0] == keyLo && res[1] == keyHi && res[2]) {
                    Log("[dlc] SHADER LOADED & RESOLVED from EKShadersPC.BIN: %08X%08X -> %p", keyHi, keyLo, reinterpret_cast<void*>(res[2]));
                    return reinterpret_cast<void*>(res[2]);
                }
            }
        }

        // 3. fallback: fuzzy match among compiled permutations of the same effect (keyLo & 0xFF)
        uint32_t* base = *reinterpret_cast<uint32_t**>(masterReg);
        uint32_t count = *reinterpret_cast<uint32_t*>(masterReg + 4) & 0x3FFF;
        uint8_t targetEffect = static_cast<uint8_t>(keyLo & 0xFF);
        void* bestShader = nullptr;
        int bestDist = 999999;
        uint32_t bestKeyLo = 0, bestKeyHi = 0;

        if (base && count > 0 && count < 65536) {
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t* entry = base + 4 * i;
                if ((entry[0] & 0xFF) == targetEffect && entry[2]) {
                    uint32_t diffLo = entry[0] ^ keyLo;
                    uint32_t diffHi = entry[1] ^ keyHi;
                    int dist = PopCount32(diffLo) + PopCount32(diffHi);
                    if (dist < bestDist) {
                        bestDist = dist;
                        bestShader = reinterpret_cast<void*>(entry[2]);
                        bestKeyLo = entry[0];
                        bestKeyHi = entry[1];
                    }
                }
            }
        }

        if (bestShader) {
            Log("[dlc] SHADER FUZZY MATCHED for %08X%08X (effect %u): closest=%08X%08X (dist %d) -> %p",
                keyHi, keyLo, targetEffect, bestKeyHi, bestKeyLo, bestDist, bestShader);
            return bestShader;
        }

        Log("[dlc] SHADER MISS UNRESOLVED for %08X%08X (effect %u)", keyHi, keyLo, targetEffect);
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] TryResolveShaderMiss FAULTED for %08X%08X", keyHi, keyLo);
        return nullptr;
    }
}

static void* g_resolvedShader = nullptr;

static const uintptr_t kExe4E7371 = EXE(0x004E7371);
__declspec(naked) void ShaderMissProbe() {
    __asm {
        pushad
        pushfd
        push edi                        // cache
        push ebp                        // shader system
        mov  eax, [esi + 4]
        push eax                        // key hi
        mov  eax, [esi]
        push eax                        // key lo
        call TryResolveShaderMiss
        add  esp, 16
        test eax, eax
        jz   OriginalMissPath

        // Hand the shader to the engine's insert-and-register path (0x4E7371) as if sub_4AB430 had
        // produced it: shader in the arg_4 slot ([esp+3Ch] here), then
        // `if (!shader+49) { sub_4AD280(cache, key, shader); sub_4AEC20(ebp+14h, key -> shader) }`.
        // Registration matters: the evictor sub_4C5A60 frees a shader and removes only its registered keys,
        // so an unregistered borrowed key would keep a dangling pointer (AV in sub_48DC50).
        mov  g_resolvedShader, eax
        popfd
        popad
        mov  eax, g_resolvedShader
        mov  [esp + 3Ch], eax           // arg_4 = the shader, read back into ebx at 0x004E7371
        mov  edx, kExe4E7371
        jmp  edx

    OriginalMissPath:
        popfd
        popad
        // log the unresolved miss
        pushad
        pushfd
        push ebp
        mov  eax, [esi + 4]
        push eax
        mov  eax, [esi]
        push eax
        call LogShaderMiss
        add  esp, 12
        popfd
        popad
        movzx eax, byte ptr [esi]       // replayed originals
        mov  ecx, [ebp + 8Ch]
        jmp  ADDR_SHADER_MISS_RESUME
    }
}

static bool PatchShaderMissProbe() {
    DWORD oldProtect;
    if (!VirtualProtect(reinterpret_cast<void*>(ADDR_SHADER_MISS), 5,
                        PAGE_EXECUTE_READWRITE, &oldProtect)) {
        Log("[dlc] shader-miss probe: VirtualProtect failed: %lu", GetLastError());
        return false;
    }
    uint8_t* q = reinterpret_cast<uint8_t*>(ADDR_SHADER_MISS);
    if (q[0] != 0x0F || q[1] != 0xB6 || q[2] != 0x06 || q[3] != 0x8B || q[4] != 0x8D) {
        VirtualProtect(reinterpret_cast<void*>(ADDR_SHADER_MISS), 5, oldProtect, &oldProtect);
        Log("[dlc] shader-miss probe: unexpected bytes %02X %02X %02X %02X %02X, NOT patching",
            q[0], q[1], q[2], q[3], q[4]);
        return false;
    }
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&ShaderMissProbe)
                                       - (ADDR_SHADER_MISS + 5));
    q[0] = 0xE9;
    memcpy(q + 1, &rel, 4);
    VirtualProtect(reinterpret_cast<void*>(ADDR_SHADER_MISS), 5, oldProtect, &oldProtect);
    Log("[dlc] shader-miss probe: installed at %#x", ADDR_SHADER_MISS);
    return true;
}


// Diagnostic: shader-bank open sub_4E8650. Two IO paths, chosen by the byte at this+1880:
//   flag != 0 -> streamed/compressed reader (vtable +40 read, +100 seek)
//   flag == 0 -> plain file IO: sub_4EAE50 (open), sub_4EAF10 (read), sub_4EAF40 (seek)
// Logs the flag and the path at this+340.
static const uintptr_t ADDR_BANK_OPEN = EXE(0x004E8650);
static uint8_t g_bankOpenOrig[6];

static bool g_forcePlainBank = false;

extern "C" void __cdecl LogBankOpen(void* self) {
    __try {
        uint8_t* p = reinterpret_cast<uint8_t*>(self);
        Log("[dlc] shader bank open: flag(this+1880)=%u  path='%s'",
            p[1880], reinterpret_cast<const char*>(p + 340));
        // The engine asks for '.\EKShadersPC.BIN' with flag=1 (served from EKShadersPCCompress.bin).
        // Clearing the flag reads an uncompressed EKShadersPC.BIN from disk through the plain path, which
        // avoids the container's unidentified 4-byte per-block hash. The flag lives in the object, so later
        // reads and seeks stay consistent.
        if (g_forcePlainBank) {
            if (p[1880] == 0) {
                Log("[dlc]   flag already 0, nothing to force");
            } else {
                p[1880] = 0;
                Log("[dlc]   FORCED flag=0: reading uncompressed '%s' via plain file IO",
                    reinterpret_cast<const char*>(p + 340));
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("[dlc] shader bank open: probe FAULTED");
    }
}

static uintptr_t g_bankOpenResume = 0;

__declspec(naked) void BankOpenProbe() {
    __asm {
        pushad
        pushfd
        push ecx                  // __thiscall: ecx = this
        call LogBankOpen
        add  esp, 4
        popfd
        popad
        jmp  dword ptr [g_bankOpenResume]
    }
}

static bool PatchBankOpenProbe() {
    DWORD op;
    uint8_t* q = reinterpret_cast<uint8_t*>(ADDR_BANK_OPEN);
    // prologue `sub esp,8` (3) + `push ebp` (1) + `mov ebp,ecx` (2) = 6 bytes, all relocatable; resume
    // at +6
    if (!VirtualProtect(q, 6, PAGE_EXECUTE_READWRITE, &op)) return false;
    if (q[0] != 0x83 || q[1] != 0xEC || q[2] != 0x08 || q[3] != 0x55) {
        VirtualProtect(q, 6, op, &op);
        Log("[dlc] shader-bank open probe: unexpected prologue %02X %02X %02X %02X, NOT patching",
            q[0], q[1], q[2], q[3]);
        return false;
    }
    memcpy(g_bankOpenOrig, q, 6);
    // trampoline: original bytes + jmp back
    uint8_t* tr = reinterpret_cast<uint8_t*>(VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE,
                                                          PAGE_EXECUTE_READWRITE));
    if (!tr) { VirtualProtect(q, 6, op, &op); return false; }
    memcpy(tr, g_bankOpenOrig, 6);
    tr[6] = 0xE9;
    *reinterpret_cast<int32_t*>(tr + 7) = static_cast<int32_t>((ADDR_BANK_OPEN + 6) - reinterpret_cast<uintptr_t>(tr + 11));
    g_bankOpenResume = reinterpret_cast<uintptr_t>(tr);
    int32_t rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&BankOpenProbe) - (ADDR_BANK_OPEN + 5));
    q[0] = 0xE9; memcpy(q + 1, &rel, 4); q[5] = 0x90;   // nop the split byte
    VirtualProtect(q, 6, op, &op);
    Log("[dlc] shader-bank open probe: installed at %#x (tramp %p)", ADDR_BANK_OPEN, tr);
    return true;
}
