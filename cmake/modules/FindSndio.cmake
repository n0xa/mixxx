#[=======================================================================[.rst:
FindSndio
--------

Finds the sndio library.

Imported Targets
^^^^^^^^^^^^^^^^

This module provides the following imported targets, if found:

``Sndio::Sndio``
  The sndio library

Result Variables
^^^^^^^^^^^^^^^^

This will define the following variables:

``Sndio_FOUND``
  True if the system has the sndio library.
``Sndio_INCLUDE_DIRS``
  Include directories needed to use sndio.
``Sndio_LIBRARIES``
  Libraries needed to link to sndio.
``Sndio_DEFINITIONS``
  Compile definitions needed to use sndio.

Cache Variables
^^^^^^^^^^^^^^^

The following cache variables may also be set:

``Sndio_INCLUDE_DIR``
  The directory containing ``sndio.h``.
``Sndio_LIBRARY``
  The path to the sndio library.

#]=======================================================================]

include(IsStaticLibrary)

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(PC_Sndio QUIET sndio)
endif()

find_path(
  Sndio_INCLUDE_DIR
  NAMES sndio.h
  HINTS ${PC_Sndio_INCLUDE_DIRS}
  DOC "sndio include directory"
)
mark_as_advanced(Sndio_INCLUDE_DIR)

find_library(
  Sndio_LIBRARY
  NAMES sndio
  HINTS ${PC_Sndio_LIBRARY_DIRS}
  DOC "sndio library"
)
mark_as_advanced(Sndio_LIBRARY)

if(DEFINED PC_Sndio_VERSION AND NOT PC_Sndio_VERSION STREQUAL "")
  set(Sndio_VERSION "${PC_Sndio_VERSION}")
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(
  Sndio
  REQUIRED_VARS Sndio_LIBRARY Sndio_INCLUDE_DIR
  VERSION_VAR Sndio_VERSION
)

if(Sndio_FOUND)
  if(NOT TARGET Sndio::Sndio)
    add_library(Sndio::Sndio UNKNOWN IMPORTED)
    set_target_properties(
      Sndio::Sndio
      PROPERTIES
        IMPORTED_LOCATION "${Sndio_LIBRARY}"
        INTERFACE_COMPILE_OPTIONS "${PC_Sndio_CFLAGS_OTHER}"
        INTERFACE_INCLUDE_DIRECTORIES "${Sndio_INCLUDE_DIR}"
    )
  endif()
endif()