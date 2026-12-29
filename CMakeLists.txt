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
if(OGREQML_BUILD_TESTS AND OGREQML_BUILD_DEMO)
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
            # OGREQML_DIRECT=0: the demo takes the zero-copy request from that
            # environment variable too, so pin the readback path the case is
            # about (the verdict counts pumped frames, not the path).
            ENVIRONMENT "QT_QPA_PLATFORM=xcb;EGL_PLATFORM=x11;QT_XCB_GL_INTEGRATION=xcb_egl;QT_ASSUME_STDERR_HAS_CONSOLE=1;LIBGL_ALWAYS_SOFTWARE=1;OGREQML_DIRECT=0"
            # Software GL draws this run in seconds; the ceiling only catches a run
            # that hangs (a config dialog waiting for input, a dead windowing host).
            TIMEOUT 180
            LABELS "smoke")

        # The same verdict on the two Vulkan paths (readback = VulkanBackend.cpp,
        # --direct = VulkanDirectBackend.cpp). These runs are the only thing that
        # ever executes those translation units (measured with a gcov-instrumented
        # build on the dev machine; setup recorded in PLAN.md §18).
        # Runtime gate: xvfb-run says nothing about Vulkan drivers, and the
        # default local ctest run would turn a GL-only machine red at
        # vkCreateInstance ("Found no drivers!", PLAN.md §18). Register only when
        # an ICD manifest sits in a loader search location (Vulkan-Loader's
        # DriverLoaderInterface: the sysconf dir, each XDG_DATA_DIRS entry and
        # the per-user dir; the defaults cover what system packages like CI's
        # mesa-vulkan-drivers install). A manifest still does not prove the ICD
        # library loads, so the cases additionally SKIP (not fail) on the
        # loader's "Found no drivers!" output - the environment missing, not
        # the overlay failing; the smoke verdicts (exit 1 without a pumped
        # frame, crash codes) stay untouched. The extra "vulkan" label keeps
        # the cases out of the gating CI legs regardless: software Vulkan is
        # proven on runners only by the non-gating nightly track (PLAN.md §20),
        # and that build is not gcov-instrumented. OGREQML_DIRECT=0 on the
        # readback case pins the path: the demo honours that variable, so an
        # inherited OGREQML_DIRECT=1 would otherwise make this case run direct
        # (the --direct sibling's CLI flag outranks the environment).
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
        if(OGREQML_VULKAN_ICD_MANIFESTS)
            add_test(NAME smoke_overlay_vulkan
                     COMMAND ${OGREQML_XVFB_RUN} -a
                             $<TARGET_FILE:${PROJECT_NAME}>
                             --renderer=Vulkan --no-media --frames=60 --exit)
            set_tests_properties(smoke_overlay_vulkan PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=xcb;EGL_PLATFORM=x11;QT_XCB_GL_INTEGRATION=xcb_egl;QT_ASSUME_STDERR_HAS_CONSOLE=1;OGREQML_DIRECT=0"
                SKIP_REGULAR_EXPRESSION "Found no drivers"
                TIMEOUT 180
                LABELS "smoke;vulkan")
            if(OGREQML_VULKAN_DIRECT_ENABLED)
                add_test(NAME smoke_overlay_vulkan_direct
                         COMMAND ${OGREQML_XVFB_RUN} -a
                                 $<TARGET_FILE:${PROJECT_NAME}>
                                 --renderer=Vulkan --direct --no-media --frames=60 --exit)
                set_tests_properties(smoke_overlay_vulkan_direct PROPERTIES
                    ENVIRONMENT "QT_QPA_PLATFORM=xcb;EGL_PLATFORM=x11;QT_XCB_GL_INTEGRATION=xcb_egl;QT_ASSUME_STDERR_HAS_CONSOLE=1"
                    SKIP_REGULAR_EXPRESSION "Found no drivers"
                    TIMEOUT 180
                    LABELS "smoke;vulkan")
            endif()
        else()
            message(STATUS "ogreqml: no Vulkan ICD manifest in the loader's search dirs "
                           "(/etc, /usr/local/share, /usr/share and XDG_DATA_DIRS entries) - "
                           "the Vulkan smoke cases are not registered "
                           "(install a Vulkan driver, e.g. mesa-vulkan-drivers, to get them)")
        endif()
    else()
        message(STATUS "ogreqml: no xvfb-run found - the headless smoke case is not registered "
                       "(run ./run.sh to check the overlay on a real display)")
    endif()
endif()
