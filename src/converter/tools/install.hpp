// install.hpp -- input checks and game-folder installs shared by reEnergized-cli and reEnergized-gui.
#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "sb/sb.hpp"

namespace pop::install {

// Missing required inputs (full paths).
std::vector<std::string> missing_inputs(const pop::sb::Inputs& in);

// Where an install-mode build is staged.
std::filesystem::path staging_dir(const std::string& game);

// Installs a finished build (forges, shader bank, DLLs) into the game.
bool install(const std::filesystem::path& staging, const std::filesystem::path& game);

// True when the DLLs are packed into this exe.
bool dlls_embedded();

// The DLLs, in install order.
std::vector<std::string> dll_names();

// True when the converted DLC is in the game folder.
// <game> holds a game exe: PrinceOfPersia_Launcher.exe (Steam) or Prince of Persia.exe (GOG)
bool is_game_folder(const std::filesystem::path& game);
bool dlc_installed(const std::filesystem::path& game);

// Installs the packed DLLs; afterFile runs after each one.
bool install_dlls(const std::filesystem::path& game, const std::function<void()>& afterFile = {});

}  // namespace pop::install
