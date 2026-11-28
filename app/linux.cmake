find_package(SDL3 3.4 QUIET CONFIG)
if(NOT TARGET SDL3::SDL3)
    include(FetchContent)
    set(SDL_SHARED OFF)
    set(SDL_STATIC ON)
    set(SDL_TEST_LIBRARY OFF)
    set(SDL_TESTS OFF)
    set(SDL_EXAMPLES OFF)
    FetchContent_Declare(sdl3
        URL https://codeload.github.com/libsdl-org/SDL/tar.gz/fa2c02bb6e21974a89ea9824bc53c9932abe5f9c
        URL_HASH SHA256=d246967187a4f37cc850608dbaf5cff9d1df4d731259903d25539755cdfcc657)
    FetchContent_MakeAvailable(sdl3)
endif()

set(backends "${CYTEXTLAB_CYUI_SOURCE_DIR}/third_party/imgui-sdl3")
add_executable(cytextlab_app main_linux.cpp
    "${backends}/imgui_impl_sdl3.cpp" "${backends}/imgui_impl_sdlrenderer3.cpp")
target_include_directories(cytextlab_app PRIVATE "${backends}")
target_link_libraries(cytextlab_app PRIVATE CyTextLab::UI SDL3::SDL3)
target_compile_definitions(cytextlab_app PRIVATE CYTEXTLAB_DESKTOP_VERSION="${PROJECT_VERSION}")
set_target_properties(cytextlab_app PROPERTIES OUTPUT_NAME CyTextLab CXX_EXTENSIONS OFF)

if(TARGET cytextlab-readability-fr)
    add_dependencies(cytextlab_app cytextlab-readability-fr)
    add_custom_command(TARGET cytextlab_app POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:cytextlab_app>/plugins"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:cytextlab-readability-fr>" "$<TARGET_FILE_DIR:cytextlab_app>/plugins/"
        VERBATIM)
    install(TARGETS cytextlab-readability-fr LIBRARY DESTINATION "${CMAKE_INSTALL_BINDIR}/plugins" COMPONENT Desktop)
endif()

install(TARGETS cytextlab_app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Desktop)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/Documentation/" DESTINATION Documentation COMPONENT Desktop)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/LICENCES/" DESTINATION LICENCES COMPONENT Desktop)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION LICENCES RENAME CyTextLab-MIT.txt COMPONENT Desktop)
install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/LICENSE" DESTINATION LICENCES RENAME CyUI-MIT.txt COMPONENT Desktop)
install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/third_party/imgui/LICENSE.txt"
    DESTINATION LICENCES RENAME Dear-ImGui-MIT.txt COMPONENT Desktop)
install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/examples/markdown/SDL-LICENSE.txt"
    DESTINATION LICENCES RENAME SDL-zlib.txt COMPONENT Desktop)
install(FILES "${CYTEXTLAB_CYUI_SOURCE_DIR}/third_party/jetbrains-mono/OFL.txt"
    DESTINATION LICENCES RENAME JetBrains-Mono-OFL.txt COMPONENT Desktop)
