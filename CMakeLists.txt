cmake_minimum_required(VERSION 3.19)
project(hyprland-vdm
    VERSION 0.11.0
    DESCRIPTION "Virtual Desktop Manager for Hyprland"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Optional clang-tidy static analysis.
# Enable with: cmake -B build -DENABLE_CLANG_TIDY=ON
option(ENABLE_CLANG_TIDY "Run clang-tidy on project sources during build" OFF)
if (ENABLE_CLANG_TIDY)
    find_program(CLANG_TIDY_EXE NAMES clang-tidy REQUIRED
        DOC "Path to clang-tidy executable")
    message(STATUS "clang-tidy enabled: ${CLANG_TIDY_EXE}")
    # --header-filter restricts diagnostics to our own headers only;
    # Hyprland/system headers are marked SYSTEM and are already suppressed by
    # clang-tidy, but the filter makes that boundary explicit.
    set(CLANG_TIDY_CMD
        "${CLANG_TIDY_EXE}"
        "--header-filter=${CMAKE_SOURCE_DIR}/include/.*"
    )
endif()

# The plugin needs Hyprland's headers; the pure core and its unit tests do not. With
# -DVDM_BUILD_PLUGIN=OFF only those are built (CI where Hyprland is another version).
option(VDM_BUILD_PLUGIN "Build the Hyprland plugin (needs Hyprland's development headers)" ON)

find_package(PkgConfig REQUIRED)
if (VDM_BUILD_PLUGIN)
    pkg_check_modules(HYPRLAND REQUIRED hyprland)
    pkg_check_modules(HYPRUTILS REQUIRED hyprutils)
    pkg_check_modules(DRM REQUIRED libdrm)
endif()
# Same Lua as Hyprland (0.57 links liblua 5.5): the plugin's functions run in its state.
pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua5.5)

# Find nlohmann/json
find_package(nlohmann_json 3.11.0 REQUIRED)

# Pure logic (model, workspace id scheme, settings and their Lua readers): no
# Hyprland headers, so it can be unit-tested on its own. Linked into the plugin, hence position independent.
add_library(vdm_core STATIC
    src/core/DesktopsConfig.cpp
    src/core/DesktopModel.cpp
    src/core/Geometry.cpp
    src/core/Commands.cpp
    src/core/MonitorConfig.cpp
    src/core/Identity.cpp
    src/core/Selection.cpp
    src/core/Swipe.cpp
    src/core/AppRules.cpp
    src/core/Homes.cpp
    src/core/Session.cpp
    src/core/Places.cpp
    src/core/Capture.cpp
    src/core/DesktopProperties.cpp
    src/core/Scratchpads.cpp
    src/core/Sticky.cpp
    src/config/LuaReader.cpp
)
target_include_directories(vdm_core PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(vdm_core PUBLIC nlohmann_json::nlohmann_json PkgConfig::LUA)
set_target_properties(vdm_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_options(vdm_core PRIVATE -Wall -Wextra -g)
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(vdm_core PRIVATE -fno-gnu-unique)
endif()

if (VDM_BUILD_PLUGIN)
    # Plugin source files
    add_library(${PROJECT_NAME} MODULE
        src/main.cpp
        src/hypr/HyprlandUtils.cpp
        src/log/LoggerFacade.cpp
        src/manager/VirtualDesktopManager.cpp
        src/manager/Session.cpp
        src/manager/Scratchpads.cpp
        src/manager/Sticky.cpp
        src/ipc/Commands.cpp
        src/ipc/Events.cpp
        src/ipc/Queries.cpp
        src/ipc/Notices.cpp
        src/config/LuaApi.cpp
    )
    target_link_libraries(${PROJECT_NAME} PRIVATE vdm_core)

    # A plugin is a MODULE: undefined symbols are allowed (Hyprland provides its own at load
    # time), so a missing definition of ours would only show up as a failed dlopen inside
    # Hyprland. Fail the build instead.
    add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND sh -c "if nm -C --undefined-only \"$<TARGET_FILE:${PROJECT_NAME}>\" | grep -E ' (VDM|AppLog)::'; then echo 'undefined plugin symbols (see above)' >&2; exit 1; fi"
        VERBATIM
    )

    # Wire up clang-tidy if enabled (set on target, not globally, to avoid
    # running it on FetchContent or other auto-generated targets).
    if (ENABLE_CLANG_TIDY)
        set_target_properties(${PROJECT_NAME} vdm_core PROPERTIES
            CXX_CLANG_TIDY "${CLANG_TIDY_CMD}"
        )
    endif()

    # Compiler flags
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall
        -Wextra
        -g
    )

    # GCC emits inline variables and function-local statics (our singletons) as
    # STB_GNU_UNIQUE symbols, which make dlclose() a no-op: `hyprctl plugin unload`
    # would leave the old code and state mapped, and a reload would reuse them.
    # Hyprland's plugin docs require this flag for GCC builds.
    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(${PROJECT_NAME} PRIVATE -fno-gnu-unique)
    endif()

    # Include directories (our own headers)
    target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
    )

    # System include directories (suppress warnings from external headers)
    target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE
        ${HYPRLAND_INCLUDE_DIRS}
        ${HYPRUTILS_INCLUDE_DIRS}
        ${DRM_INCLUDE_DIRS}
        /usr/include/hyprland/protocols
        /usr/include/hyprland/wlroots
        /usr/include/pixman-1
    )

    # Link options
    target_link_libraries(${PROJECT_NAME} PRIVATE
        ${HYPRLAND_LIBRARIES}
        ${HYPRUTILS_LINK_LIBRARIES}
    )
endif()

# Unit tests for the pure logic (needs GoogleTest). Run with `ctest` or `just unit`.
option(VDM_BUILD_TESTS "Build the unit tests" ON)
if (VDM_BUILD_TESTS)
    find_package(GTest)
    if (GTest_FOUND)
        enable_testing()
        include(GoogleTest)
        add_executable(vdm_unit_tests
            tests/unit/WorkspaceSchemeTest.cpp
            tests/unit/LuaReaderTest.cpp
            tests/unit/DesktopModelTest.cpp
            tests/unit/GeometryTest.cpp
            tests/unit/CommandsTest.cpp
            tests/unit/MonitorConfigTest.cpp
            tests/unit/IdentityTest.cpp
            tests/unit/SelectionTest.cpp
            tests/unit/SwipeTest.cpp
            tests/unit/AppRulesTest.cpp
            tests/unit/HomesTest.cpp
            tests/unit/SessionTest.cpp
            tests/unit/PlacesTest.cpp
            tests/unit/CaptureTest.cpp
            tests/unit/DesktopPropertiesTest.cpp
            tests/unit/ScratchpadsTest.cpp
            tests/unit/StickyTest.cpp
        )
        target_link_libraries(vdm_unit_tests PRIVATE vdm_core GTest::gtest_main)
        target_compile_definitions(vdm_unit_tests PRIVATE
            VDM_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
        target_compile_options(vdm_unit_tests PRIVATE -Wall -Wextra)
        gtest_discover_tests(vdm_unit_tests)
    else()
        message(STATUS "GoogleTest not found: unit tests disabled")
    endif()
endif()

# Installation: by default where `just install` puts it, for one user; a package sets
# -DVDM_INSTALL_DIR=/usr/lib/hyprland-vdm.
set(VDM_INSTALL_DIR "$ENV{HOME}/.config/hypr/plugins" CACHE PATH "Where the plugin is installed")
if (VDM_BUILD_PLUGIN)
    install(TARGETS ${PROJECT_NAME}
        LIBRARY DESTINATION ${VDM_INSTALL_DIR}
    )
endif()
