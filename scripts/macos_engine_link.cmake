# How macOS joins the engine program and the game code library.
#
# As on Linux, the engine is the program and the translated game code is a
# library beside it (libGoldenSunGame.dylib, libTLAGame.dylib) that the
# player's Mac builds from their ROM. Apple's linker has its own names for
# what the ELF build asks for with --whole-archive, -Bsymbolic and $ORIGIN.

# The engine program. `split` is off when the game code is linked into it.
function(gsr_macos_engine_link engine split)
    target_link_libraries(${engine} PRIVATE
        gbarecomp_runtime gbarecomp_debug gbarecomp_gba gbarecomp_armv4t)
    # The game code keeps deep host stacks: 16 MB, as on Windows.
    target_link_options(${engine} PRIVATE -Wl,-stack_size,0x1000000)
    if(split)
        # Every engine function the game code might call has to be in the
        # program and visible to the library, even when the engine itself
        # never calls it.
        target_link_options(${engine} PRIVATE -Wl,-all_load -Wl,-export_dynamic)
        # The library is found beside the engine and nowhere else.
        set_target_properties(${engine} PROPERTIES
            BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@loader_path")
    else()
        target_link_options(${engine} PRIVATE -Wl,-dead_strip)
    endif()
endfunction()

# The game code library. The engine symbols it calls are left open and come
# from the program that loads it; player_builder/builder_main.cpp links the
# player's copy the same way.
function(gsr_macos_game_link game)
    target_link_options(${game} PRIVATE -Wl,-undefined,dynamic_lookup)
    set_target_properties(${game} PROPERTIES
        MACOSX_RPATH ON BUILD_WITH_INSTALL_RPATH ON)
endfunction()
