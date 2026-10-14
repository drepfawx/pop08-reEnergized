// install.hpp -- what reEnergized-cli and reEnergized-gui share around pop::sb::build_all: the input
// checks before a build and the install of a finished build into the game folder.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "sb/sb.hpp"

namespace pop::install {

// Every required input that is missing, as full paths; empty means the build can start.
std::vector<std::string> missing_inputs(const pop::sb::Inputs& in);

// The staging folder an install-mode build writes into before anything in the game changes.
std::filesystem::path staging_dir(const std::string& game);

// Moves a finished build from staging into the game: the forges into <game>/dlc, the shader bank
// over the retail one (kept once as *.retail_bak). Prints what it does; false on any failure.
bool install(const std::filesystem::path& staging, const std::filesystem::path& game);

}  // namespace pop::install
