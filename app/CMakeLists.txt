if(NOT WIN32)
    message(FATAL_ERROR "CYTEXTLAB_BUILD_APP currently requires Windows")
endif()

set(CYTEXTLAB_CYTOOLS_RUNTIME_DIR "" CACHE PATH "Private Windows runtime prepared by app/cytools/prepare_runtime.py")
if(NOT EXISTS "${CYTEXTLAB_CYTOOLS_RUNTIME_DIR}/python.exe"
    OR NOT EXISTS "${CYTEXTLAB_CYTOOLS_RUNTIME_DIR}/site-packages/cytools_core/native/cytools_communication.dll"
    OR NOT EXISTS "${CYTEXTLAB_CYTOOLS_RUNTIME_DIR}/site-packages/cytools_core-0.14.0.dist-info/METADATA")
    message(FATAL_ERROR "Prepare CyToolsCore 0.14.0 with app/cytools/prepare_runtime.py and set CYTEXTLAB_CYTOOLS_RUNTIME_DIR")
endif()
set(CYTEXTLAB_APP_IMGUI_DIR "${CYTEXTLAB_CYUI_SOURCE_DIR}/third_party/imgui" CACHE PATH "Dear ImGui source for the desktop backends")
if(NOT EXISTS "${CYTEXTLAB_APP_IMGUI_DIR}/backends/imgui_impl_dx11.cpp")
    message(FATAL_ERROR "Set CYTEXTLAB_APP_IMGUI_DIR to the Dear ImGui checkout used by CyUI")
endif()

add_library(cytextlab_app_tools STATIC tools.cpp)
target_link_libraries(cytextlab_app_tools PUBLIC CyTextLab::CyTextLab)

