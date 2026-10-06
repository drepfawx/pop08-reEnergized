// =================================================================================================
// saveload.dll  <->  dinput8.dll  interface
//
// saveload.dll ports the Xbox 360 build's DLC-aware save/load behaviour onto the PC exe. It reads and
// patches the exe directly (fixed base, no ASLR). What crosses the boundary:
//
//   LogV / CfgHas            one log file, one config file (dlc_dll.cfg)
//   SelectDlcWorld           dinput8's launch-option switch to DLCWorld / DLC_Root
//   MarkDlcWorldElement      dinput8's PC_DLCWorld package mark
//   SelectBaseWorld          dinput8's switch back to POP0WORLD / pop0_root
//   UnmarkDlcWorldElement    dinput8's package unmark
//
// The console has a mounted DLC content package (ContentManager+888) for the whole DLC session. PC has
// no content manager for DLC, so the two places the console consults it are split:
//   * in the world (save codes, autosave names, in-game save list, autosave cleanup): the current
//     world carries a DLCWorldComponent (X360 sub_8247A870(world, 0xB98B6142), PC sub_91D790)
//   * in the pregame menus (load list): dinput8 tells saveload the Epilogue's "Load game" was chosen
//     through SaveLoadSetDlcMenuContext, and clears it whenever the main menu is back.
// =================================================================================================
#pragma once
#include <stdint.h>
#include <stdarg.h>

#define SAVELOAD_ABI_VERSION 3

extern "C" {

struct SaveLoadHost {
    uint32_t size;              // sizeof(SaveLoadHost) as the HOST compiled it
    uint32_t abiVersion;        // SAVELOAD_ABI_VERSION

    void     (*LogV)(const char* fmt, va_list ap);
    bool     (*CfgHas)(const char* key);
    bool     (*SelectDlcWorld)(void);
    bool     (*MarkDlcWorldElement)(void);
    bool     (*SelectBaseWorld)(void);
    bool     (*UnmarkDlcWorldElement)(void);
    // ABI 2: the vtable dinput8 installs on DLCWorldComponent objects (class hash 0xB98B6142).
    // saveload compares component vtable POINTERS against it instead of calling GetTypeHash
    // through the world's component list, which walked into bad/freed vtables and crashed.
    void*    (*DlcWorldComponentVtable)(void);
    // ABI 3: the Epilogue's display name in the game's current language, from the DLC's own
    // WorldContentElement2.WorldDisplayName list (English, then L"Epilogue", as fallbacks).
    const wchar_t* (*DlcDisplayName)(void);
};

__declspec(dllexport) bool SaveLoadInit(const SaveLoadHost* host);
__declspec(dllexport) void SaveLoadTick(void);
__declspec(dllexport) void SaveLoadSetDlcMenuContext(int on);
__declspec(dllexport) int  SaveLoadGetDlcMenuContext(void);

typedef bool (*SaveLoadInitFn)(const SaveLoadHost*);
typedef void (*SaveLoadTickFn)(void);
typedef void (*SaveLoadSetDlcMenuContextFn)(int);
typedef int  (*SaveLoadGetDlcMenuContextFn)(void);

}  // extern "C"
