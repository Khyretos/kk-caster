cmake_minimum_required(VERSION 3.24)
project(kk-caster VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(KK_SYSTEM_SDL "Use the SDL3 of the system instead of building it" OFF)
option(KK_TESTS "Build the tests" ON)
option(KK_SESSION_TESTS "Also test sound, the tray and the whole program; run ctest inside tests/session.sh" OFF)
option(KK_COVERAGE "Count which lines the tests run, see tools/coverage.sh" OFF)

# ---- Libraries: fixed versions, checked by hash -------------------------------
include(FetchContent)
FetchContent_Declare(imgui URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz URL_HASH SHA256=ab054563b427b32d3096a1bd975813d355aaabecfeb537f13cfda9d1dedfe2af SOURCE_SUBDIR none)
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)
FetchContent_MakeAvailable(imgui json)
if(KK_SYSTEM_SDL)
  find_package(SDL3 REQUIRED CONFIG)
else()
  set(SDL_SHARED OFF)
  set(SDL_STATIC ON)
  set(SDL_TEST_LIBRARY OFF)
  # Only a window is needed; sound and controllers are not SDL's job here.
  foreach(part AUDIO JOYSTICK HAPTIC HIDAPI SENSOR CAMERA GPU)
    set(SDL_${part} OFF)
  endforeach()
  FetchContent_Declare(sdl URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427)
  FetchContent_MakeAvailable(sdl)
endif()

find_package(PkgConfig REQUIRED)
# Older versions crash on screens and graphics cards. tools/build-libraries.sh makes the right one.
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0>=1.28 gstreamer-app-1.0 gstreamer-video-1.0 glib-2.0)

if(KK_COVERAGE)
  add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:--coverage;-O0;-fprofile-update=atomic>")
  add_link_options(--coverage)
endif()

# ---- Streaming, without a window ----------------------------------------------
add_library(kk-core STATIC src/core/check.cpp src/core/config.cpp src/core/crash.cpp src/core/log.cpp src/core/pipeline.cpp src/core/stream.cpp src/platform/post.cpp)
target_include_directories(kk-core PUBLIC src)
target_link_libraries(kk-core PUBLIC PkgConfig::GST nlohmann_json::nlohmann_json)
if(WIN32 OR APPLE)
  target_sources(kk-core PRIVATE src/platform/other_devices.cpp)
else()
  pkg_check_modules(LINUX REQUIRED IMPORTED_TARGET gio-2.0 gio-unix-2.0 libpipewire-0.3)
  find_package(Threads REQUIRED)
  target_sources(kk-core PRIVATE src/platform/linux_glib.cpp src/platform/linux_portal.cpp src/platform/linux_sound.cpp)
  target_link_libraries(kk-core PUBLIC PkgConfig::LINUX Threads::Threads)
endif()
if(NOT MSVC)
  target_compile_options(kk-core PRIVATE -Wall -Wextra)
endif()

# ---- The app ---------------------------------------------------------------------
include(cmake/app.cmake)

include(cmake/tests.cmake)