set(CYTEXTLAB_DESKTOP_VERSION "0.1.0" CACHE STRING "CyTextLab desktop release version")
if(NOT CYTEXTLAB_DESKTOP_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+$")
    message(FATAL_ERROR "CYTEXTLAB_DESKTOP_VERSION must be a stable SemVer version")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/desktop-version.txt" "${CYTEXTLAB_DESKTOP_VERSION}\n")

add_executable(cytextlab_app WIN32 main.cpp models_panel.cpp installation_client.cpp update_client.cpp
    "${CYTEXTLAB_APP_IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${CYTEXTLAB_APP_IMGUI_DIR}/backends/imgui_impl_dx11.cpp")
target_include_directories(cytextlab_app PRIVATE "${CYTEXTLAB_APP_IMGUI_DIR}/backends")
target_include_directories(cytextlab_app SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
target_compile_definitions(cytextlab_app PRIVATE CYTEXTLAB_DESKTOP_VERSION="${CYTEXTLAB_DESKTOP_VERSION}")
target_link_libraries(cytextlab_app PRIVATE CyTextLab::UI cytextlab_app_tools d3d11 dxgi d3dcompiler comdlg32 shell32 shlwapi ole32 uuid)
set_target_properties(cytextlab_app PROPERTIES OUTPUT_NAME CyTextLab)

add_executable(cytextlab_mcp mcp_main.cpp)
target_link_libraries(cytextlab_mcp PRIVATE cytextlab_app_tools)
set_target_properties(cytextlab_mcp PROPERTIES OUTPUT_NAME CyTextLabMCP)

add_library(cytextlab_engine SHARED cytools_bridge.cpp)
target_include_directories(cytextlab_engine SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
target_link_libraries(cytextlab_engine PRIVATE cytextlab_app_tools)
set_target_properties(cytextlab_engine PROPERTIES OUTPUT_NAME CyTextLabEngine)
add_dependencies(cytextlab_mcp cytextlab_engine)

foreach(target cytextlab_app_tools cytextlab_app cytextlab_mcp cytextlab_engine)
    target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /W4)
    endif()
endforeach()
if(MINGW)
    target_link_options(cytextlab_app PRIVATE -municode)
    target_link_options(cytextlab_mcp PRIVATE -municode)
endif()

if(TARGET cytextlab-readability-fr)
    add_custom_target(cytextlab_app_plugins ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:cytextlab_app>/plugins"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:cytextlab-readability-fr>" "$<TARGET_FILE_DIR:cytextlab_app>/plugins/"
        DEPENDS cytextlab_app cytextlab_mcp cytextlab-readability-fr
        VERBATIM)
    install(FILES "$<TARGET_FILE:cytextlab-readability-fr>" DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins")
endif()

set(CYTEXTLAB_RUNTIME_DIRS "" CACHE STRING "Additional DLL directories for the standalone installation")
set(runtime_dirs ${CYTEXTLAB_RUNTIME_DIRS})
file(TO_CMAKE_PATH "${ICU_ROOT}" runtime_icu_root)
file(TO_CMAKE_PATH "${CURL_ROOT}" runtime_curl_root)
foreach(directory "${runtime_icu_root}/bin64" "${runtime_icu_root}/bin" "${runtime_curl_root}/bin")
    if(IS_DIRECTORY "${directory}")
        list(APPEND runtime_dirs "${directory}")
    endif()
endforeach()
if(CYTEXTLAB_WITH_ONNX)
    get_filename_component(onnx_runtime_dir "${ONNXRuntime_LIBRARY}" DIRECTORY)
    list(APPEND runtime_dirs "${onnx_runtime_dir}")
    set(onnx_dlls)
    foreach(filename onnxruntime.dll onnxruntime_providers_shared.dll)
        if(EXISTS "${onnx_runtime_dir}/${filename}")
            list(APPEND onnx_dlls "${onnx_runtime_dir}/${filename}")
        endif()
    endforeach()
    if(onnx_dlls)
        add_custom_target(cytextlab_app_onnx ALL
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${onnx_dlls} "$<TARGET_FILE_DIR:cytextlab_app>/"
            DEPENDS cytextlab_app cytextlab_mcp VERBATIM)
        install(FILES ${onnx_dlls} DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
endif()
list(REMOVE_DUPLICATES runtime_dirs)
install(TARGETS cytextlab_app cytextlab_mcp cytextlab_engine RUNTIME_DEPENDENCY_SET cytextlab_runtime
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES cytools/tool.py cytools/CyTool.json DESTINATION "${CMAKE_INSTALL_BINDIR}/cytools")
install(DIRECTORY DESTINATION data/models)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/Documentation/" DESTINATION Documentation)
install(DIRECTORY "${CYTEXTLAB_CYTOOLS_RUNTIME_DIR}/" DESTINATION "${CMAKE_INSTALL_BINDIR}/cytools/runtime"
    PATTERN "__pycache__" EXCLUDE PATTERN "vcruntime*.dll" EXCLUDE)
install(RUNTIME_DEPENDENCY_SET cytextlab_runtime
    PRE_EXCLUDE_REGEXES "^([Aa][Pp][Ii]|[Ee][Xx][Tt])-[Mm][Ss]-.*"
    POST_EXCLUDE_REGEXES "[/\\\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\]"
    DIRECTORIES ${runtime_dirs}
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

set(notices LICENCES)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/LICENCES/" DESTINATION "${notices}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION "${notices}" RENAME CyTextLab-MIT.txt)
install(FILES "${CYTEXTLAB_CYTOOLS_RUNTIME_DIR}/LICENSE.txt" DESTINATION "${notices}" RENAME Python.txt)
if(ICU_ROOT)
    install(FILES "${runtime_icu_root}/LICENSE" DESTINATION "${notices}" RENAME ICU.txt OPTIONAL)
endif()
if(CYTEXTLAB_WITH_CURL AND CURL_ROOT)
    install(FILES "${runtime_curl_root}/COPYING.txt" DESTINATION "${notices}" RENAME libcurl.txt OPTIONAL)
    if(IS_DIRECTORY "${runtime_curl_root}/dep")
        install(DIRECTORY "${runtime_curl_root}/dep/" DESTINATION "${notices}/libcurl"
            FILES_MATCHING PATTERN "LICENSE*" PATTERN "COPYING*" PATTERN "NOTICE*")
    endif()
endif()
if(CYTEXTLAB_WITH_ONNX)
    file(TO_CMAKE_PATH "${ONNXRuntime_ROOT}" runtime_onnx_root)
    if(runtime_onnx_root)
        install(FILES "${runtime_onnx_root}/LICENSE" DESTINATION "${notices}" RENAME ONNXRuntime.txt OPTIONAL)
        install(FILES "${runtime_onnx_root}/ThirdPartyNotices.txt"
            DESTINATION "${notices}" RENAME ONNXRuntime-ThirdPartyNotices.txt OPTIONAL)
    endif()
endif()
if(CYTEXTLAB_WITH_XLMR)
    set(CYTEXTLAB_SENTENCEPIECE_SOURCE_DIR "${SentencePiece_ROOT}" CACHE PATH "SentencePiece source for distribution notices")
    if(CYTEXTLAB_SENTENCEPIECE_SOURCE_DIR)
        install(FILES "${CYTEXTLAB_SENTENCEPIECE_SOURCE_DIR}/LICENSE"
            DESTINATION "${notices}" RENAME SentencePiece.txt OPTIONAL)
        foreach(dependency absl darts_clone esaxx protobuf-lite)
            install(FILES "${CYTEXTLAB_SENTENCEPIECE_SOURCE_DIR}/third_party/${dependency}/LICENSE"
                DESTINATION "${notices}/SentencePiece" RENAME "${dependency}.txt" OPTIONAL)
        endforeach()
    endif()
endif()
if(EXISTS "${CYTEXTLAB_CYUI_SOURCE_DIR}/LICENSE")
    install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/LICENSE" DESTINATION "${notices}" RENAME CyUI-MIT.txt)
    install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/third_party/jetbrains-mono/OFL.txt"
        DESTINATION "${notices}" RENAME JetBrains-Mono-OFL.txt)
endif()
if(EXISTS "${CYTEXTLAB_APP_IMGUI_DIR}/LICENSE.txt")
    install(FILES "${CYTEXTLAB_APP_IMGUI_DIR}/LICENSE.txt" DESTINATION "${notices}" RENAME Dear-ImGui-MIT.txt)
endif()
