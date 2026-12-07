
####### Expanded from @PACKAGE_INIT@ by configure_package_config_file() #######
####### Any changes to this file will be overwritten by the next CMake run ####
####### The input file was OgreQmlConfig.cmake.in                            ########

get_filename_component(PACKAGE_PREFIX_DIR "${CMAKE_CURRENT_LIST_DIR}/../../../" ABSOLUTE)

macro(set_and_check _var _file)
  set(${_var} "${_file}")
  if(NOT EXISTS "${_file}")
    message(FATAL_ERROR "File or directory ${_file} referenced by variable ${_var} does not exist !")
  endif()
endmacro()

macro(check_required_components _NAME)
  foreach(comp ${${_NAME}_FIND_COMPONENTS})
    if(NOT ${_NAME}_${comp}_FOUND)
      if(${_NAME}_FIND_REQUIRED_${comp})
        set(${_NAME}_FOUND FALSE)
      endif()
    endif()
  endforeach()
endmacro()

####################################################################################

# ogreqml links against the pkg-config supplied Ogre libraries. Remember where the
# .pc files were when the package was built, so a consumer does not have to know.
set(_ogreqml_pkgconfig_dir "/usr/local/ogre/lib/pkgconfig")
if(_ogreqml_pkgconfig_dir AND NOT "$ENV{PKG_CONFIG_PATH}" MATCHES "${_ogreqml_pkgconfig_dir}")
    set(ENV{PKG_CONFIG_PATH} "${_ogreqml_pkgconfig_dir}:$ENV{PKG_CONFIG_PATH}")
endif()

include(CMakeFindDependencyMacro)
# find_dependency() propagates the caller's REQUIRED/QUIET state: a QUIET probe
# fails with OgreQml_FOUND=FALSE instead of a hard error from a nested REQUIRED.
find_dependency(Qt6 COMPONENTS Core Gui Quick Qml OpenGL)
find_dependency(PkgConfig)

# Same for the pkg-config modules: without REQUIRED, a missing module fails the
# package cleanly (and a REQUIRED caller still gets its fatal error).
macro(_ogreqml_pkg_module _var _modules)
    pkg_check_modules(${_var} IMPORTED_TARGET ${_modules})
    if(NOT ${_var}_FOUND)
        set(OgreQml_FOUND FALSE)
        set(OgreQml_NOT_FOUND_MESSAGE "Missing pkg-config module: ${_modules}")
        return()
    endif()
endmacro()
_ogreqml_pkg_module(OGRE "OGRE>=14.5")
_ogreqml_pkg_module(OGRE_BITES "OGRE-Bites")
_ogreqml_pkg_module(OGRE_BITESQT "OGRE-BitesQt")
_ogreqml_pkg_module(OGRE_RTSS "OGRE-RTShaderSystem")
_ogreqml_pkg_module(OGRE_OVERLAY "OGRE-Overlay")
_ogreqml_pkg_module(SDL2 "sdl2")
# XcbSyncAck answers the window manager's _NET_WM_SYNC_REQUEST (PLAN.md §14).
_ogreqml_pkg_module(X11 "x11 xext xcb")

include("${CMAKE_CURRENT_LIST_DIR}/OgreQmlTargets.cmake")

# The pkg-config targets exist per project, so they cannot be part of the exported
# target; they are attached here instead. Qt targets are exported by Qt itself and
# therefore already resolved by the find_package above.
target_link_libraries(OgreQml::ogreqml INTERFACE
    PkgConfig::OGRE
    PkgConfig::OGRE_BITES
    PkgConfig::OGRE_BITESQT
    PkgConfig::OGRE_RTSS
    PkgConfig::OGRE_OVERLAY
    PkgConfig::SDL2
    PkgConfig::X11)

check_required_components(OgreQml)
