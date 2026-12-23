if(NOT KK_TESTS)
  return()
endif()
enable_testing()

add_executable(core_test tests/core_test.cpp)
target_link_libraries(core_test kk-core)
add_test(NAME core COMMAND core_test)

add_executable(stream_test tests/stream_test.cpp)
target_link_libraries(stream_test kk-core)
foreach(group trouble settings screen-high screen-baseline screen-auto screen-lossless)
  add_test(NAME ${group} COMMAND stream_test ${group})
endforeach()

if(WIN32 OR APPLE)
  return()
endif()

# The window, drawn in memory. ImGui is built once more here, with the hooks that tell where things are.
add_executable(ui_test tests/ui_test.cpp src/platform/linux_tray.cpp ${KK_WINDOW_SOURCES})
kk_window_target(ui_test)
target_compile_definitions(ui_test PRIVATE IMGUI_ENABLE_TEST_ENGINE)
foreach(group new-screen sizes sound limits menu themes live own-window crash taken-over nothing-yet hiding)
  add_test(NAME window-${group} COMMAND ui_test ${group})
endforeach()

# The parts for Windows and macOS that can run here
add_executable(other_test tests/other_test.cpp src/platform/other_devices.cpp src/platform/other_tray.cpp src/platform/post.cpp src/core/config.cpp)
target_include_directories(other_test PRIVATE src)
target_link_libraries(other_test PkgConfig::GST nlohmann_json::nlohmann_json SDL3::SDL3)
foreach(call CreateTray DestroyTray CreateTrayMenu GetTrayMenu SetTrayIcon SetTrayTooltip InsertTrayEntryAt RemoveTrayEntry SetTrayEntryCallback ShowSimpleMessageBox)
  target_link_options(other_test PRIVATE -Wl,--wrap=SDL_${call})
endforeach()

if(KK_SESSION_TESTS)
  add_test(NAME other-systems COMMAND other_test)
  add_test(NAME apprun COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/apprun_test.sh ${CMAKE_CURRENT_SOURCE_DIR}/packaging/AppRun)
  foreach(part tray hiding permission original crash options)
    add_test(NAME program-${part} COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/program_test.py $<TARGET_FILE:kk-caster> ${part})
    set_tests_properties(program-${part} PROPERTIES RUN_SERIAL ON TIMEOUT 180)  # there is one tray
  endforeach()
  foreach(group opus opus-surround opus-other aac aac-other echo cleaned loops restart)
    add_test(NAME ${group} COMMAND stream_test ${group})
  endforeach()
  # These change the default device and restart the sound system, so nothing else may run then
  set_tests_properties(echo cleaned loops restart PROPERTIES RUN_SERIAL ON)
  add_test(NAME window-live-sound COMMAND ui_test live-sound)
endif()
