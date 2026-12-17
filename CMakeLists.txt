cmake_minimum_required(VERSION 3.20)
project(iPodManager VERSION 1.1.0 LANGUAGES C CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "iPodManager requires Windows x64")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/utf-8)
else()
  add_link_options(-static)
endif()

add_library(inflate STATIC third_party/miniz/miniz_tinfl.c)
target_include_directories(inflate PUBLIC third_party/miniz)
target_compile_definitions(inflate PUBLIC MINIZ_NO_ARCHIVE_APIS MINIZ_NO_DEFLATE_APIS)

add_library(apple_voiceover STATIC src/voiceover/apple_voiceover.cpp)
target_compile_definitions(apple_voiceover PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
target_link_libraries(apple_voiceover PUBLIC wintrust crypt32 shell32 advapi32)

add_library(manager STATIC
  src/core.cpp src/itunes.cpp src/library.cpp src/playlist_files.cpp src/library_delete.cpp src/shuffle.cpp src/sync.cpp
  src/sync_inventory.cpp src/sync_transaction.cpp src/windows_media.cpp src/windows_device.cpp)
target_include_directories(manager PUBLIC src PRIVATE third_party)
target_compile_definitions(manager PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(manager PUBLIC inflate apple_voiceover bcrypt ole32 oleaut32 shell32 propsys shlwapi xmllite
  mfplat mfreadwrite mfplay mfuuid setupapi cfgmgr32 uuid winmm)

set(GUI_SOURCES src/main.cpp src/itunes_dialog.cpp src/track_picker.cpp src/delete_dialog.cpp src/sync_dialog.cpp src/message_dialog.cpp src/win32_visuals.cpp src/iPodManager.rc)
set(GUI_LIBRARIES manager comctl32 comdlg32 uxtheme gdi32 gdiplus)
add_executable(iPodManager WIN32 ${GUI_SOURCES})
set_property(SOURCE src/iPodManager.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/iPodManager.manifest")
target_link_libraries(iPodManager PRIVATE ${GUI_LIBRARIES})
if(MSVC)
  target_link_options(iPodManager PRIVATE /MANIFEST:NO)
else()
  target_link_options(iPodManager PRIVATE -municode)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(manager_tests tests/manager_tests.cpp)
  target_link_libraries(manager_tests PRIVATE manager)
  target_include_directories(manager_tests PRIVATE third_party)
  add_test(NAME manager COMMAND manager_tests)

  add_executable(sync_benchmark EXCLUDE_FROM_ALL tests/sync_benchmark.cpp)
  target_link_libraries(sync_benchmark PRIVATE manager)
  if(NOT MSVC)
    target_link_options(sync_benchmark PRIVATE -municode)
  endif()

  add_executable(shuffle_acceptance EXCLUDE_FROM_ALL tests/shuffle_acceptance.cpp)
  target_link_libraries(shuffle_acceptance PRIVATE manager)
  target_include_directories(shuffle_acceptance PRIVATE third_party)
  if(NOT MSVC)
    target_link_options(shuffle_acceptance PRIVATE -municode)
  endif()

  # Regenerates src/iPodManager.ico from the shared shuffle drawing.
  add_executable(make_icon EXCLUDE_FROM_ALL tests/make_icon.cpp src/win32_visuals.cpp)
  target_include_directories(make_icon PRIVATE src)
  target_compile_definitions(make_icon PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
  target_link_libraries(make_icon PRIVATE comctl32 uxtheme gdi32 gdiplus)
  if(NOT MSVC)
    target_link_options(make_icon PRIVATE -municode)
  endif()

  # Prints how read_itunes classifies the playlists of a library file (read-only).
  add_executable(itl_probe EXCLUDE_FROM_ALL tests/itl_probe.cpp)
  target_link_libraries(itl_probe PRIVATE manager)
  if(NOT MSVC)
    target_link_options(itl_probe PRIVATE -municode)
  endif()

  # Exercises the real Apple VoiceOver Kit: installed or portable location, isolation,
  # every language and engine reuse. Needs a kit; see tests/voiceover_checks.ps1.
  add_executable(voiceover_probe EXCLUDE_FROM_ALL tests/voiceover_probe.cpp)
  target_include_directories(voiceover_probe PRIVATE src)
  target_compile_definitions(voiceover_probe PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
  target_link_libraries(voiceover_probe PRIVATE apple_voiceover)
  if(NOT MSVC)
    target_link_options(voiceover_probe PRIVATE -municode)
  endif()

  add_executable(iPodManagerGuiReview WIN32 EXCLUDE_FROM_ALL ${GUI_SOURCES})
  target_compile_definitions(iPodManagerGuiReview PRIVATE IPOD_GUI_REVIEW)
  target_include_directories(iPodManagerGuiReview PRIVATE tests)
  target_link_libraries(iPodManagerGuiReview PRIVATE ${GUI_LIBRARIES} dwmapi psapi)
  if(MSVC)
    target_link_options(iPodManagerGuiReview PRIVATE /MANIFEST:NO)
  else()
    target_link_options(iPodManagerGuiReview PRIVATE -municode)
  endif()
endif()
