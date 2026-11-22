find_path(UDPipe_INCLUDE_DIR NAMES udpipe.h
    HINTS "${UDPipe_ROOT}" ENV UDPipe_ROOT PATH_SUFFIXES include include/udpipe src_lib_only)
find_library(UDPipe_LIBRARY NAMES udpipe
    HINTS "${UDPipe_ROOT}" ENV UDPipe_ROOT PATH_SUFFIXES lib lib64)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(UDPipe NAME_MISMATCHED REQUIRED_VARS UDPipe_INCLUDE_DIR UDPipe_LIBRARY)

if(UDPipe_FOUND AND NOT TARGET UDPipe::UDPipe)
    add_library(UDPipe::UDPipe UNKNOWN IMPORTED)
    set_target_properties(UDPipe::UDPipe PROPERTIES
        IMPORTED_LOCATION "${UDPipe_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${UDPipe_INCLUDE_DIR}")
endif()
mark_as_advanced(UDPipe_INCLUDE_DIR UDPipe_LIBRARY)
