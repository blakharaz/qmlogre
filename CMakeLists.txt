cmake_minimum_required(VERSION 3.16)
project(OgreQmlProto VERSION 2.0.0 LANGUAGES CXX)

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

# The Ogre install this build uses. The package config file bakes the path in, so a
# consumer of find_package(OgreQml) does not have to set PKG_CONFIG_PATH itself.
set(OGRE_PKGCONFIG_DIR "/usr/local/ogre/lib/pkgconfig")
# Record the directory that actually supplied OGRE.pc, so a consumer installed
# under a prefix found through PKG_CONFIG_PATH can find it again from the package
# config (the hard-coded default only covers the standard build image).
string(REPLACE ":" ";" _ogreqml_pkg_path "$ENV{PKG_CONFIG_PATH}")
find_file(_ogreqml_ogre_pc OGRE.pc HINTS ${_ogreqml_pkg_path} PATHS ${OGRE_PKGCONFIG_DIR} NO_DEFAULT_PATH)
if(_ogreqml_ogre_pc)
    get_filename_component(OGRE_PKGCONFIG_DIR "${_ogreqml_ogre_pc}" DIRECTORY)
endif()
set(ENV{PKG_CONFIG_PATH} "${OGRE_PKGCONFIG_DIR}:$ENV{PKG_CONFIG_PATH}")

find_package(PkgConfig REQUIRED)
# IMPORTED_TARGET so the dependency headers are used as SYSTEM includes
# (Ogre's own headers are not warning-clean).
pkg_check_modules(OGRE REQUIRED IMPORTED_TARGET OGRE>=14.5)
pkg_check_modules(OGRE_BITES REQUIRED IMPORTED_TARGET OGRE-Bites)
pkg_check_modules(OGRE_BITESQT REQUIRED IMPORTED_TARGET OGRE-BitesQt)
pkg_check_modules(OGRE_RTSS REQUIRED IMPORTED_TARGET OGRE-RTShaderSystem)
pkg_check_modules(OGRE_OVERLAY REQUIRED IMPORTED_TARGET OGRE-Overlay)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
# X11/Xext/xcb: XcbSyncAck answers the WM's _NET_WM_SYNC_REQUEST (see §14).
pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xext xcb)

find_package(Qt6 REQUIRED COMPONENTS Gui Core Quick QuickControls2 Qml OpenGL)
qt_standard_project_setup(REQUIRES 6.8)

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
set(OGREQML_VULKAN_DIRECT_ENABLED OFF)
if(OGREQML_VULKAN_DIRECT)
    pkg_check_modules(VULKAN IMPORTED_TARGET vulkan)
    find_path(OGRE_VULKAN_PLUGIN_INCLUDE_DIR
        NAMES OgreVulkanRenderSystem.h
        HINTS ${OGRE_INCLUDE_DIRS}
        PATHS /usr/local/ogre/include/OGRE /usr/include/OGRE
        PATH_SUFFIXES RenderSystems/Vulkan OGRE/RenderSystems/Vulkan)
    if(VULKAN_FOUND AND OGRE_VULKAN_PLUGIN_INCLUDE_DIR)
        set(OGREQML_VULKAN_DIRECT_ENABLED ON)
    else()
        message(STATUS "ogreqml: Ogre's Vulkan plugin headers or the Vulkan loader were not "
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
    ogreqml/src/XcbSyncAck.h
    ogreqml/src/XcbSyncAck.cpp
)

target_include_directories(ogreqml
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ogreqml/src
)

# The Qt targets are exportable (Qt exports them); the pkg-config ones only exist
# inside this build tree, so they are wrapped in BUILD_INTERFACE and re-attached by
# OgreQmlConfig.cmake for anyone using the installed package.
target_link_libraries(ogreqml PUBLIC
    $<BUILD_INTERFACE:PkgConfig::OGRE>
    $<BUILD_INTERFACE:PkgConfig::OGRE_BITES>
    $<BUILD_INTERFACE:PkgConfig::OGRE_BITESQT>
    # Bites' ApplicationContextBase.h includes OgreRTShaderSystem.h, so anyone
    # using the Bites host needs it too.
    $<BUILD_INTERFACE:PkgConfig::OGRE_RTSS>
    $<BUILD_INTERFACE:PkgConfig::OGRE_OVERLAY>
    $<BUILD_INTERFACE:PkgConfig::SDL2>
    $<BUILD_INTERFACE:PkgConfig::X11>
    Qt6::Gui
    Qt6::Core
    Qt6::Quick
    Qt6::Qml
    Qt6::OpenGL
)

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
# ---------------------------------------------------------------------------
option(OGREQML_BUILD_TESTS "Build the headless CTest unit tests" ON)
option(OGREQML_COVERAGE "Instrument the component and tests with gcov (CI coverage leg)" OFF)

