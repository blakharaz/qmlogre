# Dependency resolution for ogreqml (issue #68).
#
# Tries each dependency through its CMake config package first
# (find_package(OGRE), find_package(SDL2), find_package(X11)) and falls back to
# pkg-config only for the dependencies that did not resolve that way. This file
# is used from two places: the build tree (CMakeLists.txt) and the installed
# package config (OgreQmlConfig.cmake), and is installed next to the latter.
include_guard(GLOBAL)

#   ogreqml_resolve_dependencies(<ogreqml_prefix> <ogreqml_ogre_pkgconfig_dir>
#                                [<ogreqml_ogre_cmake_dir>])
#
# <ogreqml_ogre_cmake_dir> is the Ogre package directory recorded when
# OgreQml was built (installed package only). When it still exists it is tried
# before the consumer's default search, so the package config prefers the Ogre
# the library was built against over another eligible installation.
#
# Outputs in the caller's scope:
#   <ogreqml_prefix>_OGRE_TARGETS   Ogre + Bites + BitesQt + RTShaderSystem + Overlay
#   <ogreqml_prefix>_OGRE_CMAKE_DIR CMake package directory used for Ogre
#                           (recorded/normal find or pre-imported OGRE_DIR)
#   <ogreqml_prefix>_OGRE_INCLUDE_DIRS
#                           Ogre include root (plugin-header lookup; OGREConfig
#                           leaves OGRE_INCLUDE_DIRS empty)
#   <ogreqml_prefix>_SDL2_TARGETS   SDL2
#   <ogreqml_prefix>_X11_TARGETS    X11/Xext/xcb; empty on non-X11 platforms
#   <ogreqml_prefix>_MISSING        dependencies that resolved through neither path
#   <ogreqml_prefix>_OGRE_MODE / _SDL2_MODE / _X11_MODE
#                           "cmake", "pkg-config", "none" (X11 on non-X11 OSes)
#
# The parameter names are deliberately scoped: dependency config packages run
# inside this function's scope and overwrite generic locals - measured with
# SDL2's sdl2-config.cmake, which does
# `get_filename_component(prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)`
# and silently wiped out a function parameter named `prefix` (the outputs came
# back empty and no dependency include dirs reached the compile commands).
#
# Facts measured on the Ogre 14.5.2 install this repo targets (PLAN.md §15):
#   - the package name is uppercase OGRE and its imported targets are
#     unnamespaced: OgreMain, OgreBites, OgreBitesQt, OgreRTShaderSystem,
#     OgreOverlay;
#   - BitesQt is not a declared component of OGREConfig.cmake even though the
#     target exists, so the targets are checked directly;
#   - Qt6 must already be found by the caller: OgreBitesQt's exported
#     INTERFACE_LINK_LIBRARIES names Qt6::Gui.
function(ogreqml_resolve_dependencies ogreqml_prefix ogreqml_ogre_pkgconfig_dir
         ogreqml_ogre_cmake_dir)
    set(_missing "")
    set(_need_pkgconfig FALSE)

    # --- Ogre ---------------------------------------------------------------
    set(_ogre_targets "")
    set(_ogre_cmake_dir "")
    set(_ogre_include_dirs "")
    set(_ogre_mode "")
    # Prefer the package directory recorded at build time when it is still
    # present (installed package config only); otherwise use the consumer's
    # normal search path. A cached OGRE_DIR from an earlier configure must not
    # outrank that recorded package, and already-imported targets are kept as
    # they are rather than reloaded over the recorded package (the consumer
    # that imported them owns their version guarantees; building against an
    # older Ogre fails at compile time on the 14.5 API).
    set(_ogre_preimported FALSE)
    if(TARGET OgreMain)
        set(_ogre_preimported TRUE)
    endif()
    set(_ogre_found_with_targets FALSE)
    if(NOT _ogre_preimported AND ogreqml_ogre_cmake_dir
       AND EXISTS "${ogreqml_ogre_cmake_dir}/OGREConfig.cmake")
        set(_ogre_saved_dir "${OGRE_DIR}")
        set(OGRE_DIR "${ogreqml_ogre_cmake_dir}")
        find_package(OGRE 14.5 COMPONENTS Bites RTShaderSystem Overlay QUIET)
        if(OGRE_FOUND AND TARGET OgreMain AND TARGET OgreBites AND TARGET OgreBitesQt
           AND TARGET OgreRTShaderSystem AND TARGET OgreOverlay)
            set(_ogre_found_with_targets TRUE)
            # If the recorded package rejected the requested version, CMake
            # loaded a compatible one from its normal search; report the
            # package actually loaded, not the recorded directory.
            get_filename_component(_ogre_cmake_dir "${OGRE_CONFIG}" DIRECTORY)
        else()
            set(OGRE_DIR "${_ogre_saved_dir}")
        endif()
    endif()
    if(NOT _ogre_preimported AND NOT _ogre_found_with_targets AND NOT OGRE_FOUND)
        # A failed recorded-package lookup can still leave Ogre targets behind;
        # keep those instead of searching over them, otherwise use the
        # consumer's normal search path.
        if(TARGET OgreMain)
            set(_ogre_preimported TRUE)
        else()
            find_package(OGRE 14.5 COMPONENTS Bites RTShaderSystem Overlay QUIET)
        endif()
    endif()
    if((OGRE_FOUND OR _ogre_preimported OR _ogre_found_with_targets)
       AND TARGET OgreMain AND TARGET OgreBites AND TARGET OgreBitesQt
       AND TARGET OgreRTShaderSystem AND TARGET OgreOverlay)
        set(_ogre_targets OgreMain OgreBites OgreBitesQt OgreRTShaderSystem OgreOverlay)
        set(_ogre_mode "cmake")
        if(_ogre_cmake_dir STREQUAL "" AND OGRE_DIR)
            set(_ogre_cmake_dir "${OGRE_DIR}")
        endif()
        # OGREConfig.cmake leaves OGRE_INCLUDE_DIRS empty. Consumers need the
        # include root for Ogre's plugin headers (the Vulkan direct path), so
        # read it from OgreMain's imported include directories instead of
        # guessing from the library path: a nested libdir (e.g.
        # lib/x86_64-linux-gnu) is not one level below the install prefix.
        get_target_property(_ogre_main_includes OgreMain INTERFACE_INCLUDE_DIRECTORIES)
        if(_ogre_main_includes)
            foreach(_ogre_inc IN LISTS _ogre_main_includes)
                if(IS_ABSOLUTE "${_ogre_inc}" AND EXISTS "${_ogre_inc}"
                   AND EXISTS "${_ogre_inc}/Ogre.h")
                    set(_ogre_include_dirs "${_ogre_inc}")
                    break()
                endif()
            endforeach()
            if(NOT _ogre_include_dirs)
                foreach(_ogre_inc IN LISTS _ogre_main_includes)
                    if(IS_ABSOLUTE "${_ogre_inc}" AND EXISTS "${_ogre_inc}")
                        set(_ogre_include_dirs "${_ogre_inc}")
                        break()
                    endif()
                endforeach()
            endif()
        endif()
        if(NOT _ogre_include_dirs AND OGRE_INCLUDE_DIRS)
            set(_ogre_include_dirs "${OGRE_INCLUDE_DIRS}")
        endif()
    else()
        set(_need_pkgconfig TRUE)
    endif()

    # --- SDL2 ---------------------------------------------------------------
    set(_sdl2_targets "")
    set(_sdl2_mode "")
    find_package(SDL2 QUIET)
    if(SDL2_FOUND AND TARGET SDL2::SDL2)
        set(_sdl2_targets SDL2::SDL2)
        set(_sdl2_mode "cmake")
    else()
        set(_need_pkgconfig TRUE)
    endif()

    # --- X11/Xext/xcb (XcbSyncAck, PLAN.md §14) ------------------------------
    # Non-X11 platforms never look for X11 at all: Winsock/Quartz have no X11.
    set(_x11_targets "")
    set(_x11_mode "")
    if(UNIX AND NOT APPLE)
        find_package(X11 QUIET)
        if(X11_FOUND AND TARGET X11::X11 AND TARGET X11::Xext AND TARGET X11::xcb)
            set(_x11_targets X11::X11 X11::Xext X11::xcb)
            set(_x11_mode "cmake")
        else()
            set(_need_pkgconfig TRUE)
        endif()
    else()
        set(_x11_mode "none")
    endif()

    # --- pkg-config fallback for whatever did not resolve above ---------------
    if(_need_pkgconfig)
        find_package(PkgConfig QUIET)
    endif()

    if(_need_pkgconfig AND PKG_CONFIG_FOUND)
        # Let pkg-config locate OGRE.pc when the caller did not export
        # PKG_CONFIG_PATH itself: the directory recorded at build/install time
        # is prepended (the hard-coded default only covers the build image).
        if(ogreqml_ogre_pkgconfig_dir)
            string(FIND "$ENV{PKG_CONFIG_PATH}" "${ogreqml_ogre_pkgconfig_dir}" _ogreqml_pc_index)
            if(_ogreqml_pc_index EQUAL -1)
                if("$ENV{PKG_CONFIG_PATH}" STREQUAL "")
                    set(ENV{PKG_CONFIG_PATH} "${ogreqml_ogre_pkgconfig_dir}")
                else()
                    set(ENV{PKG_CONFIG_PATH} "${ogreqml_ogre_pkgconfig_dir}:$ENV{PKG_CONFIG_PATH}")
                endif()
            endif()
        endif()

        # Prefix the pkg-config variable/target names so they cannot collide
        # with a consumer's own pkg_check_modules() calls.
        if(_ogre_mode STREQUAL "")
            pkg_check_modules(OGREQML_PC_OGRE QUIET IMPORTED_TARGET "OGRE>=14.5")
            pkg_check_modules(OGREQML_PC_OGRE_BITES QUIET IMPORTED_TARGET OGRE-Bites)
            pkg_check_modules(OGREQML_PC_OGRE_BITESQT QUIET IMPORTED_TARGET OGRE-BitesQt)
            pkg_check_modules(OGREQML_PC_OGRE_RTSS QUIET IMPORTED_TARGET OGRE-RTShaderSystem)
            pkg_check_modules(OGREQML_PC_OGRE_OVERLAY QUIET IMPORTED_TARGET OGRE-Overlay)
            if(OGREQML_PC_OGRE_FOUND AND OGREQML_PC_OGRE_BITES_FOUND
               AND OGREQML_PC_OGRE_BITESQT_FOUND AND OGREQML_PC_OGRE_RTSS_FOUND
               AND OGREQML_PC_OGRE_OVERLAY_FOUND)
                set(_ogre_targets
                    PkgConfig::OGREQML_PC_OGRE
                    PkgConfig::OGREQML_PC_OGRE_BITES
                    PkgConfig::OGREQML_PC_OGRE_BITESQT
                    PkgConfig::OGREQML_PC_OGRE_RTSS
                    PkgConfig::OGREQML_PC_OGRE_OVERLAY)
                set(_ogre_include_dirs "${OGREQML_PC_OGRE_INCLUDE_DIRS}")
                set(_ogre_mode "pkg-config")
            endif()
        endif()

        if(_sdl2_mode STREQUAL "")
            pkg_check_modules(OGREQML_PC_SDL2 QUIET IMPORTED_TARGET sdl2)
            if(OGREQML_PC_SDL2_FOUND)
                set(_sdl2_targets PkgConfig::OGREQML_PC_SDL2)
                set(_sdl2_mode "pkg-config")
            endif()
        endif()

        if(UNIX AND NOT APPLE AND _x11_mode STREQUAL "")
            pkg_check_modules(OGREQML_PC_X11 QUIET IMPORTED_TARGET x11 xext xcb)
            if(OGREQML_PC_X11_FOUND)
                set(_x11_targets PkgConfig::OGREQML_PC_X11)
                set(_x11_mode "pkg-config")
            endif()
        endif()
    endif()

    if(_ogre_mode STREQUAL "")
        list(APPEND _missing
            "OGRE 14.5 + Bites/BitesQt/RTShaderSystem/Overlay (CMake package OGRE or pkg-config)")
    endif()
    if(_sdl2_mode STREQUAL "")
        list(APPEND _missing "SDL2 (CMake package SDL2 or pkg-config)")
    endif()
    if(UNIX AND NOT APPLE AND _x11_mode STREQUAL "")
        list(APPEND _missing "X11/Xext/xcb (CMake FindX11 or pkg-config)")
    endif()

    set(${ogreqml_prefix}_OGRE_TARGETS "${_ogre_targets}" PARENT_SCOPE)
    set(${ogreqml_prefix}_OGRE_CMAKE_DIR "${_ogre_cmake_dir}" PARENT_SCOPE)
    set(${ogreqml_prefix}_OGRE_INCLUDE_DIRS "${_ogre_include_dirs}" PARENT_SCOPE)
    set(${ogreqml_prefix}_SDL2_TARGETS "${_sdl2_targets}" PARENT_SCOPE)
    set(${ogreqml_prefix}_X11_TARGETS "${_x11_targets}" PARENT_SCOPE)
    set(${ogreqml_prefix}_MISSING "${_missing}" PARENT_SCOPE)
    set(${ogreqml_prefix}_OGRE_MODE "${_ogre_mode}" PARENT_SCOPE)
    set(${ogreqml_prefix}_SDL2_MODE "${_sdl2_mode}" PARENT_SCOPE)
    set(${ogreqml_prefix}_X11_MODE "${_x11_mode}" PARENT_SCOPE)
    if(NOT CMAKE_FIND_QUIETLY)
        message(STATUS "ogreqml: OGRE=${_ogre_mode} SDL2=${_sdl2_mode} X11=${_x11_mode}")
    endif()
endfunction()
