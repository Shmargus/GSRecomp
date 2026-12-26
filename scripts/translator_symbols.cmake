# The runtime names the translator can write into game code, read from its own
# sources, so every engine exports them for every ROM version. English code
# alone does not use them all: the Chinese Lost Age needed three more and
# could not be linked against the released engine (0.9.6, issue 61).
function(gsr_translator_symbols out)
    set(engine "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../engine")
    set(names "")
    foreach(source src/armv4t/arm_codegen.cpp src/recompile/emit_function.cpp
                   tools/gba_recompile/main.cpp tools/gba_recompile/slim_pass.cpp)
        file(READ "${engine}/${source}" text)
        string(REGEX MATCHALL "(g_)?runtime_[a-z0-9_]+" found "${text}")
        list(APPEND names ${found})
    endforeach()
    list(REMOVE_DUPLICATES names)
    list(SORT names)
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

# Linux: the linker by itself exports only what this build's own copy of the
# game library uses. (Windows does it in engine_exports.cmake; Android exports
# the whole engine.) A name the engine does not define is ignored.
function(gsr_export_translator_symbols target)
    gsr_translator_symbols(names)
    foreach(name IN LISTS names)
        target_link_options(${target} PRIVATE "LINKER:--export-dynamic-symbol=${name}")
    endforeach()
endfunction()