if(OGREQML_COVERAGE AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    # PUBLIC: a static lib archives instrumented objects, and every consumer
    # link (the demo app, the tests) must therefore resolve the gcov runtime.
    target_compile_options(ogreqml PUBLIC --coverage)
    target_link_options(ogreqml PUBLIC --coverage)
endif()

if(OGREQML_SHARED)
    set_target_properties(ogreqml PROPERTIES
        # New ABI (HiDPI: changed public header layouts and the QmlOverlayHost/
        # QmlRenderTarget initialize() signatures gained logical-size parameters):
        # both the SONAME and the real file name change, so an old .so.1 alias
        # cannot be left pointing at a newer ELF (or vice versa) in the same
        # prefix.
        VERSION 2.0.0
        SOVERSION 2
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
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/OgreQml
)

# ---------------------------------------------------------------------------
# The prototype application: scene + QML UI, built on ogreqml.
# ---------------------------------------------------------------------------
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
    PkgConfig::OGRE_RTSS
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

# ---------------------------------------------------------------------------
# Headless smoke run (issue #4): the one thing the Qt-only suites in tests/ cannot
# cover - that the QML overlay pump really composites into an Ogre texture - asserted
# automatically by running the real binary on a virtual X server with Mesa software GL
# (llvmpipe). `--frames 60 --exit` ends the run at the frame budget and its exit status
# is the verdict: 0 only when the overlay produced at least one frame, 1 when the
# render loop drew and the overlay never did (PLAN.md §7c's silent breakage).
# `--no-media` because the CI toolchain installs no `Media/models` (measured from the
# toolchain release tarball - `ogrehead.mesh` is simply not there) and the overlay needs
# no Ogre media at all.
#
# Registered only when xvfb-run exists: without a virtual display the case would fail
# for the wrong reason, and on such a machine the GPU path is checked by hand through
# ./run.sh. CI installs xvfb in a dedicated smoke job (which also captures a
# screenshot artifact); the dev machine's ctest run does not include this case.
# ---------------------------------------------------------------------------
if(OGREQML_BUILD_TESTS)
    find_program(OGREQML_XVFB_RUN xvfb-run)
    if(OGREQML_XVFB_RUN)
        add_test(NAME smoke_overlay_gl
                 COMMAND ${OGREQML_XVFB_RUN} -a
                         $<TARGET_FILE:${PROJECT_NAME}>
                         --renderer=3+ --no-media --frames=60 --exit)
        # The GL combination run.sh exports: Ogre's GL3+ uses EGL, so Qt has to be
        # forced onto EGL too, over X11 (see run.sh and PLAN.md §12).
        # LIBGL_ALWAYS_SOFTWARE pins Mesa to llvmpipe: the case always runs on a
        # virtual display, and without it Mesa first tries the DRI3 path the
        # renderer's EGL support needs (measured in CI: every render-system plugin
        # load logs "MESA-EGL: warning: DRI3 error: Could not get DRI3 device").
        set_tests_properties(smoke_overlay_gl PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=xcb;EGL_PLATFORM=x11;QT_XCB_GL_INTEGRATION=xcb_egl;QT_ASSUME_STDERR_HAS_CONSOLE=1;LIBGL_ALWAYS_SOFTWARE=1"
            # Software GL draws this run in seconds; the ceiling only catches a run
            # that hangs (a config dialog waiting for input, a dead windowing host).
            TIMEOUT 180
            LABELS "smoke")
    else()
        message(STATUS "ogreqml: no xvfb-run found - the headless smoke case is not registered "
                       "(run ./run.sh to check the overlay on a real display)")
    endif()
endif()
