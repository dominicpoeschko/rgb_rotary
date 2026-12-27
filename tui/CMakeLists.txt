cmake_minimum_required(VERSION 3.28)

# The remote control for the ring: a host program, built on its own (`just tui`), not part of the firmware build. It
# talks Protocol.hpp to the socket uc_log_printer opens for the firmware's "control" duplex channel. Its screen is RTXUI
# (HTML templates and CSS).
#
# rgb_rotary_fake is the ring for testing it without one: Protocol.hpp behind a unix socket. The end-to-end test
# (e2e_test.sh) runs rgb_rotary_tui --dump against it, and --render (the screen headless, driven by keys and clicks).
#
# cmake -S tui -B build_tui -G Ninja && cmake --build build_tui && ctest --test-dir build_tui --output-on-failure
project(rgb_rotary_tui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# No build type is CI's build (.github/workflows/ci.yml): Release with its asserts, -O3 without NDEBUG.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        Release
        CACHE STRING "" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE
        -O3
        CACHE STRING "" FORCE)
endif()

include(FetchContent)

# aglio: the sibling checkout if it is there, as for the firmware; its own CMake brings glaze.
set(AGLIO_USE_ENCHANTUM OFF)
if(NOT AGLIO_ROOT)
    set(AGLIO_ROOT ${CMAKE_CURRENT_LIST_DIR}/../../aglio)
endif()
if(EXISTS ${AGLIO_ROOT}/CMakeLists.txt)
    add_subdirectory(${AGLIO_ROOT} ${CMAKE_BINARY_DIR}/aglio)
else()
    FetchContent_Declare(
        aglio
        GIT_REPOSITORY https://github.com/dominicpoeschko/aglio.git
        GIT_TAG master)
    FetchContent_MakeAvailable(aglio)
endif()

# RTXUI v0.1.5 (the uc_log printer's window and the other tuis have the same pin), always fetched into this tree's own
# _deps: never another tree's copy.
FetchContent_Declare(
    rtxui
    GIT_REPOSITORY https://github.com/ArthurSonzogni/RTXUI
    GIT_TAG v0.1.5)
FetchContent_MakeAvailable(rtxui)
# RTXUI's own sources, not ours (v0.1.5 has one library target, `rtxui`): no warnings, and optimised in any build type
# (built at -O0 it draws a frame ten times slower).
target_compile_options(rtxui PRIVATE -w $<$<NOT:$<CONFIG:Release,RelWithDebInfo,MinSizeRel>>:-O2>)

add_executable(rgb_rotary_tui main.cpp)
target_include_directories(rgb_rotary_tui PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../src)
target_link_libraries(rgb_rotary_tui PRIVATE aglio::aglio rtxui)
# Where `just log` puts the printer's unix sockets: the tui looks there for duplex.0.sock when not told otherwise.
target_compile_definitions(rgb_rotary_tui PRIVATE TUI_RTT_LOG_DIR="${CMAKE_CURRENT_LIST_DIR}/../build/rtt_log")
target_compile_options(rgb_rotary_tui PRIVATE -Wall -Wextra)

add_executable(rgb_rotary_fake fake_ring.cpp)
target_include_directories(rgb_rotary_fake PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../src)
target_link_libraries(rgb_rotary_fake PRIVATE aglio::aglio)
target_compile_options(rgb_rotary_fake PRIVATE -Wall -Wextra)

enable_testing()
add_test(NAME tui_e2e COMMAND ${CMAKE_CURRENT_LIST_DIR}/e2e_test.sh $<TARGET_FILE:rgb_rotary_fake>
                              $<TARGET_FILE:rgb_rotary_tui> ${CMAKE_CURRENT_BINARY_DIR}/e2e)
set_tests_properties(tui_e2e PROPERTIES TIMEOUT 120)
