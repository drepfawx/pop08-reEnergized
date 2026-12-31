<p align="center">
  <img src="docs/logo.png" alt="Prince of Persia 2008: reEnergized" width="520">
</p>

<p align="center">A complete PC port of the Epilogue DLC for <i>Prince of Persia</i> (2008).</p>

## What is this?

In March 2009, Ubisoft released the Epilogue for the PS3 and Xbox 360, picking up right after the main game's ending. It brought new areas, the Energize plate, new combat mechanics, a Warrior/Hunter shapeshifter boss, and an extended conclusion to the Prince and Elika's story.

**reEnergized** aims to port the entire DLC to the PC version and keep everything as faithful as possible to its real console counterpart.

## Requirements

1. A retail PC copy of *Prince of Persia* (2008), from Steam or GOG
2. The Epilogue files from a **PS3 or Xbox 360** copy you own (either console works, you don't need both):

   | | PS3 | Xbox 360 |
   |---|---|---|
   | World | `dataps3_dlcworld.forge` | `Data360_DLCWorld.forge` |
   | Characters and models | `dataps3_lod_dlc.forge` | `Data360_lod_dlc.forge` |
   | Dialogue and music | the `dataps3_streamedsounds*_dlc.forge` files | the `Data360_StreamedSounds*_dlc.forge` files |

> [!IMPORTANT]
> No Ubisoft game files come with this project. The converter builds everything on your own machine from files you already own.

> [!NOTE]
> **AI disclaimer:** AI was used to help make this project. The data research was done entirely by me and people from the Prince of Persia Speedrunning Community, and the port has gone through extensive testing. If you don't like that AI was used and choose not to play it because of this, that's completely understandable.

## Installation

### Step 1: Convert and install the DLC

Run `reEnergized-gui.exe`. Choose the folder with your PS3 or Xbox 360 Epilogue files under **Console Epilogue Folder** and your game folder under **PC Game Folder** (a Steam or GOG install is found automatically), then select **Convert & Install**. The conversion takes a few minutes. It installs the converted DLC and the mod's DLLs, so there's nothing to copy by hand.

<p align="center">
  <img width="635" height="354" alt="image" src="https://github.com/user-attachments/assets/5902d8c9-700d-48ea-b912-be968bbb56e2" />
</p>

If you prefer the command line, run `reEnergized-cli.exe` with the folder holding your console files and your PC game folder instead:

```cmd
reEnergized-cli.exe "C:\Path\To\Epilogue_Files" "C:\Program Files (x86)\Steam\steamapps\common\Prince of Persia"
```

Nothing else needs installing for Xbox 360 files: the tool that decodes the Xbox 360 audio (vgmstream) is packed into both executables.

The converter backs up your original shader bank as `ekshaderspccompress.bin.retail_bak` and places the converted files into a new `dlc\` folder inside your game folder. It puts `dinput8.dll` next to the game exe (`PrinceOfPersia_Launcher.exe` on Steam, `Prince of Persia.exe` on GOG) and the other DLLs into `dlc\`.

### Step 2: Play

Start the game as usual. Epilogue will be available in the main menu. If it isn't there, your game .exe is probably a version the mod doesn't support (please create an issue on here about this, so I can eventually get it working on everything). The game will still run normally, just without the Epilogue. 
<p align="center">
  <img width="635" height="354" alt="image" src="https://github.com/user-attachments/assets/ae297f71-f0b7-457e-90d4-2c58c29ca950" />
</p>

### Updating

When a new version comes out, you don't need to convert the DLC again. Close the game, run the new `reEnergized-gui.exe`, check **PC Game Folder**, and select **Quick Update**.

From the command line:

```cmd
reEnergized-cli.exe --update "C:\Program Files (x86)\Steam\steamapps\common\Prince of Persia"
```

Some updates also change the converter. Their release notes say so, and then you need to run **Convert & Install** again.

### Reporting bugs

Bugs can be reported in the issue section on this repo. Attach logs and crashdumps (when needed).

Logging is off by default. To turn it on, create a text file called `dlc_dll.cfg` in the game folder with this line in it:

```
DLC_LOG
```

The next time you play, the mod writes `dlc_dll_log.txt` to the game folder (the run before that is kept as `dlc_dll_log_prev.txt`). Attach it to your bug report. The log grows quickly, so remove the line again once you're done.

### Uninstalling

To return your game to its original state:

1. Delete `dinput8.dll` from the game folder.
2. Delete the `dlc\` folder.
3. Rename `ekshaderspccompress.bin.retail_bak` back to `ekshaderspccompress.bin`.

Your Epilogue saves are in `Documents\Prince of Persia\dlcSave`. Uninstalling doesn't delete them, so they'll still be there if you install the mod again.

## How It Works

* Console archives are big-endian with different alignment and layouts, and the PS3 and the Xbox 360 each store some data in their own formats.
* Audio streams on PS3 use Sony's ATRAC3 and custom ADPCM variants, and on Xbox 360 Microsoft's XMA. The PC engine cannot decode either.
* The DLC requires specific shader variants missing from the PC game's shader bank.
* The PC engine doesn't recognize DLC classes and data by default - dropping console files directly into the game results in immediate crashes.
* None of the DLC's gameplay logic exists in the PC executable.

The project is split into two "parts":

1. **`reEnergized-cli` / `reEnergized-gui` (The Converter)**: Converts big-endian PS3 or Xbox 360 `.forge` data into little-endian PC `.forge` files (the console is detected from the file names), decodes PS3 ATRAC3 and Xbox 360 XMA audio into Ogg Vorbis and PCM, and rebuilds the shader bank (`ekshaderspccompress.bin`) with the required DLC shader variants. The shader variants are generated by the converter itself, not converted from the console files, so they come out the same whichever console you start from.
2. **The Runtime DLLs**:
   * `dinput8.dll`: Bootstraps at startup, registers missing DLC classes/typehashes with the Scimitar engine, adds Epilogue to the main menu, mounts the audio streams, and loads the remaining modules.
   * `chargeclash.dll`: Implements the sprint attack, charge-and-clash QTEs, stuns, and fight cameras.
   * `shapeshift.dll`: Handles the shapeshifter logic for Hunter and Warrior.
   * `energize.dll`: Manages energize plates, energize walls and tearing them down when their respective timer expires.
   * `saveload.dll`: Isolates Epilogue saves into a dedicated folder, so base game saves remain untouched.
   * `dlcworldcomponent.dll`: Manages DLCWorld, missions, game settings.

## Building from source

You'll need CMake 3.25 or newer and Microsoft's C++ compiler, either from Visual Studio (with C++ desktop development) or the free Build Tools for Visual Studio. The DLLs use MSVC's inline assembly, so other compilers won't work.

Because the game is 32-bit and the converter is 64-bit, there are two CMake presets:

```cmd
# The 32-bit runtime DLLs
cmake --workflow --preset dlls

# The 64-bit asset converter
cmake --workflow --preset converter
```

The DLLs will be built in `build/dlls/Release/` and the converter in `build/converter/src/converter/Release/`.

To have every build copied straight into your game, set `POP_GAME_DIR` in a `CMakeUserPresets.json` (it's ignored by git). `dinput8.dll` goes next to the exe and the other DLLs into `dlc\`. Close the game before building, or the copy fails.

```json
{
  "version": 6,
  "configurePresets": [
    { "name": "dlls-deploy", "inherits": "dlls",
      "cacheVariables": { "POP_GAME_DIR": "C:/Games/Prince of Persia" } }
  ],
  "buildPresets": [ { "name": "dlls-deploy", "configurePreset": "dlls-deploy", "configuration": "Release" } ],
  "workflowPresets": [ { "name": "dlls-deploy", "steps": [
    { "type": "configure", "name": "dlls-deploy" }, { "type": "build", "name": "dlls-deploy" } ] } ]
}
```

Then build with `cmake --workflow --preset dlls-deploy`.

## Thanks & Credits

* **Ubisoft Montreal**, for making *Prince of Persia* (2008) and the Epilogue.
* **forgemaster**, for ACViewer and pioneering reverse-engineering of Scimitar `.forge` archives.
* **The vgmstream team**, for their documentation and open-source work on Ubisoft's DARE audio, and for the decoder that turns the Xbox 360's XMA audio into something the converter can use.
* **The FFmpeg team**, for the ATRAC3 audio decoder.
* **Xiph.Org**, for `libogg` and `libvorbis`.
* **GMP**, for putting up with me for the whole duration of the project and keeping my sanity intact.
* **Prince of Persia Speedrunning Discord** - being a part of this community has completely changed my life. This genuinely would've never been possible without your support. Thank you guys.
* **Martin Sheyretov** - logo/installer icon work.

## License & Legal

* The project source code is released under the [MIT License](LICENSE), except for the ATRAC3 decoder adapted from FFmpeg, which is licensed under the LGPL.
* *Prince of Persia* and *Prince of Persia: Epilogue* are trademarks and copyrights of Ubisoft Entertainment. This is an unofficial, non-commercial fan project created for compatibility and digital preservation. No copyrighted game assets are included in this repository.
