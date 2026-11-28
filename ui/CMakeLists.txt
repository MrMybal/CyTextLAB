cmake_minimum_required(VERSION 3.21)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(CyTextLabUI LANGUAGES CXX)
endif()

if(NOT TARGET CyTextLab::CyTextLab)
    find_package(CyTextLab CONFIG REQUIRED)
endif()

get_filename_component(default_cyui "${CMAKE_CURRENT_LIST_DIR}/../../../CyImgui_Interface" ABSOLUTE)
set(CYTEXTLAB_CYUI_SOURCE_DIR "${default_cyui}" CACHE PATH "CyUI source checkout")
if(NOT TARGET CyUI::Core)
    if(NOT EXISTS "${CYTEXTLAB_CYUI_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Provide CyUI::Core or set CYTEXTLAB_CYUI_SOURCE_DIR")
    endif()
    set(cytextlab_cyui_revision "1e9ed1f5fb6981fb54644184766c44a3cb93691e")
    if(EXISTS "${CYTEXTLAB_CYUI_SOURCE_DIR}/.git")
        find_package(Git REQUIRED)
        execute_process(
            COMMAND "${GIT_EXECUTABLE}" -C "${CYTEXTLAB_CYUI_SOURCE_DIR}" rev-parse --verify HEAD
            OUTPUT_VARIABLE cyui_revision
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE cyui_git_result)
        if(NOT cyui_git_result STREQUAL "0" OR NOT cyui_revision STREQUAL cytextlab_cyui_revision)
            message(FATAL_ERROR "CYTEXTLAB_CYUI_SOURCE_DIR must point to CyUI 1.3.0 at ${cytextlab_cyui_revision}. Set it to a separate checkout of this commit.")
        endif()
    endif()
    file(STRINGS "${CYTEXTLAB_CYUI_SOURCE_DIR}/include/cyui/CyUI.h" cyui_version_defines
        REGEX "^#define CYUI_VERSION(_NUM)? ")
    if(NOT "#define CYUI_VERSION \"1.3.0\"" IN_LIST cyui_version_defines
       OR NOT "#define CYUI_VERSION_NUM 10300" IN_LIST cyui_version_defines)
        message(FATAL_ERROR "CYTEXTLAB_CYUI_SOURCE_DIR must provide CYUI_VERSION 1.3.0 and CYUI_VERSION_NUM 10300")
    endif()
    function(cytextlab_add_cyui)
        set(CYUI_BUILD_DEMO OFF)
        set(CYUI_BUILD_AUDIO OFF)
        set(CYUI_BUILD_GALLERY OFF)
        set(CYUI_MODULES "Plots")
        add_subdirectory("${CYTEXTLAB_CYUI_SOURCE_DIR}" cyui EXCLUDE_FROM_ALL)
    endfunction()
    cytextlab_add_cyui()
endif()

add_library(cytextlab_ui STATIC workspace.cpp widgets.cpp pages_analysis.cpp pages_forensics.cpp pages_tools.cpp
    pages_case.cpp pages_hidden.cpp pages_crypto.cpp pages_stats.cpp report_html.cpp stats.cpp
    translations.cpp)
add_library(CyTextLab::UI ALIAS cytextlab_ui)
target_include_directories(cytextlab_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(cytextlab_ui SYSTEM PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../third_party")
if(NOT TARGET CyUI::Plots)
    message(FATAL_ERROR "The CyTextLab workspace needs the CyUI Plots module (CYUI_MODULES containing Plots)")
endif()
target_link_libraries(cytextlab_ui PUBLIC CyTextLab::CyTextLab CyUI::Core CyUI::Plots)
set_target_properties(cytextlab_ui PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(cytextlab_ui PRIVATE /utf-8 /W4)
endif()
