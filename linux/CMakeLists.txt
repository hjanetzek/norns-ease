# the build of Noodles (Linux only), with system libraries where the distribution has them.
#   CC=clang CXX=clang++ cmake -S linux -B build-linux -G Ninja && ninja -C build-linux
# clang, not gcc: the sources use designated initializers that g++ rejects.
# see linux/README.md for the packages. step 1 of the Linux port: the norns core with the Linux
# device layer upstream norns already has (ALSA MIDI, udev, HID, serial) and a plain SDL window.
# the Noodles window, panes and the DAW bridge's Linux side come next.
cmake_minimum_required(VERSION 3.16)
project(noodles C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_C_STANDARD 11)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(R ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
set(M ${R}/matron/src)
set(L ${M}/platform/linux)
set(T ${R}/third-party)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
# lua 5.3's pkg-config name differs: lua53 (Arch), lua5.3 (Alpine, Debian), lua-5.3
pkg_search_module(LUA REQUIRED IMPORTED_TARGET lua53 lua5.3 lua-5.3)
pkg_check_modules(SYSDEPS REQUIRED IMPORTED_TARGET
  cairo cairo-ft liblo sndfile jack libudev libevdev glib-2.0)
add_library(norns-deps INTERFACE)
target_link_libraries(norns-deps INTERFACE PkgConfig::LUA PkgConfig::SYSDEPS)

# two builds of norns, both by default:
#   norns         the desktop: the Noodles window (SDL), its menus, SETUP, HARD; zeroconf
#   norns-engine  norns as an engine (zynthian): no window, no SDL, curl or avahi; the screen,
#                 the virtual devices and the controls through the shared memory and UDP only
option(NORNS_BUILD_DESKTOP "norns, the desktop build with its window" ON)
option(NORNS_BUILD_ENGINE "norns-engine, the build for zynthian" ON)
if(NORNS_BUILD_DESKTOP)
  pkg_check_modules(DESKTOPDEPS REQUIRED IMPORTED_TARGET sdl2 libcurl avahi-compat-libdns_sd)
endif()
find_package(nng REQUIRED) # no .pc file, a CMake package
# ease-mpe's control surface (the grid and arc a host shows): its header, from the submodule
# third-party/ease-mpe (pinned: the package builds take that commit), or -DEASEMPE_DIR
find_path(EASEMPE_INCLUDE_DIR easempe_surface.h NO_DEFAULT_PATH
  HINTS ${EASEMPE_DIR} ${T}/ease-mpe/native/include)
if(NOT EASEMPE_INCLUDE_DIR)
  message(FATAL_ERROR "easempe_surface.h not found: git submodule update --init third-party/ease-mpe")
endif()
message(STATUS "ease-mpe surface: ${EASEMPE_INCLUDE_DIR}")

foreach(sub crone/softcut/softcut-lib/src third-party/link/include third-party/lua-cjson)
  if(NOT EXISTS ${R}/${sub})
    message(FATAL_ERROR "${sub} is missing: git submodule update --init")
  endif()
endforeach()

# moodycamel's queues: concurrentqueue from the system if it is there, readerwriterqueue
# (no package) from the submodule
find_path(CONCURRENTQUEUE_DIR blockingconcurrentqueue.h
  PATHS /usr/include/concurrentqueue/moodycamel /usr/include/concurrentqueue NO_DEFAULT_PATH)
if(NOT CONCURRENTQUEUE_DIR)
  set(CONCURRENTQUEUE_DIR ${T}/concurrentqueue)
endif()
message(STATUS "concurrentqueue: ${CONCURRENTQUEUE_DIR}")

# Ableton Link (header-only, no package): the submodule with its own asio. Link 3.0.5 uses asio
# calls that asio 1.33 removed, so a current system asio does not build it
add_library(link-c STATIC ${T}/link/extensions/abl_link/src/abl_link.cpp)
option(USE_SYSTEM_ASIO "Ableton Link with the system's asio (1.32 or older) instead of Link's own" OFF)
if(USE_SYSTEM_ASIO)
  find_path(ASIO_DIR asio.hpp)
endif()
if(NOT ASIO_DIR)
  set(ASIO_DIR ${T}/link/modules/asio-standalone/asio/include)
  if(NOT EXISTS ${ASIO_DIR}/asio.hpp)
    message(FATAL_ERROR "no asio: git -C third-party/link submodule update --init modules/asio-standalone")
  endif()
endif()
message(STATUS "asio: ${ASIO_DIR}")
target_include_directories(link-c PUBLIC ${T}/link/extensions/abl_link/include
  PRIVATE ${T}/link/include ${ASIO_DIR})
target_compile_definitions(link-c PRIVATE LINK_PLATFORM_LINUX)
target_link_libraries(link-c PUBLIC Threads::Threads)

# lua-cjson is linked into matron (luaopen_cjson), so not the system's module
add_library(cjson STATIC ${T}/lua-cjson/lua_cjson.c ${T}/lua-cjson/strbuf.c ${T}/lua-cjson/fpconv.c)
target_compile_definitions(cjson PRIVATE NDEBUG)
target_link_libraries(cjson PRIVATE norns-deps)

# libmonome (grid, arc), built from source (no distribution packages it) at the commit
# linux/README.md names: monome_serial.c goes in front of its udev lookup
set(LIBMONOME_DIR ${R}/../deps-linux/libmonome CACHE PATH "libmonome source (github.com/monome/libmonome)")
set(LM ${LIBMONOME_DIR}/src)
if(NOT EXISTS ${LM}/libmonome.c)
  message(FATAL_ERROR "no libmonome source in ${LIBMONOME_DIR} (see linux/README.md)")
endif()
add_library(monome STATIC ${LM}/libmonome.c ${LM}/rotation.c ${LM}/monobright.c
  ${LM}/proto/40h.c ${LM}/proto/series.c ${LM}/proto/mext.c
  ${LM}/platform/linux.c ${LM}/platform/linux_libudev.c ${LM}/platform/posix.c ${LM}/platform/embed.c)
# the virtual grid and arc have no udev entry: monome_serial.c answers for them
target_sources(monome PRIVATE ${L}/monome_serial.c)
set_source_files_properties(${LM}/platform/linux_libudev.c PROPERTIES
  COMPILE_DEFINITIONS monome_platform_get_dev_serial=monome_udev_get_dev_serial)
target_include_directories(monome PUBLIC ${LIBMONOME_DIR}/public PRIVATE ${LM} ${LM}/private ${LM}/proto)
target_compile_definitions(monome PRIVATE EMBED_PROTOS)
target_link_libraries(monome PUBLIC norns-deps Threads::Threads)

execute_process(COMMAND git -C ${R} rev-parse HEAD OUTPUT_VARIABLE GIT_HASH OUTPUT_STRIP_TRAILING_WHITESPACE)

# matron, crone and softcut in one program, as norns/wscript builds it for a desktop
file(GLOB CORE CONFIGURE_DEPENDS ${M}/*.cc ${M}/*.cpp ${M}/clocks/*.cc ${R}/crone/src/*.cpp
  ${R}/crone/softcut/softcut-lib/src/*.cpp ${R}/norns/*.cpp)
list(FILTER CORE EXCLUDE REGEX "/crone/src/(cos_win|convert)")

list(FILTER CORE EXCLUDE REGEX "/norns/main\\.cpp$") # noodles_main.cc instead

# what both builds have: matron's devices and screen, the shared memory and the UDP controls
# (plugin/noodles_shm.h, remote_protocol.h), the virtual grid, arc and crow behind them
set(COMMON_SOURCES ${CORE}
  ${M}/device/device.cc ${M}/device/device_list.cc ${M}/device/device_midi.cc ${M}/device/device_monome.cc
  ${M}/device/device_hid.cc ${M}/device/device_serial.cc ${M}/device/device_crow.cc ${M}/device/device_monitor.cc
  ${M}/hardware/input.cc ${M}/hardware/io.cc ${M}/hardware/platform.cc ${M}/hardware/screen.cc
  ${M}/hardware/stat.cc ${M}/hardware/screen/shm.cc ${M}/hardware/screen_dlist.cc
  # no pi hardware on a PC: battery, i2c and the oled do nothing
  ${L}/hardware_null.cc
  ${L}/remote.c ${L}/noodles_main.cc ${L}/headless_devices.cc ${L}/grid_labels.cc
  ${L}/vgrid_proto.c ${L}/vgrid_device.c ${L}/vcrow_sim.c ${L}/vcrow_device.c)
# the desktop's: the SDL screen and window, its panes, skins and menus, SETUP, HARD
set(DESKTOP_SOURCES
  ${M}/hardware/screen/sdl.cc ${M}/hardware/input/sdl.cc
  ${L}/sdl_window.cc ${L}/vpanes.cc ${L}/norns_files.cc ${L}/window_menu.cc ${L}/settings.cc
  ${L}/hw_norns.cc ${R}/plugin/menu.c ${L}/device_skin.c ${L}/skin_theme.c ${L}/window_keys.c
  ${L}/vgrid_skin.c ${L}/vgrid_turn.c ${L}/varc_skin.c ${L}/vkeys_skin.c ${L}/vcrow_skin.c)

function(norns_program name)
  target_include_directories(${name} PRIVATE
    ${L}/include ${M} ${M}/device ${M}/hardware ${R}/norns ${L} ${R}/plugin ${EASEMPE_INCLUDE_DIR}
    ${CONCURRENTQUEUE_DIR} ${T}/readerwriterqueue ${R}/crone ${R}/crone/src ${R}/crone/faust
    ${R}/crone/softcut/softcut-lib/include)
  target_compile_definitions(${name} PRIVATE
    NORNS_DESKTOP HAVE_ABLETON_LINK=1 HAVE_LUA_CJSON=1 _GNU_SOURCE
    VERSION_MAJOR=0 VERSION_MINOR=0 VERSION_PATCH=0 VERSION_HASH="${GIT_HASH}")
  target_compile_options(${name} PRIVATE -O3 -Wall -include ${L}/compat.h)
  target_link_libraries(${name} PRIVATE link-c cjson monome nng::nng norns-deps Threads::Threads atomic m)
endfunction()

set(NORNS_PROGRAMS)
if(NORNS_BUILD_DESKTOP)
  add_executable(norns ${COMMON_SOURCES} ${DESKTOP_SOURCES})
  norns_program(norns)
  target_compile_definitions(norns PRIVATE NOODLES_UI NORNS_SDL)
  target_link_libraries(norns PRIVATE PkgConfig::DESKTOPDEPS)
  list(APPEND NORNS_PROGRAMS norns)
endif()
if(NORNS_BUILD_ENGINE)
  add_executable(norns-engine ${COMMON_SOURCES})
  norns_program(norns-engine)
  target_compile_definitions(norns-engine PRIVATE NORNS_ENGINE)
  list(APPEND NORNS_PROGRAMS norns-engine)
endif()
# lua C modules resolve against the executable
set_target_properties(norns PROPERTIES ENABLE_EXPORTS ON)

add_executable(ws-wrapper ${R}/ws-wrapper/src/main.c)
target_link_libraries(ws-wrapper PRIVATE nng::nng Threads::Threads)

# the DAW bridge's timing core, with simulated clocks
add_executable(bridge-core-test ${R}/linux/tests/bridge_core_test.c ${R}/plugin/bridge_core.c)
target_include_directories(bridge-core-test PRIVATE ${R}/plugin)
target_link_libraries(bridge-core-test PRIVATE Threads::Threads m)

# jack_connect, jack_disconnect and jack_lsp (Crone.sc and scripts call them): PipeWire's JACK
# has none, and jack-example-tools is not always installed. one source, argv[0] selects; run.sh
# puts them after the system's on PATH, so installed ones win
foreach(tool jack_connect jack_disconnect jack_lsp)
  add_executable(${tool} ${R}/linux/jack_tools.c)
  target_link_libraries(${tool} PRIVATE norns-deps)
  set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endforeach()

# what a running Noodles shows the plugin, for development (linux/shm_peek.c)
add_executable(norns-shm-peek ${R}/linux/shm_peek.c)
target_include_directories(norns-shm-peek PRIVATE ${R}/plugin)
target_compile_definitions(norns-shm-peek PRIVATE _GNU_SOURCE)
target_link_libraries(norns-shm-peek PRIVATE norns-deps)

# the DAW plugin's partner: a jack client next to norns (plugin/daw_bridge.c)
add_executable(daw-bridge ${R}/plugin/daw_bridge.c ${R}/plugin/bridge_core.c)
target_include_directories(daw-bridge PRIVATE ${R}/plugin ${M}/clocks)
target_compile_definitions(daw-bridge PRIVATE _GNU_SOURCE)
target_link_libraries(daw-bridge PRIVATE norns-deps Threads::Threads m)

# tests (ctest --test-dir build-linux): the bridge's timing, the skins, the virtual devices
enable_testing()
add_test(NAME bridge-core COMMAND bridge-core-test)
add_executable(device-skin-test EXCLUDE_FROM_ALL ${R}/linux/tests/device_skin_test.c ${L}/device_skin.c
  ${L}/vgrid_skin.c ${L}/varc_skin.c ${L}/vkeys_skin.c ${L}/vcrow_skin.c ${L}/skin_theme.c)
add_executable(vgrid-test ${R}/linux/tests/vgrid_test.c ${L}/vgrid_proto.c ${L}/vgrid_device.c)
add_executable(vcrow-test ${R}/linux/tests/vcrow_test.c ${L}/vcrow_sim.c ${L}/vcrow_device.c)
add_executable(window-keys-test ${R}/linux/tests/window_keys_test.c ${L}/window_keys.c)
foreach(t device-skin vgrid vcrow window-keys)
  target_include_directories(${t}-test PRIVATE ${L})
  target_link_libraries(${t}-test PRIVATE norns-deps monome Threads::Threads m util)
endforeach()
add_executable(shm-test ${R}/linux/tests/shm_test.c ${L}/remote.c)
target_include_directories(shm-test PRIVATE ${L} ${R}/plugin)
target_compile_definitions(shm-test PRIVATE _GNU_SOURCE)
target_link_libraries(shm-test PRIVATE Threads::Threads)
add_test(NAME shm COMMAND shm-test)
add_custom_target(tests DEPENDS shm-test bridge-core-test device-skin-test vgrid-test vcrow-test window-keys-test)
# device-skin-test checks the Mac layout of the buttons, not Noodles': it needs updating first
add_test(NAME vgrid COMMAND vgrid-test)
add_test(NAME vcrow COMMAND vcrow-test WORKING_DIRECTORY ${R})
add_test(NAME window-keys COMMAND window-keys-test)
# the display list's Python replayer against a frame matron recorded
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME display-list COMMAND ${Python3_EXECUTABLE} linux/tests/display_list_test.py WORKING_DIRECTORY ${R})
# norns_host (linux/python/norns_host: what a host of norns needs) against its fakes, with pytest
execute_process(COMMAND ${Python3_EXECUTABLE} -c "import pytest" RESULT_VARIABLE NORNS_NO_PYTEST OUTPUT_QUIET ERROR_QUIET)
if(NOT NORNS_NO_PYTEST EQUAL 0)
  message(FATAL_ERROR "pytest not found: norns_host's tests need it (pacman -S python-pytest)")
endif()
add_test(NAME norns-host COMMAND ${Python3_EXECUTABLE} -m pytest -q -p no:cacheprovider linux/python/tests
  WORKING_DIRECTORY ${R})
set_tests_properties(norns-host PROPERTIES ENVIRONMENT "NORNS_SHM_PEEK=$<TARGET_FILE:norns-shm-peek>")
# the lua core's scenarios, with the system's lua 5.3
find_program(LUA53 NAMES lua5.3 lua53)
if(LUA53)
  foreach(t device_slots fileselect_finder input_modes keyboard_hardware menu_pages output_fader screen_idle)
    add_test(NAME lua-${t} COMMAND ${LUA53} linux/tests/${t}_test.lua WORKING_DIRECTORY ${R})
    set_tests_properties(lua-${t} PROPERTIES ENVIRONMENT NORNS_HARDWARE_KEYS=1 FAIL_REGULAR_EXPRESSION "FAIL|[1-9][0-9]* failures")
  endforeach()
  add_test(NAME lua-virtual_home COMMAND sh -c "d=$(mktemp -d) && HOME=$d ${LUA53} linux/tests/virtual_home_test.lua lua/core/virtual_home.lua; r=$?; rm -rf $d; exit $r"
    WORKING_DIRECTORY ${R})
endif()

# installing: cmake --install build-linux [--prefix /usr]
#   bin/norns-run          the launcher (linux/run.sh, with the paths below)
#   lib/norns/             norns, ws-wrapper, daw-bridge; bin/ the jack tools
#   share/norns/           lua, sc, resources, update/version.txt (a norns home links it as "norns")
include(GNUInstallDirs)
# lib/norns, also where GNUInstallDirs' LIBDIR is lib64 (Alpine): programs, not libraries
set(NORNS_LIBEXEC ${CMAKE_INSTALL_PREFIX}/lib/norns)
set(NORNS_SHARE ${CMAKE_INSTALL_FULL_DATADIR}/norns)
install(TARGETS ${NORNS_PROGRAMS} ws-wrapper daw-bridge RUNTIME DESTINATION ${NORNS_LIBEXEC})
install(TARGETS jack_connect jack_disconnect jack_lsp RUNTIME DESTINATION ${NORNS_LIBEXEC}/bin)
install(TARGETS norns-shm-peek RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${R}/lua ${R}/sc ${R}/resources DESTINATION ${NORNS_SHARE})
install(FILES ${R}/update/version.txt DESTINATION ${NORNS_SHARE}/update)
# norns_host, importable: Python's site-packages under this prefix (/usr: /usr/lib/python3.X/site-packages)
execute_process(COMMAND ${Python3_EXECUTABLE} -c
  "import sysconfig; print(sysconfig.get_path('purelib', vars={'base': '${CMAKE_INSTALL_PREFIX}'}))"
  OUTPUT_VARIABLE NORNS_PYTHON_SITE OUTPUT_STRIP_TRAILING_WHITESPACE)
message(STATUS "norns_host: ${NORNS_PYTHON_SITE}")
install(DIRECTORY ${R}/linux/python/norns_host DESTINATION ${NORNS_PYTHON_SITE} PATTERN __pycache__ EXCLUDE)
install(DIRECTORY ${R}/doc DESTINATION ${NORNS_SHARE}) # the lua docs maiden serves at /doc
install(DIRECTORY ${R}/mods DESTINATION ${NORNS_SHARE}) # mods norns-run links into dust/code
# maiden, if linux/setup-maiden.sh built it: the server in lib/norns, its web app and the script
# catalog's sources in share/norns/maiden
set(NORNS_MAIDEN_DIR ${R}/../deps-linux/maiden CACHE PATH "maiden, built by linux/setup-maiden.sh")
if(EXISTS ${NORNS_MAIDEN_DIR}/backend/zig-out/bin/maiden AND EXISTS ${NORNS_MAIDEN_DIR}/web/build/index.html)
  message(STATUS "maiden: ${NORNS_MAIDEN_DIR} (installed with norns)")
  install(PROGRAMS ${NORNS_MAIDEN_DIR}/backend/zig-out/bin/maiden DESTINATION ${NORNS_LIBEXEC})
  install(DIRECTORY ${NORNS_MAIDEN_DIR}/web/build/ DESTINATION ${NORNS_SHARE}/maiden/app)
  install(DIRECTORY ${NORNS_MAIDEN_DIR}/sources DESTINATION ${NORNS_SHARE}/maiden)
  install(FILES ${NORNS_MAIDEN_DIR}/LICENSE DESTINATION ${NORNS_SHARE}/maiden)
else()
  message(STATUS "maiden: not built (linux/setup-maiden.sh), norns is installed without it")
endif()
configure_file(${R}/linux/run.sh ${CMAKE_BINARY_DIR}/norns-run @ONLY)
install(PROGRAMS ${CMAKE_BINARY_DIR}/norns-run DESTINATION ${CMAKE_INSTALL_BINDIR})
