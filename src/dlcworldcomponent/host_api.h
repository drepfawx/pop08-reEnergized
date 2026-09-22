// =================================================================================================
// dlcworldcomponent.dll  <->  dinput8.dll  interface
//
// dlcworldcomponent.dll ports the Xbox 360 DLCWorldComponent / DLCAddon driver onto the PC exe:
//
//   * the two engine calls PC compiled out of World:
//       X360 sub_824C60B8 (World post-load)  -> each component vt[12]()   PC twin sub_952F20
//       X360 sub_824AFAC0 (World slot 8)     -> each component vt[13]()   PC twin sub_942F90
//   * DLCWorldComponent slots 12..19 (X360 vtable 0x8200FAD0)
//   * the DLCAddon family's slots 12..16 (apply / unapply / activate / deactivate / refresh)
//
// dinput8 owns the synthesized class vtables (64-slot rows, one per DLC class); this DLL patches the
// rows it needs at init. dinput8 loads it at the end of RegisterDlcClasses, i.e. after every row is
// built and before any world can load.
// =================================================================================================
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define DWC_ABI_VERSION 2

extern "C" {

struct DwcHost {
    uint32_t size;              // sizeof(DwcHost) as the HOST compiled it
    uint32_t abiVersion;        // DWC_ABI_VERSION

    void     (*LogV)(const char* fmt, va_list ap);
    bool     (*CfgHas)(const char* key);
    // The 64-slot vtable row dinput8 installed for a DLC class (by class typehash), or null.
    void**   (*ClassVtable)(uint32_t classHash);
    // ABI 2: a DLCBehaviorAddon or DLCGraphAddon lifecycle slot fired (12 apply, 13 unapply,
    // 14 activate, 15 deactivate). dinput8 owns the duel-pack apply and the graph merge and pairs them
    // with these, as X360's slots do; it tells the two classes apart by its own addon lists.
    void     (*BehaviorAddonEvent)(void* addon, int slot);
};

__declspec(dllexport) bool DwcInit(const DwcHost* host);

typedef bool (*DwcInitFn)(const DwcHost*);

}  // extern "C"
