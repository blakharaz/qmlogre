cmake_minimum_required(VERSION 3.16)
project(OgreQmlProto LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ENV{PKG_CONFIG_PATH} "/usr/local/ogre/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")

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

qt_add_executable(${PROJECT_NAME}
    main.cpp
    OgreApp.h
    OgreApp.cpp
    QmlOverlay.h
    QmlOverlay.cpp
    OverlayBackend.h
    OverlayBackend.cpp
    QtGlBackend.h
    QtGlBackend.cpp
    GlBackend.h
    GlBackend.cpp
    VulkanBackend.h
    VulkanBackend.cpp
    SceneControls.h
    SceneControls.cpp
    XcbSyncAck.h
    XcbSyncAck.cpp
    overlay.qml
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    PkgConfig::OGRE
    PkgConfig::OGRE_BITES
    PkgConfig::OGRE_BITESQT
    PkgConfig::OGRE_RTSS
    PkgConfig::OGRE_OVERLAY
    PkgConfig::SDL2
    Qt6::Gui
    Qt6::Core
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Qml
    Qt6::OpenGL
    PkgConfig::X11
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra)
endif()

qt_add_resources(${PROJECT_NAME} "qml_overlay"
    PREFIX "/"
    FILES overlay.qml
)
