# Split build (GSR_SPLIT_GAME_CODE): writes the .def of everything
# GoldenSunRecomp.exe must export for GoldenSunGame.dll, namely every symbol
# the game-code objects use but do not define, that the engine defines, and
# every one another ROM version's game code may use (translator_symbols.cmake).
#
#   cmake -DNM=<gcc-nm> -DGAME_LIST=<file> -DENGINE_LIST=<file> -DOUT=<def> -P this
#
# GAME_LIST / ENGINE_LIST hold one object or archive path per line.
#
# Shared by both games. Index names once instead of searching the full engine
# symbol text separately for hundreds of thousands of game references.

foreach(var NM GAME_LIST ENGINE_LIST OUT)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "engine_exports.cmake: ${var} is not set")
    endif()
endforeach()

# Run nm over every path in a list file (through a response file: hundreds
# of paths overflow the Windows command line) and return its output.
function(gsr_nm list_file extra_args out_text)
    file(STRINGS "${list_file}" paths)
    set(rsp "${list_file}.rsp")
    set(text "")
    foreach(p IN LISTS paths)
        string(APPEND text "\"${p}\"\n")
    endforeach()
    file(WRITE "${rsp}" "${text}")
    execute_process(
        COMMAND "${NM}" -P ${extra_args} "@${rsp}"
        OUTPUT_VARIABLE nm_out
        ERROR_VARIABLE nm_err
        RESULT_VARIABLE nm_rc)
    if(NOT nm_rc EQUAL 0)
        message(FATAL_ERROR "nm failed (${nm_rc}): ${nm_err}")
    endif()
    set(${out_text} "\n${nm_out}" PARENT_SCOPE)
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/translator_symbols.cmake")
gsr_translator_symbols(translator_names)
foreach(name IN LISTS translator_names)
    set("gsr_export_needed_${name}" TRUE)
endforeach()

# Names the game code uses from outside itself. Its own functions and
# tables (gf_*, gsr_*, k*) are cross-references between game objects, so
# they are skipped before the (few) remaining names are looked up.
gsr_nm("${GAME_LIST}" "-u" game_undefined_text)
string(REGEX MATCHALL "\n[A-Za-z_][A-Za-z0-9_@$.]* U" undefined_lines
       "${game_undefined_text}")
# CMake variables provide exact-name lookup without a large quadratic list
# deduplication or one full engine-text regex search per game reference.
foreach(line IN LISTS undefined_lines)
    string(REGEX REPLACE "^\n([^ ]+) U$" "\\1" name "${line}")
    if(NOT name MATCHES "^(gf_|gsr_|k[A-Z])" AND
       NOT DEFINED "gsr_export_needed_${name}")
        set("gsr_export_needed_${name}" TRUE)
    endif()
endforeach()

# Only these nm symbol types are exported. Variables must be DATA imports;
# importing a function thunk in their place corrupts the game.
gsr_nm("${ENGINE_LIST}" "--defined-only" engine_text)
string(REGEX MATCHALL "\n[A-Za-z_][A-Za-z0-9_@$.]* [A-TX-Zabd-uxyz] "
       defined_lines "${engine_text}")
set(exports "")
foreach(line IN LISTS defined_lines)
    string(REGEX MATCH "^\n([^ ]+) ([A-TX-Zabd-uxyz]) " hit "${line}")
    set(name "${CMAKE_MATCH_1}")
    set(kind "${CMAKE_MATCH_2}")
    if(DEFINED "gsr_export_needed_${name}" AND
       NOT DEFINED "gsr_export_written_${name}")
        set("gsr_export_written_${name}" TRUE)
        if(kind MATCHES "^[Tt]$")
            list(APPEND exports "${name}")
        else()
            list(APPEND exports "${name} DATA")
        endif()
    endif()
endforeach()
list(SORT exports)
list(LENGTH exports n)

# No LIBRARY line: given to the exe's own link, it marks the output a DLL
# and Windows refuses to start it. dlltool gets the name from -D instead.
set(text "EXPORTS\n")
foreach(name IN LISTS exports)
    string(APPEND text "    ${name}\n")
endforeach()
file(WRITE "${OUT}.tmp" "${text}")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)

# The .def alone does not keep LTO from discarding functions the engine
# never calls itself: they were exported with the address 0xC0000000 and the
# DLL crashed while starting (2026-09-26). --undefined marks each one as
# needed from outside the LTO code. OUT_RSP is a gcc response file on the
# exe's link line.
if(DEFINED OUT_RSP)
    set(rsp "")
    foreach(entry IN LISTS exports)
        string(REGEX REPLACE " DATA$" "" name "${entry}")
        string(APPEND rsp "-Wl,--undefined=${name}\n")
    endforeach()
    file(WRITE "${OUT_RSP}.tmp" "${rsp}")
    file(COPY_FILE "${OUT_RSP}.tmp" "${OUT_RSP}" ONLY_IF_DIFFERENT)
endif()
message(STATUS "The engine exports ${n} symbols to the game code")
