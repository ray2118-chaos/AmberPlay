cmake_minimum_required(VERSION 3.15)
project(imgui-overlay LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD_INCLUDES ON)   # MSVC: stop complaining about <windows.h> ordering

# ---------------------------------------------------------------------------
# Vendored Dear ImGui (v1.93.0, MIT license — see imgui/LICENSE.txt)
# ---------------------------------------------------------------------------
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/imgui)
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
)

# ---------------------------------------------------------------------------
# ovui — the reusable "Red Edition" UI toolkit (theme/fonts/widgets/icons).
# Drop this target (or just the src/ovui folder) into any Dear ImGui app.
# ---------------------------------------------------------------------------
add_library(ovui STATIC
    src/ovui/Theme.h
    src/ovui/Fonts.cpp
    src/ovui/Widgets.cpp
    src/ovui/Icons.cpp
)
target_include_directories(ovui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${IMGUI_DIR})
if(MSVC)
    target_compile_options(ovui PRIVATE /utf-8 /W3)
else()
    target_compile_options(ovui PRIVATE -Wall)
endif()

# ---------------------------------------------------------------------------
# overlay_app — the overlay application (views + state machine), backend
# agnostic. Composed purely from ovui widgets.
# ---------------------------------------------------------------------------
add_library(overlay_app STATIC
    src/overlay/OverlayApp.cpp
    src/overlay/OverlayNotification.cpp
    src/overlay/OverlayHud.cpp
    src/overlay/OverlayMainView.cpp
    src/overlay/OverlayDropdowns.cpp
    src/overlay/OverlayModal.cpp
    src/overlay/OverlayCaptureViews.cpp
    src/overlay/OverlayGalleryView.cpp
    src/overlay/GalleryMediaManager.cpp
)
target_include_directories(overlay_app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${FFMPEG_INCLUDE_DIRS}
)
target_link_libraries(overlay_app PUBLIC ovui windowscodecs ${FFMPEG_LIBRARIES})
if(MSVC)
    target_compile_options(overlay_app PRIVATE /utf-8 /W3)
else()
    target_compile_options(overlay_app PRIVATE -Wall)
endif()

# ---------------------------------------------------------------------------
# Win32 + DirectX 11 executable
# ---------------------------------------------------------------------------
if(WIN32)
    add_executable(overlay WIN32
        src/main_win32_dx11.cpp
        src/platform/Hotkeys.cpp
        src/platform/TrayMenu.cpp
        src/platform/UpdateChecker.cpp
        src/amberplay.rc
        ${IMGUI_SOURCES}
        ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
        ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
    )
    target_include_directories(overlay PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${IMGUI_DIR} ${IMGUI_DIR}/backends ${FFMPEG_INCLUDE_DIRS})
    target_link_libraries(overlay PRIVATE overlay_app gsr_core d3d11 dxgi d3dcompiler windowscodecs winhttp ${FFMPEG_LIBRARIES})
    set_target_properties(overlay PROPERTIES OUTPUT_NAME "AmberPlay")
    if(MSVC)
        # Delay-load FFmpeg DLLs so AmberPlay doesn't map unused codec pages before capture/playback
        target_link_libraries(overlay PRIVATE delayimp)
        foreach(_dllpath ${FFMPEG_ALL_USED_DLLS})
            get_filename_component(_dllname "${_dllpath}" NAME)
            target_link_options(overlay PRIVATE "/DELAYLOAD:${_dllname}")
        endforeach()
    endif()
    if(MINGW)
        target_link_options(overlay PRIVATE -municode)
        target_compile_options(overlay PRIVATE -Wall)
    endif()
    if(MSVC)
        target_compile_options(overlay PRIVATE /utf-8 /W3)
    endif()

    # ship the fonts next to the executable
    add_custom_command(TARGET overlay POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:overlay>/assets
        COMMENT "Copying assets/fonts"
    )
    if(FFMPEG_ALL_USED_DLLS)
        add_custom_command(TARGET overlay POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${FFMPEG_ALL_USED_DLLS} $<TARGET_FILE_DIR:overlay>
            COMMENT "Copying required FFmpeg DLLs (excluding unused avdevice/avfilter)"
        )
    endif()
endif()
