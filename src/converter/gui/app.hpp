#pragma once
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "gui/platform.hpp"
#include "imgui.h"
#include "sb/sb.hpp"
#include "tools/install.hpp"

namespace gui {

struct Look {
    ImFont* menu = nullptr;
    ImFont* body = nullptr;
    std::vector<ImFont*> menuSizes;
    ImTextureID logo = 0;
    ImVec2 logoSize{0, 0};
    ImTextureID background = 0;
    ImVec2 backgroundSize{0, 0};
};

class App {
public:
    App(void* hwnd, const Look& look);
    ~App();

    void frame();
    bool busy() const { return state_ == State::Running; }
    bool installing() const { return busy() && (dllsOnly_ || stage_.load() >= kInstallStage); }
    bool wants_quit() const { return quit_; }

    void add_line(std::string line);
    void set_selected(int idx) { selected_ = idx; forceSelect_ = true; }
    void preview_progress(int stage);
    void preview_dlls_only() { dllsOnly_ = true; }

private:
    enum class State { Idle, Running, Done, Failed };
    enum class Item { Convert, InstallDlls, EpilogueFolder, GameFolder, CopyLog, Back, Quit };
    static constexpr int kStages = 8;
    static constexpr int kInstallStage = 8;

    struct Entry {
        Item item;
        std::string label;
        bool enabled = true;
    };

    std::vector<Entry> entries() const;
    void activate(Item item);
    void refresh_checks();
    void start();
    void start_dlls();
    void run_job(pop::sb::Inputs in);
    void run_dlls_job(std::string game);
    int stages() const { return dllsOnly_ ? static_cast<int>(dllNames_.size()) : kStages; }
    static constexpr const char* kDllLabel = "Installing the DLLs";   // a quick update's one label

    void draw_backdrop(ImDrawList* dl);
    void draw_row_game(ImDrawList* dl, const Entry& e, bool sel, float tsel, float top);
    void draw_menu(ImDrawList* dl, const std::vector<Entry>& list, float firstY);
    float draw_progress(ImDrawList* dl);
    float draw_tooltip(ImDrawList* dl, const std::vector<std::string>& lines, float y, ImU32 col, float a);
    float draw_note(ImDrawList* dl, const std::string& text, float y, ImU32 col);
    void draw_logo(ImDrawList* dl);
    void draw_footer(ImDrawList* dl, Item item, float y);

    ImVec2 to_screen(float x, float y) const { return {origin_.x + x * scale_, origin_.y + y * scale_}; }

    void* hwnd_;
    Look look_;
    Saved saved_;
    std::vector<std::string> missingEpilogue_;   // console files missing from the Epilogue folder
    std::vector<std::string> missingGame_;       // PC files missing from the game folder
    std::string checkedKey_;
    bool gameLooksRight_ = false;
    bool ready_ = false;
    bool dllsEmbedded_ = false;
    bool dlcInstalled_ = false;
    bool dllsReady_ = false;
    const std::vector<std::string> dllNames_ = pop::install::dll_names();
    bool dllsOnly_ = false;   // the running / finished job installs only the DLLs

    std::atomic<State> state_{State::Idle};
    std::atomic<int> stage_{0};
    std::string stageLabel_;
    std::thread job_;
    bool quit_ = false;
    bool forceSelect_ = false;

    int selected_ = 0;
    std::vector<float> glow_;
    ImVec2 origin_{0, 0};
    float scale_ = 1.0f;

    std::mutex logMutex_;
    std::vector<std::string> log_;
};

}
