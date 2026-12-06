cmake_minimum_required(VERSION 3.16)
project(OgreQmlConsumer VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The whole point of this example (PLAN.md §13, issue #27): nothing from the
# ogreqml build tree, just the installed package config and its imported
# target. Build it against an install prefix - scripts/verify-installed-package.sh
# runs the whole chain (configure, build, install, build the consumer, smoke run).
find_package(OgreQml REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Gui Core Quick Qml)

set(CMAKE_AUTOMOC ON)

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE OgreQml::ogreqml Qt6::Gui Qt6::Core Qt6::Quick Qt6::Qml)
