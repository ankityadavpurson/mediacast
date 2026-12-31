cmake_minimum_required(VERSION 3.20)
# The only place the version is written. The release workflow changes it.
project(MediaCast VERSION 1.1.0 LANGUAGES CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Runtime built in, so the exe needs nothing installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)
add_compile_options(/utf-8 /W4 /permissive- /EHsc)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

configure_file(src/version.h.in version.h @ONLY)
configure_file(res/app.manifest.in app.manifest @ONLY)
include_directories(${CMAKE_BINARY_DIR})

add_library(core STATIC src/util.cpp src/dlna.cpp src/mediaserver.cpp src/probe.cpp src/settings.cpp src/player.cpp src/engine.cpp src/browser.cpp src/remote.cpp src/qr.cpp src/update.cpp)
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/res/remote.html;${CMAKE_SOURCE_DIR}/res/app.ico;${CMAKE_BINARY_DIR}/version.h;${CMAKE_BINARY_DIR}/app.manifest")
target_link_libraries(core PUBLIC ws2_32 winhttp iphlpapi bcrypt shlwapi mfplat mfreadwrite mfuuid propsys ole32 mpr)

add_executable(MediaCast WIN32 src/main.cpp res/app.rc)
target_link_libraries(MediaCast PRIVATE core d2d1 dwrite dwmapi comctl32 shell32 user32 gdi32 advapi32)
target_link_options(MediaCast PRIVATE /MANIFEST:NO)

add_executable(mediacast-cli src/cli.cpp)
target_link_libraries(mediacast-cli PRIVATE core)
add_executable(unit tests/unit.cpp)
target_link_libraries(unit PRIVATE core)
