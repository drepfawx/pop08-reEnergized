cmake_minimum_required(VERSION 3.20)
project(pop2k8conv C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
    # static CRT: one self-contained exe
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ---- third party: libogg 1.3.5 + libvorbis 1.3.7 (the versions inside libsndfile 1.2.2, which
# encoded the shipped streamed audio), static -------------------------------------------------
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(INSTALL_DOCS OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # libogg 1.3.5 declares an old minimum; CMake 4 refuses it
FetchContent_Declare(ogg GIT_REPOSITORY https://github.com/xiph/ogg.git GIT_TAG v1.3.5 GIT_SHALLOW TRUE)
# vorbis: sources only (SOURCE_SUBDIR without a CMakeLists) -- compiled below against our ogg target
FetchContent_Declare(vorbis GIT_REPOSITORY https://github.com/xiph/vorbis.git GIT_TAG v1.3.7 GIT_SHALLOW TRUE
                     SOURCE_SUBDIR _no_cmake_)
FetchContent_MakeAvailable(ogg vorbis)
set(VORBIS_SRC ${vorbis_SOURCE_DIR}/lib)
add_library(vorbis_static STATIC
    ${VORBIS_SRC}/mdct.c ${VORBIS_SRC}/smallft.c ${VORBIS_SRC}/block.c ${VORBIS_SRC}/envelope.c
    ${VORBIS_SRC}/window.c ${VORBIS_SRC}/lsp.c ${VORBIS_SRC}/lpc.c ${VORBIS_SRC}/analysis.c
    ${VORBIS_SRC}/synthesis.c ${VORBIS_SRC}/psy.c ${VORBIS_SRC}/info.c ${VORBIS_SRC}/floor1.c
    ${VORBIS_SRC}/floor0.c ${VORBIS_SRC}/res0.c ${VORBIS_SRC}/mapping0.c ${VORBIS_SRC}/registry.c
    ${VORBIS_SRC}/codebook.c ${VORBIS_SRC}/sharedbook.c ${VORBIS_SRC}/bitrate.c ${VORBIS_SRC}/vorbisenc.c)
target_include_directories(vorbis_static PUBLIC ${vorbis_SOURCE_DIR}/include PRIVATE ${VORBIS_SRC})
target_link_libraries(vorbis_static PUBLIC ogg)
if(MSVC)
    target_compile_options(vorbis_static PRIVATE /wd4244 /wd4267 /wd4305 /wd4996 /wd4018 /wd4101)
    target_compile_definitions(vorbis_static PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# ---- converter ------------------------------------------------------------------------------
add_library(pop2k8core STATIC
    core/bytes.cpp
    core/codecs.cpp
    core/forge.cpp
    core/bundle.cpp
    core/schema.cpp
    core/converter.cpp
    core/resources.cpp
    core/forge_write.cpp
    core/xenon_texture.cpp
    audio/atrac3.cpp
    audio/resample.cpp
    audio/vorbis.cpp
    audio/adpcm.cpp
    audio/xma.cpp
    audio/miniz.c
    sb/util.cpp
    sb/retail.cpp
    sb/build.cpp
    sb/products.cpp
    shaders/bank.cpp
    shaders/d3dbc.cpp
    shaders/shadergen.cpp
    shaders/lzss_opt.cpp
)
if(MSVC)
    target_compile_options(pop2k8core PRIVATE /W4 /permissive- /utf-8 /MP /wd4244)
    target_compile_definitions(pop2k8core PRIVATE _CRT_SECURE_NO_WARNINGS)
    set_source_files_properties(core/schema.cpp PROPERTIES COMPILE_OPTIONS "/bigobj")
    set_source_files_properties(audio/miniz.c PROPERTIES COMPILE_OPTIONS "/w")
endif()
target_include_directories(pop2k8core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(pop2k8core PUBLIC vorbis_static psapi shell32 ole32)

# ---- game DLLs packed into the end-user tools --------------------------------------------------
# POP_EMBED_DLL_DIR = the Win32 Release output of the "dlls" preset. The tools install the DLLs from
# their own resources (type GAMEDLL, ids 201.. in this order -- tools/install.cpp kGameDlls matches it).
set(POP_EMBED_DLL_DIR "" CACHE PATH "folder with the built game DLLs to pack into reEnergized-cli/-gui (empty = none)")
set(POP_GAME_DLLS dinput8 chargeclash dlcworldcomponent energize saveload shapeshift)
set(POP_GAME_DLLS_RC ${CMAKE_CURRENT_BINARY_DIR}/game_dlls.rc)
set(rc_text "// generated from POP_EMBED_DLL_DIR\n")
set(rc_deps "")
if(POP_EMBED_DLL_DIR)
    set(id 201)
    foreach(d ${POP_GAME_DLLS})
        set(f "${POP_EMBED_DLL_DIR}/${d}.dll")
        if(NOT EXISTS "${f}")
            message(FATAL_ERROR "POP_EMBED_DLL_DIR: ${f} not found -- build the dlls preset first")
        endif()
        file(TO_CMAKE_PATH "${f}" f)
        string(APPEND rc_text "${id} GAMEDLL \"${f}\"\n")
        list(APPEND rc_deps "${f}")
        math(EXPR id "${id} + 1")
    endforeach()
    message(STATUS "reEnergized tools: packing the game DLLs from ${POP_EMBED_DLL_DIR}")
else()
    message(STATUS "reEnergized tools: no game DLLs packed (set POP_EMBED_DLL_DIR for a release)")
endif()
file(CONFIGURE OUTPUT ${POP_GAME_DLLS_RC} CONTENT "${rc_text}" @ONLY)
set_source_files_properties(${POP_GAME_DLLS_RC} PROPERTIES OBJECT_DEPENDS "${rc_deps}")

# end-user tool
add_executable(reEnergized-cli tools/main.cpp tools/install.cpp audio/vgmstream.rc ${POP_GAME_DLLS_RC})
# developer tool: validation commands against the Python pipeline, codec tests
add_executable(pop2k8dev tools/dev.cpp audio/vgmstream.rc)
foreach(t reEnergized-cli pop2k8dev)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4 /permissive- /utf-8 /wd4244)
        target_compile_definitions(${t} PRIVATE _CRT_SECURE_NO_WARNINGS)
        # 64 MB stack reserve for every thread (std::thread inherits it): libvorbis's first
        # analysis pass alloca()s the whole first write (a 30 s silent track = 3.8 MB)
        target_link_options(${t} PRIVATE /STACK:67108864)
    endif()
    target_link_libraries(${t} PRIVATE pop2k8core)
endforeach()

# end-user tool with a window
add_subdirectory(gui)
