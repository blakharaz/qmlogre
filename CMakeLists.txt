cmake_minimum_required(VERSION 3.16)
project(OgreQmlProto VERSION 0.9.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The component builds static by default; the shared form is offered so a consumer
# can replace it without relinking (same headers, same package config). No visibility
# macros: the code exports everything, which is what an internal prototype library
# needs to keep the Ogre/Qt templates usable from both forms.
option(OGREQML_SHARED "Build the ogreqml component as a shared library" OFF)
if(OGREQML_SHARED)
    set(OGREQML_LINKAGE SHARED)
else()
    set(OGREQML_LINKAGE STATIC)
endif()

# The Ogre pkg-config install this build records for the fallback path (issue
# #68): the package config file bakes the path in, so a consumer that has to
# fall back to pkg-config does not have to set PKG_CONFIG_PATH itself.
set(OGRE_PKGCONFIG_DIR "/usr/local/ogre/lib/pkgconfig")
# Record the directory that actually supplied OGRE.pc, so a consumer installed
# under a prefix found through PKG_CONFIG_PATH can find it again from the package
# config (the hard-coded default only covers the standard build image).
string(REPLACE ":" ";" _ogreqml_pkg_path "$ENV{PKG_CONFIG_PATH}")
find_file(_ogreqml_ogre_pc OGRE.pc HINTS ${_ogreqml_pkg_path} PATHS ${OGRE_PKGCONFIG_DIR} NO_DEFAULT_PATH)
if(_ogreqml_ogre_pc)
    get_filename_component(OGRE_PKGCONFIG_DIR "${_ogreqml_ogre_pc}" DIRECTORY)
endif()

find_package(Qt6 REQUIRED COMPONENTS Gui GuiPrivate Core Quick QuickControls2 Qml OpenGL)
qt_standard_project_setup(REQUIRES 6.8)

# Dependencies resolve through CMake config packages first and fall back to
# pkg-config per dependency (issue #68); the same module ships in the installed
# package config.
include(cmake/OgreQmlDependencies.cmake)
ogreqml_resolve_dependencies(OGREQML_DEPS "${OGRE_PKGCONFIG_DIR}" "")
if(OGREQML_DEPS_MISSING)
    message(FATAL_ERROR "ogreqml: missing dependencies: ${OGREQML_DEPS_MISSING}")
endif()
# Record the Ogre CMake package directory (empty on the pkg-config path) for
# the installed package config. A stale cached OGRE_DIR must not be recorded
# when CMake package discovery was disabled and pkg-config supplied Ogre.
set(OGREQML_OGRE_CMAKE_DIR "")
if(OGREQML_DEPS_OGRE_MODE STREQUAL "cmake"
   AND OGREQML_DEPS_OGRE_CMAKE_DIR
   AND EXISTS "${OGREQML_DEPS_OGRE_CMAKE_DIR}/OGREConfig.cmake")
    set(OGREQML_OGRE_CMAKE_DIR "${OGREQML_DEPS_OGRE_CMAKE_DIR}")
endif()

# ---------------------------------------------------------------------------
# Zero-copy QML -> Ogre texture sharing (PLAN.md §7 stretch, Vulkan only, issue #31).
#
# It needs Ogre's Vulkan plugin headers: they are the only way to reach the
# VkInstance/VkDevice/VkImage Ogre owns (the engine has no import API). Those
# headers include <volk.h> and "vk_mem_alloc.h", which an Ogre install does not
# ship, so ogreqml/src/vulkan-shim provides the handful of names they need - no
# Ogre source tree, and no linking of a plugin Ogre dlopens itself. The Vulkan
# calls go through Qt's QVulkanDeviceFunctions table (Qt's headers define
# VK_NO_PROTOTYPES anyway), so libvulkan is needed for its headers only.
# ---------------------------------------------------------------------------
option(OGREQML_VULKAN_DIRECT "Build the zero-copy overlay path (Vulkan render system only)" ON)
# The 1.0 smoke matrix is mandatory in CI, where every dependency the runs need is
# installed. Locally the default (OFF) keeps a machine without xvfb-run or a Vulkan
# driver able to configure; CI sets this ON so a missing dependency fails configure
# instead of silently shrinking the matrix (PLAN.md §23).
option(OGREQML_REQUIRE_SMOKE_MATRIX
       "Fail configure when a mandatory renderer/host smoke dependency is unavailable" OFF)
set(OGREQML_VULKAN_DIRECT_ENABLED OFF)
if(OGREQML_VULKAN_DIRECT)
    # Optional dependency: pkg-config (when available) or CMake's FindVulkan
    # supply the Vulkan headers only; no libvulkan link. FindVulkan sets
    # Vulkan_INCLUDE_DIRS whenever the headers exist, even when it does not
    # find a loader library for the target platform (cross-compiling Windows).
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(VULKAN IMPORTED_TARGET vulkan)
    endif()
    find_package(Vulkan QUIET)
    if(Vulkan_INCLUDE_DIRS AND NOT VULKAN_INCLUDE_DIRS)
        set(VULKAN_INCLUDE_DIRS "${Vulkan_INCLUDE_DIRS}")
    endif()
    # The plugin header search stays confined to the selected Ogre's include
    # root (reported by the resolver on both dependency paths). Searching the
    # default paths or fixed install dirs could compile the direct backend
    # against a *different* Ogre installation's layouts (measured: a selected
    # Ogre without the plugin headers resolved them through the fixed paths).
    find_path(OGRE_VULKAN_PLUGIN_INCLUDE_DIR
        NAMES OgreVulkanRenderSystem.h
        HINTS ${OGREQML_DEPS_OGRE_INCLUDE_DIRS}
        PATH_SUFFIXES RenderSystems/Vulkan OGRE/RenderSystems/Vulkan
        NO_DEFAULT_PATH)
    if(VULKAN_INCLUDE_DIRS AND OGRE_VULKAN_PLUGIN_INCLUDE_DIR)
        set(OGREQML_VULKAN_DIRECT_ENABLED ON)
    else()
        message(STATUS "ogreqml: Ogre's Vulkan plugin headers or the Vulkan headers were not "
                       "found - building without the direct (zero-copy) overlay path")
    endif()
endif()

# ---------------------------------------------------------------------------
# ogreqml: the reusable part (PLAN.md §13) - QML overlay render target, the
# OverlayBackend seam (the public extension point) and the Bites host that wires
# them into a render loop. The demo application below is its consumer.
# ---------------------------------------------------------------------------
add_library(ogreqml ${OGREQML_LINKAGE}
    ogreqml/include/OverlayBackend.h
    ogreqml/include/QmlOverlayApplication.h
    ogreqml/include/QmlOverlayHost.h
    ogreqml/include/QmlOverlayPanel.h
    ogreqml/include/QmlPanelOverlayElement.h
    ogreqml/include/QmlRenderTarget.h
    ogreqml/src/QmlOverlayApplication.cpp
    ogreqml/src/QmlOverlayHost.cpp
    ogreqml/src/QmlOverlayPanel.cpp
    ogreqml/src/QmlPanelMaterial.cpp
    ogreqml/src/QmlPanelOverlayElement.cpp
    ogreqml/src/QmlRenderTarget.cpp
    ogreqml/src/OverlayBackend.cpp
    ogreqml/src/QtGlBackend.h
    ogreqml/src/QtGlBackend.cpp
    ogreqml/src/ThreadedFrameSlots.h
    ogreqml/src/ThreadedGlBackend.h
    ogreqml/src/ThreadedGlBackend.cpp
    ogreqml/src/GlBackend.h
    ogreqml/src/GlBackend.cpp
    ogreqml/src/Gl3PlusBackend.cpp
    ogreqml/src/GlLegacyBackend.cpp
    ogreqml/src/GlIntegration.cpp
    ogreqml/src/InputTranslation.h
    ogreqml/src/InputOwnership.h
    ogreqml/src/DirectHandover.h
    ogreqml/src/OverlayScaling.h
    ogreqml/src/RendererSelection.h
    ogreqml/src/VulkanBackend.h
    ogreqml/src/VulkanBackend.cpp
)

# X11/Xext/xcb: XcbSyncAck answers the WM's _NET_WM_SYNC_REQUEST (PLAN.md §14).
# Only X11 platforms compile it; on other platforms the host's
# installXcbSyncAck() is a no-op (OGREQML_HAS_X11, issue #68).
if(UNIX AND NOT APPLE)
    target_sources(ogreqml PRIVATE
        ogreqml/src/XcbSyncAck.h
        ogreqml/src/XcbSyncAck.cpp
    )
    target_compile_definitions(ogreqml PRIVATE OGREQML_HAS_X11=1)
endif()

target_include_directories(ogreqml
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/src
)

# The Qt targets are exportable (Qt exports them); the Ogre/SDL2/X11 targets
# only exist inside this build tree (CMake package imports or pkg-config), so
# they are wrapped in BUILD_INTERFACE and re-attached by OgreQmlConfig.cmake for
# anyone using the installed package (which resolves them the same way).
foreach(_ogreqml_dep_target IN LISTS
        OGREQML_DEPS_OGRE_TARGETS OGREQML_DEPS_SDL2_TARGETS OGREQML_DEPS_X11_TARGETS)
    target_link_libraries(ogreqml PUBLIC $<BUILD_INTERFACE:${_ogreqml_dep_target}>)
endforeach()
target_link_libraries(ogreqml PUBLIC
    Qt6::Gui
    Qt6::Core
    Qt6::Quick
    Qt6::Qml
    Qt6::OpenGL
)
# QRhi's GL init params (rhi/qrhi.h) live in Qt's private Gui include dir.
# Build-only: the installed library does not expose QRhi in its headers and
# consumers do not need the private module.
target_link_libraries(ogreqml PRIVATE $<BUILD_INTERFACE:Qt6::GuiPrivate>)

# C++20 is also a *usage* requirement: the public headers use C++20 library features
# (std::map::contains in QmlOverlayApplication.h - every alternative there trips
# Sonar's S6171). PUBLIC is cheap for consumers - contains predates GCC 13/Clang 15
# by years, it only needs the -std=c++20 flag; the newer-toolchain part (std::format)
# stays confined to the library build. The top-level CMAKE_CXX_STANDARD covers the
# demo; this carries the requirement on the target, so both source builds and the
# installed package (CMake exports PUBLIC features) fail configure-time, not inside
# a template, on a pre-c++20 consumer.
target_compile_features(ogreqml PUBLIC cxx_std_20)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(ogreqml PRIVATE -Wall -Wextra)
endif()

# The direct backend is the one translation unit that knows Ogre's Vulkan plugin
# exists, so the plugin's include dir (and the two shims it needs) stay PRIVATE.
if(OGREQML_VULKAN_DIRECT_ENABLED)
    target_sources(ogreqml PRIVATE
        ogreqml/src/VulkanDirectBackend.h
        ogreqml/src/VulkanDirectBackend.cpp
        ogreqml/src/vulkan-shim/volk.h
        ogreqml/src/vulkan-shim/vk_mem_alloc.h
    )
    target_include_directories(ogreqml SYSTEM PRIVATE
        ${OGRE_VULKAN_PLUGIN_INCLUDE_DIR}
        ${VULKAN_INCLUDE_DIRS}
    )
    target_include_directories(ogreqml PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/src/vulkan-shim
    )
    target_compile_definitions(ogreqml PRIVATE OGREQML_HAS_VULKAN_DIRECT=1)
endif()

# ---------------------------------------------------------------------------
# Headless unit tests (issue #3): GPU-independent logic only, run by ctest in
# every CI build leg; the CI sonar leg configures with OGREQML_COVERAGE=ON and
# turns the ctest run into Sonar's coverage XML via gcovr.
# The demo is the Linux prototype consumer; turning it off builds just the
# component (the mingw compile-only job, issue #68, which cannot configure the
# Linux demo/X11 surface or run cross-built Qt deployment tools).
option(OGREQML_BUILD_DEMO "Build the prototype demo application" ON)
option(OGREQML_BUILD_TESTS "Build the headless CTest unit tests" ON)
option(OGREQML_COVERAGE "Instrument the component and tests with gcov (CI coverage leg)" OFF)
option(OGREQML_SANITIZE "Instrument the component, demo and tests with ASan + UBSan (issue #100)" OFF)
option(OGREQML_THREAD_SANITIZE "Instrument the component, demo and tests with ThreadSanitizer (issue #101)" OFF)

if(OGREQML_SANITIZE AND OGREQML_THREAD_SANITIZE)
    message(FATAL_ERROR "ogreqml: OGREQML_SANITIZE (ASan/UBSan) and OGREQML_THREAD_SANITIZE (TSan) are separate builds and cannot be combined")
endif()

if(OGREQML_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # PUBLIC: a static lib archives instrumented objects, and every consumer
    # link (the demo app, the tests) must therefore resolve the gcov runtime.
    target_compile_options(ogreqml PUBLIC --coverage)
    target_link_options(ogreqml PUBLIC --coverage)
endif()

if(OGREQML_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # One ASan/LSan/UBSan configuration (issue #100): leak detection and UB
    # failures are fatal via ASAN_OPTIONS/UBSAN_OPTIONS at run time. PUBLIC so
    # the demo and every consumer link the sanitizer runtimes; the headless
    # tests do not link ogreqml and get the same flags in tests/CMakeLists.txt.
    # ThreadSanitizer is a separate build (issue #101) and is never combined
    # with this flag set.
    target_compile_options(ogreqml PUBLIC
        -fsanitize=address,undefined
        -fno-omit-frame-pointer
        -g)
    target_link_options(ogreqml PUBLIC -fsanitize=address,undefined)

    # UBSan's vptr check references typeinfo for Ogre's Vulkan classes; the
    # plugin is dlopened (never linked by design) and does not export those
    # symbols. Keep ASan and the rest of UBSan on this TU and disable only vptr
    # so the instrumented link resolves (measured: unresolved typeinfo for
    # Ogre::VulkanRenderSystem and Ogre::VulkanTextureGpu otherwise, issue #100).
    if(OGREQML_VULKAN_DIRECT_ENABLED)
        set_source_files_properties(ogreqml/src/VulkanDirectBackend.cpp PROPERTIES
            COMPILE_OPTIONS "-fno-sanitize=vptr")
    endif()
endif()

if(OGREQML_THREAD_SANITIZE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # One ThreadSanitizer configuration (issue #101): the slot handover runs
    # producer and consumer on separate threads, and TSan findings are fatal via
    # TSAN_OPTIONS=halt_on_error=1 at run time. PUBLIC so the demo and every
    # consumer link the TSan runtime; the headless tests do not link ogreqml and
    # get the same flags in tests/CMakeLists.txt. Never combined with ASan/UBSan
    # (the option check above rejects that).
    target_compile_options(ogreqml PUBLIC
        -fsanitize=thread
        -fno-omit-frame-pointer
        -g)
    target_link_options(ogreqml PUBLIC -fsanitize=thread)
endif()

if(OGREQML_SHARED)
    set_target_properties(ogreqml PROPERTIES
        # Pre-1.0: breaking changes increase the patch number (0.9.1, 0.9.2, ...);
        # SOVERSION stays at the major (0) and the full version is in the real
        # file name.
        VERSION ${PROJECT_VERSION}
        SOVERSION 0
    )
endif()

if(OGREQML_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Installing the component as a package: find_package(OgreQml) +
# target_link_libraries(app PRIVATE OgreQml::ogreqml).
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS ogreqml EXPORT ogreqmlTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/ogreqml
)
install(DIRECTORY ogreqml/include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/ogreqml
    FILES_MATCHING PATTERN "*.h"
)
install(EXPORT ogreqmlTargets
    FILE OgreQmlTargets.cmake
    NAMESPACE OgreQml::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OgreQml
)
configure_package_config_file(cmake/OgreQmlConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/OgreQmlConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OgreQml
)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/OgreQmlConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/OgreQmlConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/OgreQmlConfigVersion.cmake
    cmake/OgreQmlDependencies.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OgreQml
)

# ---------------------------------------------------------------------------
# The prototype application: scene + QML UI, built on ogreqml.
# ---------------------------------------------------------------------------
if(OGREQML_BUILD_DEMO)
qt_add_executable(${PROJECT_NAME}
    demo/main.cpp
    demo/OgreApp.h
    demo/OgreApp.cpp
    demo/SceneControls.h
    demo/SceneControls.cpp
    demo/FpsCounters.h
    demo/FpsCounters.cpp
    demo/LoopControls.h
    demo/LoopControls.cpp
    demo/InputModeControls.h
    demo/InputModeControls.cpp
    demo/HostPointer.h
    demo/HostPointer.cpp
    demo/SceneClickInput.h
    demo/SceneClickInput.cpp
    demo/SceneFireInput.h
    demo/SceneFireInput.cpp
    demo/SceneInputRules.h
    demo/SceneLookInput.h
    demo/SceneLookInput.cpp
    demo/CameraMoveInput.h
    demo/CameraMoveInput.cpp
    demo/SmokeRules.h
    demo/HeavyScene.h
    demo/HeavyScene.cpp
    demo/overlay.qml
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ogreqml
    ${OGREQML_DEPS_OGRE_TARGETS}
    Qt6::QuickControls2
)

# The demo's HiDPI input conversion reuses the component's tested seam (it links
# the component from this tree, not the installed package, so the component-
# internal header directory is available to it - tests/CMakeLists.txt does the
# same for the headless suites).
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/src)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra)
endif()

qt_add_resources(${PROJECT_NAME} "qml_overlay"
    PREFIX "/"
    BASE demo
    FILES demo/overlay.qml
)
endif() # OGREQML_BUILD_DEMO

# ---------------------------------------------------------------------------
# Headless smoke matrix (issue #4, mandatory 1.0 gate issue #99): the one thing
# the Qt-only suites in tests/ cannot cover - that the QML overlay pump really
# composites into an Ogre texture - asserted automatically by running the real
# binary on a virtual X server with Mesa software GL (llvmpipe) and software
# Vulkan where the renderer needs it. `--frames 60 --exit` ends the run at the
# frame budget and its exit status is the verdict: 0 only when the overlay
# produced at least one frame, 1 when the render loop drew and the overlay never
# did (PLAN.md §7c's silent breakage). `--no-media` because the CI toolchain
# installs no `Media/models` (measured from the toolchain release tarball -
# `ogrehead.mesh` is simply not there) and the overlay needs no Ogre media.
#
# Every renderer/host combination the 1.0 support matrix declares required is a
# separate CTest case: GL3Plus, legacy GL, Vulkan readback and Vulkan --direct,
# each with the Qt xcb and SDL hosts (8 cases). Each case's PASS regex pins the
# renderer, the window host and the overlay path from the run's own log, so a
# wrong host, a silent renderer fallback or a --direct fallback to readback
# fails the case even if the process exits 0. CTest ignores the exit status once
# the PASS regex matches, so each case also runs through
# scripts/smoke-wrapper.sh, which prints the command and appends
# "smoke-wrapper: exit status N"; a second FAIL regex fails the case on any
# nonzero N (the demo prints its verdict marker before teardown, so an
# exit-time sanitizer report or a teardown crash would otherwise pass). There is
# intentionally no SKIP_REGULAR_EXPRESSION: a case whose dependency is present
# at configure time but cannot run fails instead of counting as skipped coverage.
#
# Registered when xvfb-run exists; the Vulkan cases add the ICD-manifest check
# (Vulkan-Loader's DriverLoaderInterface: sysconf dir, each XDG_DATA_DIRS entry
# and the per-user dir, plus /usr/local/share - covering what packages like CI's
# mesa-vulkan-drivers install). A machine without xvfb-run or a Vulkan driver
# keeps configuring locally (run ./run.sh by hand there); CI sets
# OGREQML_REQUIRE_SMOKE_MATRIX=ON so a missing dependency fails configure and
# cannot silently shrink the release gate.
# ---------------------------------------------------------------------------
if(OGREQML_REQUIRE_SMOKE_MATRIX AND NOT (OGREQML_BUILD_TESTS AND OGREQML_BUILD_DEMO))
    message(FATAL_ERROR "ogreqml: OGREQML_REQUIRE_SMOKE_MATRIX=ON requires "
                        "OGREQML_BUILD_TESTS=ON and OGREQML_BUILD_DEMO=ON")
endif()
if(OGREQML_BUILD_TESTS AND OGREQML_BUILD_DEMO)
    find_program(OGREQML_XVFB_RUN xvfb-run)

    set(OGREQML_VULKAN_ICD_DIRS /etc/vulkan/icd.d /usr/local/share/vulkan/icd.d
                                /usr/share/vulkan/icd.d)
    string(REPLACE ":" ";" _ogreqml_xdg_data_dirs "$ENV{XDG_DATA_DIRS}")
    foreach(_ogreqml_xdg_dir IN LISTS _ogreqml_xdg_data_dirs)
        if(_ogreqml_xdg_dir)
            list(APPEND OGREQML_VULKAN_ICD_DIRS "${_ogreqml_xdg_dir}/vulkan/icd.d")
        endif()
    endforeach()
    if(DEFINED ENV{HOME})
        list(APPEND OGREQML_VULKAN_ICD_DIRS "$ENV{HOME}/.local/share/vulkan/icd.d")
    endif()
    set(OGREQML_VULKAN_ICD_MANIFESTS "")
    foreach(_ogreqml_icd_dir IN LISTS OGREQML_VULKAN_ICD_DIRS)
        file(GLOB _ogreqml_icd_manifests "${_ogreqml_icd_dir}/*.json")
        list(APPEND OGREQML_VULKAN_ICD_MANIFESTS ${_ogreqml_icd_manifests})
    endforeach()

    if(OGREQML_REQUIRE_SMOKE_MATRIX)
        set(_ogreqml_missing_smoke_deps "")
        if(NOT OGREQML_XVFB_RUN)
            list(APPEND _ogreqml_missing_smoke_deps "xvfb-run was not found")
        endif()
        if(NOT OGREQML_VULKAN_ICD_MANIFESTS)
            list(APPEND _ogreqml_missing_smoke_deps
                 "no Vulkan ICD manifest was found (install a Vulkan driver, e.g. mesa-vulkan-drivers)")
        endif()
        if(NOT OGREQML_VULKAN_DIRECT_ENABLED)
            list(APPEND _ogreqml_missing_smoke_deps "OGREQML_VULKAN_DIRECT is disabled or the Vulkan headers were not found")
        endif()
        if(_ogreqml_missing_smoke_deps)
            list(JOIN _ogreqml_missing_smoke_deps "; " _ogreqml_missing_smoke_text)
            message(FATAL_ERROR "ogreqml: OGREQML_REQUIRE_SMOKE_MATRIX=ON but the mandatory "
                                "renderer/host smoke matrix cannot run: ${_ogreqml_missing_smoke_text}")
        endif()
    endif()

    if(OGREQML_XVFB_RUN)
        # The environment run.sh exports for the GL/EGL pairing (Ogre's GL3+ uses
        # EGL on top of an X11 window, so Qt is forced onto EGL too - PLAN.md §12),
        # plus SDL's X11 driver and Mesa's software GL pin (without it Mesa first
        # tries the DRI3 path the renderer's EGL support needs; measured in CI:
        # every render-system plugin load logs "MESA-EGL: warning: DRI3 error:
        # Could not get DRI3 device"). OGREQML_DIRECT=0 pins the readback cases:
        # the demo honours that variable too, so an inherited OGREQML_DIRECT=1
        # would otherwise make the readback case run direct (the --direct flag of
        # the direct cases outranks the environment).
        set(OGREQML_SMOKE_ENV "QT_QPA_PLATFORM=xcb;EGL_PLATFORM=x11;QT_XCB_GL_INTEGRATION=xcb_egl;SDL_VIDEODRIVER=x11;QT_ASSUME_STDERR_HAS_CONSOLE=1;LIBGL_ALWAYS_SOFTWARE=1;OGREQML_DIRECT=0")

        function(ogreqml_add_smoke_case name renderer host overlay_path expected_renderer labels)
            if(host STREQUAL "sdl")
                set(host_label "SDL")
            else()
                set(host_label "Qt")
            endif()
            set(_smoke_args "--renderer=${renderer}" "--windowing=${host}")
            if(overlay_path STREQUAL "direct")
                list(APPEND _smoke_args "--direct")
            endif()
            add_test(NAME ${name}
                     COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/scripts/smoke-wrapper.sh
                             ${OGREQML_XVFB_RUN} -a
                             $<TARGET_FILE:${PROJECT_NAME}>
                             ${_smoke_args}
                             --no-media --frames=60 --exit)
            # One regex covers the whole expected run: CTest's PASS regex matches
            # across output lines, and requiring all three markers keeps the
            # expected renderer, host and overlay path from slipping silently.
            #
            # CTest ignores the process exit status once the PASS regex matches
            # (measured with CMake 4.5.2: matching output + exit 1 => Passed),
            # and the demo prints "Smoke run PASSED" before teardown - so a
            # nonzero exit after the marker (a sanitizer leak report at process
            # exit, a teardown crash, an xvfb-run failure) must not pass. The
            # wrapper prints the command, lets all output through and appends
            # "smoke-wrapper: exit status N"; the second FAIL regex turns any
            # nonzero N into a failure (decimal statuses have no leading zero,
            # so [1-9] catches every nonzero value). See scripts/smoke-wrapper.sh.
            set_tests_properties(${name} PROPERTIES
                ENVIRONMENT "${OGREQML_SMOKE_ENV}"
                PASS_REGULAR_EXPRESSION "Using render system ${expected_renderer} with ${host_label} windowing.*Overlay path: ${overlay_path}.*Smoke run PASSED"
                FAIL_REGULAR_EXPRESSION "failed to initialize the QML overlay;smoke-wrapper: exit status [1-9]"
                # Software GL draws this run in seconds; the ceiling only catches a
                # run that hangs (a config dialog waiting for input, a dead host).
                TIMEOUT 180
                LABELS "${labels}")
        endfunction()

        # The 1.0 support matrix (issue #99): all eight renderer/host combinations.
        ogreqml_add_smoke_case(smoke_overlay_gl3plus_qt
                               "3+" qt readback "OpenGL 3\\+ Rendering Subsystem" "smoke")
        ogreqml_add_smoke_case(smoke_overlay_gl3plus_sdl
                               "3+" sdl readback "OpenGL 3\\+ Rendering Subsystem" "smoke")
        ogreqml_add_smoke_case(smoke_overlay_legacy_gl_qt
                               "OpenGL Rendering Subsystem" qt readback
                               "OpenGL Rendering Subsystem" "smoke")
        ogreqml_add_smoke_case(smoke_overlay_legacy_gl_sdl
                               "OpenGL Rendering Subsystem" sdl readback
                               "OpenGL Rendering Subsystem" "smoke")

        if(OGREQML_VULKAN_ICD_MANIFESTS)
            ogreqml_add_smoke_case(smoke_overlay_vulkan_readback_qt
                                   "Vulkan" qt readback "Vulkan Rendering Subsystem"
                                   "smoke;vulkan")
            ogreqml_add_smoke_case(smoke_overlay_vulkan_readback_sdl
                                   "Vulkan" sdl readback "Vulkan Rendering Subsystem"
                                   "smoke;vulkan")
            if(OGREQML_VULKAN_DIRECT_ENABLED)
                ogreqml_add_smoke_case(smoke_overlay_vulkan_direct_qt
                                       "Vulkan" qt direct "Vulkan Rendering Subsystem"
                                       "smoke;vulkan")
                ogreqml_add_smoke_case(smoke_overlay_vulkan_direct_sdl
                                       "Vulkan" sdl direct "Vulkan Rendering Subsystem"
                                       "smoke;vulkan")
            elseif(NOT OGREQML_REQUIRE_SMOKE_MATRIX)
                message(STATUS "ogreqml: OGREQML_VULKAN_DIRECT is disabled - the Vulkan direct "
                               "smoke cases are not registered")
            endif()
        elseif(NOT OGREQML_REQUIRE_SMOKE_MATRIX)
            message(STATUS "ogreqml: no Vulkan ICD manifest in the loader's search dirs "
                           "(/etc, /usr/local/share, /usr/share and XDG_DATA_DIRS entries) - "
                           "the Vulkan smoke cases are not registered "
                           "(install a Vulkan driver, e.g. mesa-vulkan-drivers, to get them)")
        endif()
    elseif(NOT OGREQML_REQUIRE_SMOKE_MATRIX)
        message(STATUS "ogreqml: no xvfb-run found - the headless smoke matrix is not registered "
                       "(run ./run.sh to check the overlay on a real display)")
    endif()
endif()
