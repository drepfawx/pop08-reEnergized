# Prince of Persia (2008) -- Epilogue DLC port: the game-side DLLs and the PS3 -> PC converter.
#
# Two architectures, so two build trees (see CMakePresets.json):
#   preset "dlls"       Win32  dinput8, shapeshift, chargeclash, dlcworldcomponent, saveload, energize
#                              (the game is 32-bit and the DLLs use x86 inline asm)
#   preset "converter"  x64    pop2k8conv, pop2k8dev (the forge build needs > 4 GB)
#
#   cmake --workflow --preset dlls
#   cmake --workflow --preset converter
#
# POP_GAME_DIR (optional, set it in CMakeUserPresets.json -- never in this repo): dinput8.dll is copied
# into that game folder after it builds (and clears the previous dlc_dll_log.txt); the helper DLLs go
# to its dlc/ subfolder, next to the DLC forges.
cmake_minimum_required(VERSION 3.21)
project(pop08_reEnergized C CXX)

if(NOT MSVC)
    message(FATAL_ERROR "MSVC only: the DLLs use MSVC inline assembly and SEH")
endif()

set(POP_GAME_DIR "" CACHE PATH "Prince of Persia install: built DLLs are copied there (empty = no deploy)")

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    # ---- game DLLs (32-bit) ---------------------------------------------------------------------
    # The flags of the old per-DLL build.bat:  cl /LD /O2 /EHa /MT /Zi  +  link /MAP /OPT:NOICF
    #   /EHa   the __try / SEH blocks rely on asynchronous exceptions
    #   /MT    static CRT: each DLL stands alone next to the game
    #   /MAP   map files, used with IDA
    #   /OPT:NOICF  keep identical functions apart (hook targets must stay distinct)
    set(CMAKE_CXX_FLAGS "/nologo /W3")
    set(CMAKE_CXX_FLAGS_RELEASE "/O2 /Zi")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

    function(pop_dll name)
        cmake_parse_arguments(A "" "DEF" "SOURCES;LIBS" ${ARGN})
        add_library(${name} SHARED ${A_SOURCES})
        target_compile_options(${name} PRIVATE /EHa)
        target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_link_options(${name} PRIVATE /DEBUG /OPT:NOICF /INCREMENTAL:NO "/MAP:$<TARGET_FILE_DIR:${name}>/${name}.map")
        if(A_DEF)
            target_sources(${name} PRIVATE ${A_DEF})
        endif()
        if(A_LIBS)
            target_link_libraries(${name} PRIVATE ${A_LIBS})
        endif()
        set_property(GLOBAL APPEND PROPERTY POP_DLLS ${name})
    endfunction()

    pop_dll(dinput8
        SOURCES src/dinput8/dllmain.cpp src/dinput8/dlc_classes_data.cpp
        DEF src/dinput8/dinput8.def
        LIBS user32)
    pop_dll(shapeshift        SOURCES src/shapeshift/shapeshift.cpp)
    pop_dll(chargeclash       SOURCES src/chargeclash/chargeclash.cpp)
    pop_dll(dlcworldcomponent SOURCES src/dlcworldcomponent/dlcworldcomponent.cpp)
    pop_dll(saveload          SOURCES src/saveload/saveload.cpp)
    pop_dll(energize          SOURCES src/energize/energize.cpp)

    if(POP_GAME_DIR)
        # Deploy as its own step that runs on EVERY build and copies all DLLs (copy_if_different).
        # A per-target POST_BUILD copy only runs when that DLL is re-linked, so an up-to-date DLL
        # missing from the game folder was never put back (dlcworldcomponent.dll, 2026-10-02:
        # LoadLibrary error 126, DLC missions dead).
        get_property(dlls GLOBAL PROPERTY POP_DLLS)
        set(copies "")
        foreach(d ${dlls})
            if(d STREQUAL "dinput8")
                set(dst "${POP_GAME_DIR}")
            else()
                set(dst "${POP_GAME_DIR}/dlc")
            endif()
            list(APPEND copies COMMAND ${CMAKE_COMMAND} -E make_directory "${dst}"
                               COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${d}>" "${dst}/$<TARGET_FILE_NAME:${d}>")
        endforeach()
        add_custom_target(deploy ALL ${copies} DEPENDS ${dlls} COMMENT "deploying the game DLLs to ${POP_GAME_DIR}" VERBATIM)
        # a fresh dinput8 starts a fresh log (what build.bat did)
        add_custom_command(TARGET dinput8 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E rm -f "${POP_GAME_DIR}/dlc_dll_log.txt")
    endif()
else()
    # ---- converter (64-bit) ---------------------------------------------------------------------
    add_subdirectory(src/converter)
endif()
