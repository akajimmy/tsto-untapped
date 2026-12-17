cmake_minimum_required(VERSION 3.20)
project(androidrecomp C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
  add_compile_options(/W4)
  # windows.h defines min/max macros that collide with <algorithm>, and the
  # shim forwarders deliberately reimplement strcpy/strcat & friends.
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
  if(MINGW)
    # llvm-mingw, what the setup builds with: the same Windows settings as above, and __try / __except.
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    add_compile_options(-fms-extensions)
  endif()
endif()

# The reusable half: loader, Bionic/Android shims, host window. A port links
# this and supplies only its own title-specific bridge.
add_library(androidrecomp STATIC
  runtime/elf_image.cpp
  runtime/shim.cpp
  runtime/shim_pthread.cpp
  runtime/shim_math.cpp
  runtime/shim_audio.cpp
  runtime/shim_posix.cpp
  runtime/shim_gl.cpp
  runtime/gl_queue.cpp
  runtime/shim_asset.cpp
  runtime/shim_file.cpp
  runtime/shim_sys.cpp
  runtime/shim_zlib.cpp
  runtime/shim_varargs.cpp
  runtime/window.cpp
  runtime/settings_panel.cpp
  runtime/jni_env.cpp
  runtime/video.cpp
  runtime/arm64_runtime.c
)
target_include_directories(androidrecomp PUBLIC runtime)

if(UNIX AND NOT APPLE)
  target_link_libraries(androidrecomp PUBLIC dl)
endif()
if(WIN32)
  # xaudio2 + ole32: the OpenAL implementation in shim_audio.cpp (local, 2026-11-30).
  # shell32: the Pictures folder for a saved town portrait (arc_boot, 2026-12-13).
  # (llvm-mingw names the Windows 10 XAudio2 library by its version.)
  if(MINGW)
    target_link_libraries(androidrecomp PUBLIC ws2_32 dbghelp xaudio2_9 ole32 bcrypt shell32)
  else()
    target_link_libraries(androidrecomp PUBLIC ws2_32 dbghelp xaudio2 ole32 bcrypt shell32)
  endif()
  # Media Foundation: cutscene video decoding in video.cpp (local, 2026-12-02).
  target_link_libraries(androidrecomp PUBLIC mfplat mfreadwrite mfuuid)
  # GDI+: the F1 settings panel's card (settings_panel.cpp, local, 2026-12-03).
  target_link_libraries(androidrecomp PUBLIC gdiplus)
endif()

# zlib satisfies a dozen imports directly -- Bionic ships stock zlib, so every
# signature matches. zlib-ng stands in for it (third_party/zlib-ng, 2026-12-17):
# the same bytes, 2.4 times as fast on the game's files. setup/build_game.py
# builds it with the same switches.
set(ZNG third_party/zlib-ng)
file(GLOB ZNG_SOURCES ${ZNG}/*.c ${ZNG}/arch/x86/*.c ${ZNG}/arch/generic/*.c)
add_library(zlibng STATIC ${ZNG_SOURCES})
target_include_directories(zlibng SYSTEM BEFORE PUBLIC ${ZNG})
target_compile_definitions(zlibng PRIVATE
  ZLIB_COMPAT WITHOUT_CHORBA WITHOUT_CHORBA_SSE WITH_OPTIM
  HAVE_CPUID_MS HAVE_ATTRIBUTE_ALIGNED HAVE_BUILTIN_ASSUME_ALIGNED HAVE_BUILTIN_CTZ
  HAVE_BUILTIN_CTZLL X86_FEATURES X86_HAVE_XSAVE_INTRIN X86_SSE2
  X86_SSSE3 X86_SSE41 X86_SSE42 X86_PCLMULQDQ_CRC
  X86_AVX2)
target_compile_options(zlibng PRIVATE -w)
foreach(f ${ZNG_SOURCES})
  if(f MATCHES "_ssse3\\.c$")
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-mssse3")
  elseif(f MATCHES "_sse42\\.c$")
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-msse4.2")
  elseif(f MATCHES "_pclmulqdq\\.c$")
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-msse4.2;-mpclmul")
  elseif(f MATCHES "_avx2\\.c$")
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-mavx2;-mbmi2")
  elseif(f MATCHES "x86_features\\.c$")
    set_source_files_properties(${f} PROPERTIES COMPILE_OPTIONS "-mxsave")
  endif()
endforeach()
target_link_libraries(androidrecomp PUBLIC zlibng)
target_compile_definitions(androidrecomp PUBLIC ARC_HAVE_ZLIB)

# SDL2 supplies the window, the GL context and the event loop. Without it the
# library still loads and reports, it just cannot open a window -- and GL
# imports stay outstanding, since they bind through the live GL driver.
find_package(SDL2 CONFIG QUIET)
if(SDL2_FOUND)
  target_link_libraries(androidrecomp PUBLIC
    $<TARGET_NAME_IF_EXISTS:SDL2::SDL2>
    $<TARGET_NAME_IF_EXISTS:SDL2::SDL2main>)
  target_compile_definitions(androidrecomp PUBLIC ARC_HAVE_SDL2)
  message(STATUS "androidrecomp: SDL2 found -- window enabled")
else()
  message(STATUS "androidrecomp: no SDL2 -- headless, no window")
endif()

# Standalone triage tool. Ports usually build their own host instead, linking
# the library above and passing their own contract.
if(PROJECT_IS_TOP_LEVEL OR NOT DEFINED PROJECT_IS_TOP_LEVEL)
  add_executable(arc_host tools/arc_host.cpp)
  target_link_libraries(arc_host PRIVATE androidrecomp)
endif()

# The lifted program, when one has been generated. Building it here rather than
# from the verification driver means the dependency discovery above -- zlib,
# SDL2, the platform libraries -- is done once and reused, instead of being
# guessed at a second time.
#
#   python tools/lifter.py libengine.so --out generated
#   cmake -S . -B build-lifted -DARC_LIFTED_DIR=generated
#   cmake --build build-lifted
set(ARC_LIFTED_DIR "" CACHE PATH "directory of generated lifted C")
# One store per guest function call, in exchange for knowing which functions
# ran when something faults. Worth it while a port is being brought up.
option(ARC_FRAMES "record which lifted functions were entered" ON)
if(ARC_FRAMES)
  add_compile_definitions(ARC_FRAMES)
endif()
if(ARC_LIFTED_DIR)
  file(TO_CMAKE_PATH "${ARC_LIFTED_DIR}" ARC_LIFTED_DIR)
  file(GLOB ARC_LIFTED_SOURCES "${ARC_LIFTED_DIR}/*.c")
  list(LENGTH ARC_LIFTED_SOURCES ARC_LIFTED_COUNT)
  if(ARC_LIFTED_COUNT EQUAL 0)
    message(FATAL_ERROR "no generated C in ${ARC_LIFTED_DIR}")
  endif()
  message(STATUS "androidrecomp: lifted program, ${ARC_LIFTED_COUNT} units")
  # The lifter emits arc_dispatch; the runtime's fallback must stand down.
  target_compile_definitions(androidrecomp PUBLIC ARC_LIFTED)
  add_library(lifted SHARED ${ARC_LIFTED_SOURCES}
                            tools/lift_harness.cpp)
  target_include_directories(lifted PRIVATE runtime "${ARC_LIFTED_DIR}")
  target_link_libraries(lifted PRIVATE androidrecomp)
  set_target_properties(lifted PROPERTIES C_STANDARD 11)
  if(MSVC)
    # Optimising 430 MB of generated C buys nothing while it is being checked
    # for correctness, and costs a great deal of build time.
    target_compile_options(lifted PRIVATE /Od /MP)
  else()
    target_compile_options(lifted PRIVATE -O0)
  endif()

  # The boot attempt: runs the lifted program's static constructors, then an
  # entry point. Links the lifted code directly rather than through the shared
  # library, so a fault lands in this process with a usable stack.
  # mods/ (local, 2026-12-02): the game mods, which reach the game only through mods/game.h; game_pc.cpp is the
  # PC port's implementation of it. arc_boot.cpp includes them by relative path: an include directory added to the
  # target would change the compile command of every lifted unit and rebuild them all.
  set(ARC_MODS_SOURCES mods/game_pc.cpp mods/mods.cpp mods/store.cpp mods/store_src.cpp mods/store_layout_src.cpp mods/camera.cpp mods/indicators.cpp mods/indicators_src.cpp
  mods/culling_src.cpp mods/weather_src.cpp mods/drops_src.cpp mods/landing_src.cpp mods/item_src.cpp mods/update_src.cpp mods/reward_src.cpp mods/bonus_src.cpp mods/pool_src.cpp mods/idfind_src.cpp mods/textpool_src.cpp mods/xml_src.cpp mods/intern_src.cpp mods/dsa_src.cpp mods/atlas_src.cpp
                       mods/weather.cpp mods/town.cpp mods/joblist.cpp mods/title.cpp mods/hud.cpp mods/tap.cpp mods/drawsort_src.cpp mods/download.cpp mods/pictures.cpp)
  add_executable(arc_boot tools/arc_boot.cpp ${ARC_MODS_SOURCES} ${ARC_LIFTED_SOURCES})
  target_include_directories(arc_boot PRIVATE runtime "${ARC_LIFTED_DIR}")
  target_link_libraries(arc_boot PRIVATE androidrecomp)
  # ARC_BOOT_OPT (local, 2026-11-29): the optimisation flag for arc_boot's lifted code. /Od by default as
  # upstream; an optimised build goes in its own build directory, e.g. -DARC_BOOT_OPT=/O2 in build-opt.
  if(MSVC)
    set(ARC_BOOT_OPT "/Od" CACHE STRING "optimisation flag for arc_boot (MSVC/clang-cl)")
  else()
    set(ARC_BOOT_OPT "-O0" CACHE STRING "optimisation flag for arc_boot")
  endif()
  if(MSVC)
    target_compile_options(arc_boot PRIVATE ${ARC_BOOT_OPT} /MP)
    # A map file, because a Release build has no PDB and the lifted functions
    # are not exported: without it a fault in this executable can only be
    # reported as an offset. /MAP costs a relink, not a rebuild.
    target_link_options(arc_boot PRIVATE /MAP)
  elseif(MINGW)
    target_compile_options(arc_boot PRIVATE ${ARC_BOOT_OPT})
    target_link_options(arc_boot PRIVATE -static "-Wl,-Map=$<TARGET_FILE_DIR:arc_boot>/arc_boot.map")
  else()
    target_compile_options(arc_boot PRIVATE -O0)
  endif()
  if(WIN32)
    # ARC_EXE_ICON (local, 2026-12-03): the .ico built into arc_boot.exe as its first icon. Windows 11's taskbar
    # showed a generic icon although the window had been sent the icon at runtime (WM_SETICON; the title bar had
    # it, Nick). SDL gives its window class the exe's first icon (ExtractIconEx), and the taskbar and Explorer use
    # it. The icon is game art made from the player's APK (tstorecomp tools\make_icon.py, tsto.ico, not in git),
    # so it is taken from beside this folder at configure time; without the file the exe simply has no icon.
    set(ARC_EXE_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../tsto.ico" CACHE FILEPATH "icon built into arc_boot.exe")
    if(EXISTS "${ARC_EXE_ICON}")
      file(TO_NATIVE_PATH "${ARC_EXE_ICON}" _arc_icon_native)
      string(REPLACE "\\" "\\\\" _arc_icon_native "${_arc_icon_native}")
      file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/arc_boot_icon.rc" "1 ICON \"${_arc_icon_native}\"\n")
      target_sources(arc_boot PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/arc_boot_icon.rc")
      set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/arc_boot_icon.rc" APPEND PROPERTY OBJECT_DEPENDS "${ARC_EXE_ICON}")
      message(STATUS "arc_boot icon: ${ARC_EXE_ICON}")
    else()
      message(STATUS "arc_boot icon: none (${ARC_EXE_ICON} not found)")
    endif()
  endif()
endif()
