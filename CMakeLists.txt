cmake_minimum_required(VERSION 3.16)
project(OgreQmlProto LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)

set(ENV{PKG_CONFIG_PATH} "/usr/local/ogre/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")

find_package(PkgConfig REQUIRED)
pkg_check_modules(OGRE REQUIRED OGRE>=14.5)
pkg_check_modules(OGRE_BITES REQUIRED OGRE-Bites)
pkg_check_modules(OGRE_BITESQT REQUIRED OGRE-BitesQt)
pkg_check_modules(OGRE_RTSS REQUIRED OGRE-RTShaderSystem)
pkg_check_modules(SDL2 REQUIRED sdl2)

find_package(Qt6 REQUIRED COMPONENTS Widgets Gui Core)
qt_standard_project_setup(REQUIRES QT6)

add_executable(${PROJECT_NAME}
    main.cpp
    OgreApp.h
    OgreApp.cpp
)

target_include_directories(${PROJECT_NAME} PRIVATE
    /usr/include
    /usr/include/OGRE/RTShaderSystem
    ${OGRE_BITES_INCLUDE_DIRS}
    ${OGRE_BITESQT_INCLUDE_DIRS}
)

target_link_libraries(${PROJECT_NAME} PRIVATE
    ${OGRE_LINK_LIBRARIES}
    ${OGRE_BITES_LINK_LIBRARIES}
    ${OGRE_BITESQT_LINK_LIBRARIES}
    ${OGRE_RTSS_LINK_LIBRARIES}
    ${SDL2_LINK_LIBRARIES}
    Qt6::Widgets
    Qt6::Gui
    Qt6::Core
)
