#----------------------------------------------------------------
# Generated CMake target import file.
#----------------------------------------------------------------

# Commands may need to know the format version.
set(CMAKE_IMPORT_FILE_VERSION 1)

# Import target "OgreQml::ogreqml" for configuration ""
set_property(TARGET OgreQml::ogreqml APPEND PROPERTY IMPORTED_CONFIGURATIONS NOCONFIG)
set_target_properties(OgreQml::ogreqml PROPERTIES
  IMPORTED_LINK_INTERFACE_LANGUAGES_NOCONFIG "CXX"
  IMPORTED_LOCATION_NOCONFIG "${_IMPORT_PREFIX}/lib/libogreqml.a"
  )

list(APPEND _cmake_import_check_targets OgreQml::ogreqml )
list(APPEND _cmake_import_check_files_for_OgreQml::ogreqml "${_IMPORT_PREFIX}/lib/libogreqml.a" )

# Commands beyond this point should not need to know the version.
set(CMAKE_IMPORT_FILE_VERSION)
