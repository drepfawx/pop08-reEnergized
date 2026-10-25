#pragma once
#include <functional>
#include <optional>
#include <string>

namespace gui {

std::string pick_folder(void* owner, const wchar_t* title, const std::string& start);

std::string find_steam_game();

void capture_stdio(std::function<void(std::string)> sink);

struct Saved {
    std::string ps3_dlc, game;   // ps3_dlc holds the Epilogue folder, whichever console it came from
};
Saved load_saved();
void store_saved(const Saved& s);

}
