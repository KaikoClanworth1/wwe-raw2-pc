cmake_minimum_required(VERSION 3.20)
# WWE RAW 2 (Xbox, 2003) - static recompilation for Windows.
#   wwe_raw2        the game (src/ + the translated code, src/recomp/gen/)
#   raw2_launcher   "WWE RAW 2 Launcher.exe" (launcher/): installs the game from the player's own disc image, Play
project(wwe_raw2 C CXX)
set(RAW2_VERSION "0.1.8")                            # the port's version, written only here: three numbers, only ever up
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")      # no Visual C++ runtime to install
add_compile_options($<$<CONFIG:Release>:/Zi> $<$<COMPILE_LANGUAGE:C>:/W0> $<$<COMPILE_LANGUAGE:CXX>:/W0>)
add_link_options($<$<CONFIG:Release>:/DEBUG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)
add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)

set(XBOXRECOMP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../xboxrecomp")
set(XBOXRECOMP_GPU_EMULATION OFF CACHE BOOL "" FORCE)   # the native renderer draws; no Xbox GPU is emulated
add_subdirectory(${XBOXRECOMP_DIR} ${CMAKE_BINARY_DIR}/xboxrecomp)

# -- the translated game code (tools/regen.sh; not in git) ---------------------
set(GEN "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp/gen")
set(PREBUILT "${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/raw2_recomp.lib")
if(EXISTS ${PREBUILT})      # a chat's work tree: the main folder's translated code, already built (regen.sh removes it)
  add_library(raw2_recomp STATIC IMPORTED)
  set_target_properties(raw2_recomp PROPERTIES IMPORTED_LOCATION ${PREBUILT})
else()
  file(GLOB GEN_SOURCES CONFIGURE_DEPENDS ${GEN}/*.c)
add_library(raw2_recomp STATIC ${GEN_SOURCES})
target_include_directories(raw2_recomp PRIVATE ${GEN} ${GEN}/.. ${CMAKE_CURRENT_SOURCE_DIR}/src ${XBOXRECOMP_DIR}/include)
# -fwrapv: guest integers wrap. SSE4.1: floor/ceil/trunc as single instructions (every 64-bit CPU since 2008).
target_compile_options(raw2_recomp PRIVATE /clang:-fwrapv /clang:-fno-strict-aliasing /clang:-msse4.1 /clang:-fno-math-errno /bigobj)
endif()

add_executable(wwe_raw2 WIN32
    src/main.c src/recomp_manual.c src/raw2_boot.c src/raw2_stubs.c src/raw2_game.c
    src/raw2_install.c src/raw2_disc.c src/raw2_gamecode.c icon/raw2_game.rc
    src/raw2_save_sign.c src/raw2_blood.c
    src/raw2_log_windows.c src/raw2_music.c
    src/raw2_settings.c src/raw2_console.c src/raw2_log.c src/raw2_trail.c src/raw2_mem.c src/raw2_report_crash.c
    src/raw2_report_stack.c src/raw2_report.c src/raw2_report_message.c src/raw2_reportzip.c
    src/raw2_audio.c src/raw2_audio_dsound.c
    src/raw2_input_dev.c src/raw2_input_bind.c src/raw2_input_glyphs.c
    src/raw2_input.c src/raw2_input_xinput.c src/raw2_input_sdl.c src/raw2_input_kbm.c src/raw2_input_xapi.c
    src/raw2_native.c src/raw2_native_gpuwait.c src/raw2_native_shot.c src/raw2_native_overlay.c
    src/raw2_movie.c src/raw2_movie_xmv.c
    src/raw2_native_vis.c
    src/raw2_native_perf.c src/raw2_native_lib.c
    src/raw2_options.c src/raw2_menu.c src/raw2_menu_tables.c src/raw2_menu_plate.c src/raw2_menu_credit.c
    src/raw2_window.c src/raw2_frame.c src/raw2_profile.c)
target_include_directories(wwe_raw2 PRIVATE src ${GEN} ${GEN}/.. ${XBOXRECOMP_DIR}/include ${XBOXRECOMP_DIR}/src ${XBOXRECOMP_DIR}/src/gpu ${XBOXRECOMP_DIR}/src/d3d ${XBOXRECOMP_DIR}/src/audio ${XBOXRECOMP_DIR}/src/input)
target_compile_definitions(wwe_raw2 PRIVATE RAW2_GRAPHICS=1)
# what the port's files print to stderr goes to the log, as the runtime's does (xbox_print.h)
target_compile_options(wwe_raw2 PRIVATE "$<$<COMPILE_LANGUAGE:C>:/FI${XBOXRECOMP_DIR}/src/kernel/xbox_print.h>")
set_source_files_properties(src/raw2_reportzip.c PROPERTIES COMPILE_DEFINITIONS XBOX_PRINT_NO_MACRO)
target_link_options(wwe_raw2 PRIVATE /MAP:wwe_raw2.map /PDBALTPATH:wwe_raw2.pdb)     # for port/tools/report_symbols.py
target_link_libraries(wwe_raw2 PRIVATE raw2_recomp xbox_kernel d3d11 dxgi dxguid xinput winmm dbghelp pdh shell32 ole32 user32 gdi32 comdlg32 comctl32 advapi32 wevtapi mfplat mfreadwrite mfuuid)
# SDL3.dll (zlib licence) is not in the repository: put the x64 one from github.com/libsdl-org/SDL/releases in redist/
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/redist/SDL3.dll)
    add_custom_command(TARGET wwe_raw2 POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/redist/SDL3.dll $<TARGET_FILE_DIR:wwe_raw2>)
endif()
# the controls layer without the game: bash port/tools/build.sh raw2_input_test
add_executable(raw2_input_test EXCLUDE_FROM_ALL src/raw2_input_test.c src/raw2_input.c src/raw2_input_dev.c src/raw2_input_bind.c
    src/raw2_input_sdl.c src/raw2_input_xinput.c src/raw2_input_kbm.c src/raw2_settings.c)
target_link_libraries(raw2_input_test PRIVATE user32)

# reports and suggestions without the launcher: bash port/tools/build.sh raw2_ports_test (port/tools/ports_test.py)
add_executable(raw2_ports_test EXCLUDE_FROM_ALL src/raw2_ports_test.c src/raw2_ports.c src/raw2_reportzip.c icon/raw2_launcher.rc)
target_link_libraries(raw2_ports_test PRIVATE user32 advapi32 winhttp bcrypt)
target_link_options(raw2_ports_test PRIVATE /MANIFEST:NO)
target_include_directories(raw2_ports_test PRIVATE src ${CMAKE_BINARY_DIR}/include)

# -- icon, version information and manifest of both programs (icon/; docs/icon.md) ---
string(REPLACE "." "," RAW2_VERSION_COMMAS "${RAW2_VERSION}")
configure_file(icon/raw2_version.h.in ${CMAKE_BINARY_DIR}/include/raw2_version.h @ONLY)
set_source_files_properties(icon/raw2_game.rc icon/raw2_launcher.rc PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/icon/raw2.ico;${CMAKE_CURRENT_SOURCE_DIR}/icon/raw2_rc.inc"
    COMPILE_OPTIONS "/I${CMAKE_BINARY_DIR}/include;/I${CMAKE_CURRENT_SOURCE_DIR}/icon")
set_property(SOURCE src/raw2_log.c src/raw2_ports.c APPEND PROPERTY COMPILE_DEFINITIONS RAW2_VERSION="${RAW2_VERSION}")  # (not for all: a new version must not compile the translated code again)
target_link_options(wwe_raw2 PRIVATE /MANIFEST:NO /PDBALTPATH:%_PDB%)      # no path of the PC it was built on
get_filename_component(RAW2_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
file(TO_NATIVE_PATH "${RAW2_ROOT}/" RAW2_ROOT_NATIVE)
target_compile_options(xbox_gpu PRIVATE "/clang:-fmacro-prefix-map=${RAW2_ROOT_NATIVE}=")

# -- the launcher (launcher/; docs/launcher.md): no game code; built with the game ---
set(LAUNCHER_SOURCES launcher/raw2_launcher.c launcher/raw2_unzip.c launcher/raw2_pics.c src/raw2_disc.c icon/raw2_launcher.rc)
add_executable(raw2_launcher WIN32 ${LAUNCHER_SOURCES})
add_executable(raw2_launcher_test WIN32 EXCLUDE_FROM_ALL ${LAUNCHER_SOURCES})      # for port/tools/update_test.py only, never shipped
set_target_properties(raw2_launcher PROPERTIES OUTPUT_NAME "WWE RAW 2 Launcher")
target_compile_definitions(raw2_launcher_test PRIVATE RAW2_UPDATE_TEST=1)
set_source_files_properties(launcher/raw2_launcher.c PROPERTIES
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/launcher/raw2_launcher_draw.inc;${CMAKE_CURRENT_SOURCE_DIR}/launcher/raw2_launcher_update.inc;${CMAKE_CURRENT_SOURCE_DIR}/launcher/raw2_launcher_ports.inc;${CMAKE_CURRENT_SOURCE_DIR}/launcher/raw2_launcher_build.inc;${CMAKE_CURRENT_SOURCE_DIR}/launcher/raw2_launcher_test.inc")
foreach(L raw2_launcher raw2_launcher_test)
target_compile_definitions(${L} PRIVATE UNICODE _UNICODE)
target_compile_options(${L} PRIVATE /O1)
target_include_directories(${L} PRIVATE src ${CMAKE_BINARY_DIR}/include)
target_link_options(${L} PRIVATE /MANIFEST:NO /PDBALTPATH:%_PDB% /ENTRY:wWinMainCRTStartup)
target_link_libraries(${L} PRIVATE user32 gdi32 shell32 ole32 uuid advapi32 comdlg32 dwmapi uxtheme winhttp bcrypt version)
foreach(part movieconv reportzip ports)    # the movies, logs and reports parts, when they are there
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/raw2_${part}.c)
    string(TOUPPER ${part} PART)
    target_sources(${L} PRIVATE src/raw2_${part}.c)
    target_compile_definitions(${L} PRIVATE RAW2_HAVE_${PART}=1)
  endif()
endforeach()
endforeach()
add_dependencies(wwe_raw2 raw2_launcher)
