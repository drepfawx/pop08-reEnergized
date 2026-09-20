# pop08-reEnergized

The **Epilogue** DLC for *Prince of Persia* (2008) never came to PC. This makes it work.

It's a set of DLLs that patch the game in memory while it runs. The game's own files are left
alone — nothing is modified on disk.

This is a work in progress.

## Requirements

- *Prince of Persia* (2008), PC retail
- The converted Epilogue data (not included — see below)

## Building

MSVC, 32-bit. Each folder under `src/` has a `build.bat` that compiles it and copies the DLL next to
the game executable. Edit that copy path for your own install, and close the game first.

```
cd src\dinput8 && build.bat
```

## What's in here

| | |
|---|---|
| `src/dinput8/` | the main DLL — loads the others and does most of the work |
| `src/chargeclash/` | the charge-and-clash move |
| `src/shapeshift/` | enemies shapeshifting mid-fight |
| `src/saveload/` | Epilogue saves and the loading screen |
| `src/dlcworldcomponent/` | applying the DLC's changes when a level loads |

Briefly: the PC build has no DLC support at all, so these register the classes it's missing,
implement how the DLC's data is read, and port the combat and level behaviour from the console
versions.

Individual pieces can be switched off with a `dlc_dll.cfg` file next to the executable, one key per
line — `DLC_NO_MK_DUEL` (duel packs), `DLC_NO_SUBTITLES`, `DLC_NO_WEAKSTATE_ADDON`, `cc_no_stun`.
Useful for narrowing down what's misbehaving.

## Game data

None of the game's own data is in this repository, and it shouldn't be added — no archives, assets,
audio or text. This is the code only. Converting the Epilogue's data into PC format is a separate
step that isn't part of this repo.
