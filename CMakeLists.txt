cmake_minimum_required(VERSION 3.16)
project(OgreQmlProto VERSION 0.3 LANGUAGES CXX)

# Bootstrap configuration for the infrastructure PR. The Ogre/Qt dependency
# prologue is added with the renderer sources; CI detects those declarations
# and switches on the full toolchain automatically at that point.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(${PROJECT_NAME} main.cpp)
