FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.91.5 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

add_library(imgui_dx11 STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui_dx11 PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp)
target_link_libraries(imgui_dx11 PUBLIC d3d11 dxgi d3dcompiler dwmapi)

add_executable(reEnergized-gui WIN32
    main.cpp
    app.cpp
    platform.cpp
    resources.rc
    ${POP_GAME_DLLS_RC}
    ../tools/install.cpp)
target_include_directories(reEnergized-gui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(reEnergized-gui PRIVATE pop2k8core imgui_dx11 ole32 shell32 advapi32 windowscodecs)
if(MSVC)
    target_compile_options(reEnergized-gui PRIVATE /W4 /permissive- /utf-8 /wd4244)
    target_compile_definitions(reEnergized-gui PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE NOMINMAX)
    target_link_options(reEnergized-gui PRIVATE /STACK:67108864)
endif()
