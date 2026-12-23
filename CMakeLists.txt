cmake_minimum_required(VERSION 3.20)
project(offbeat VERSION 0.2.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(Threads REQUIRED)
find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets DBus Network)
cmake_policy(SET CMP0135 NEW)
include(FetchContent)

# Built in, so that only Qt has to be installed.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)
FetchContent_Declare(sqlite URL https://sqlite.org/2025/sqlite-amalgamation-3500400.zip
  URL_HASH SHA256=1d3049dd0f830a025a53105fc79fd2ab9431aea99e137809d064d8ee8356b032)
FetchContent_Declare(taglib URL https://github.com/taglib/taglib/releases/download/v2.1.1/taglib-2.1.1.tar.gz
  URL_HASH SHA256=3716d31f7c83cbf17b67c8cf44dd82b2a2f17e6780472287a16823e70305ddba EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(sqlite taglib)
add_library(sqlite3 STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
target_include_directories(sqlite3 SYSTEM PUBLIC ${sqlite_SOURCE_DIR})
target_compile_definitions(sqlite3 PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_DQS=0)
target_link_libraries(sqlite3 PUBLIC Threads::Threads)

# One library per folder. New .cpp files are picked up by themselves.
function(offbeat_part name)
  file(GLOB files CONFIGURE_DEPENDS src/${name}/*.cpp src/${name}/*.h src/${name}/*.c src/${name}/*.qrc)
  add_library(offbeat_${name} STATIC ${files})
  target_include_directories(offbeat_${name} PUBLIC src)
  target_include_directories(offbeat_${name} SYSTEM PRIVATE third_party third_party/miniaudio)
  target_compile_options(offbeat_${name} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)
  target_link_libraries(offbeat_${name} PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m ${ARGN})
endfunction()
offbeat_part(library sqlite3)
offbeat_part(lyrics)
foreach(part library lyrics)
  target_link_libraries(offbeat_${part} PRIVATE tag)
  target_include_directories(offbeat_${part} SYSTEM PRIVATE ${taglib_SOURCE_DIR}/taglib ${taglib_SOURCE_DIR}/taglib/toolkit
    ${taglib_SOURCE_DIR}/taglib/mpeg/id3v2 ${taglib_SOURCE_DIR}/taglib/mp4 ${taglib_BINARY_DIR})
endforeach()
offbeat_part(decode)
offbeat_part(analysis offbeat_decode)
offbeat_part(recommend)
offbeat_part(player offbeat_decode)
offbeat_part(app offbeat_library offbeat_lyrics offbeat_analysis offbeat_recommend offbeat_player Qt6::Widgets Qt6::DBus Qt6::Network)
set_target_properties(offbeat_app PROPERTIES AUTOMOC ON AUTORCC ON)
set(OFFBEAT_DISCORD_CLIENT_ID "" CACHE STRING "Application id from discord.com/developers; empty hides the Discord switch")
if(NOT OFFBEAT_DISCORD_CLIENT_ID MATCHES "^[0-9]*$")
  message(FATAL_ERROR "OFFBEAT_DISCORD_CLIENT_ID is the number Discord shows as Application ID")
endif()
target_compile_definitions(offbeat_app PUBLIC OFFBEAT_VERSION="${PROJECT_VERSION}" OFFBEAT_DISCORD_CLIENT_ID="${OFFBEAT_DISCORD_CLIENT_ID}")

add_executable(offbeat src/main.cpp)
target_link_libraries(offbeat PRIVATE offbeat_app)

# `cmake --install build --prefix ~/.local` for one user; the default is /usr/local
include(GNUInstallDirs)
install(TARGETS offbeat RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/offbeat.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/offbeat.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES packaging/io.github.udaykiriti.offbeat.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

enable_testing()
foreach(part decode lyrics library analysis recommend player app)  # tests/<part>_test.cpp: plain asserts, no framework
  if(EXISTS ${CMAKE_SOURCE_DIR}/tests/${part}_test.cpp)
    add_executable(${part}_test tests/${part}_test.cpp)
    target_compile_options(${part}_test PRIVATE -Wall -Wextra -UNDEBUG)
    target_link_libraries(${part}_test PRIVATE offbeat_${part})
    target_include_directories(${part}_test SYSTEM PRIVATE third_party/miniaudio)  # its declarations; built in decode
    add_test(NAME ${part} COMMAND ${part}_test)
    set_tests_properties(${part} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
  endif()
endforeach()

# The README screenshots: tools/screenshots.sh. Not installed.
add_executable(screenshots EXCLUDE_FROM_ALL tools/screenshots.cpp)
target_link_libraries(screenshots PRIVATE offbeat_app)

# Times the numeric hot paths on made-up audio. Not installed.
add_executable(bench EXCLUDE_FROM_ALL tools/bench.cpp)
target_link_libraries(bench PRIVATE offbeat_analysis offbeat_player)
