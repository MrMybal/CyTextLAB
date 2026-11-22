find_path(ONNXRuntime_INCLUDE_DIR NAMES onnxruntime_cxx_api.h
    HINTS "${ONNXRuntime_ROOT}" ENV ONNXRuntime_ROOT
    PATH_SUFFIXES include include/onnxruntime/session build/native/include)
find_library(ONNXRuntime_LIBRARY NAMES onnxruntime
    HINTS "${ONNXRuntime_ROOT}" ENV ONNXRuntime_ROOT
    PATH_SUFFIXES lib lib64 runtimes/win-x64/native runtimes/win-arm64/native)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(ONNXRuntime NAME_MISMATCHED
    REQUIRED_VARS ONNXRuntime_INCLUDE_DIR ONNXRuntime_LIBRARY)

if(ONNXRuntime_FOUND AND NOT TARGET ONNXRuntime::ONNXRuntime)
    add_library(ONNXRuntime::ONNXRuntime UNKNOWN IMPORTED)
    set_target_properties(ONNXRuntime::ONNXRuntime PROPERTIES
        IMPORTED_LOCATION "${ONNXRuntime_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${ONNXRuntime_INCLUDE_DIR}")
endif()
mark_as_advanced(ONNXRuntime_INCLUDE_DIR ONNXRuntime_LIBRARY)
