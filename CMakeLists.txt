cmake_minimum_required(VERSION 3.20)
project(AmberPlay VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Global compiler definitions & flags
if(MSVC)
    add_compile_options(/utf-8 /W3 /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /D_SILENCE_CXX20_U8PATH_DEPRECATION_WARNING)
endif()

# ---------------------------------------------------------------------------
# FFmpeg Setup (Windows x64)
# ---------------------------------------------------------------------------
set(FFMPEG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/external/ffmpeg" CACHE PATH "Path to FFmpeg dev directory")
if(EXISTS "${FFMPEG_ROOT}/include" AND EXISTS "${FFMPEG_ROOT}/lib")
    message(STATUS "Found bundled FFmpeg: ${FFMPEG_ROOT}")
    set(FFMPEG_INCLUDE_DIRS "${FFMPEG_ROOT}/include")
    set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib")
    if(MSVC AND EXISTS "${FFMPEG_ROOT}/lib/avcodec-63.def")
        # Generate MS-format import libraries from .def files so MSVC /DELAYLOAD works cleanly
        set(FFMPEG_MS_LIB_DIR "${CMAKE_BINARY_DIR}/ffmpeg_mslibs")
        file(MAKE_DIRECTORY "${FFMPEG_MS_LIB_DIR}")
        get_filename_component(_msvc_bin_dir "${CMAKE_LINKER}" DIRECTORY)
        find_program(MSVC_LIB_EXE NAMES lib lib.exe HINTS "${_msvc_bin_dir}")
        if(EXISTS "${FFMPEG_MS_LIB_DIR}/avcodec.lib" AND EXISTS "${FFMPEG_MS_LIB_DIR}/avformat.lib" AND
           EXISTS "${FFMPEG_MS_LIB_DIR}/avutil.lib" AND EXISTS "${FFMPEG_MS_LIB_DIR}/swresample.lib" AND
           EXISTS "${FFMPEG_MS_LIB_DIR}/swscale.lib")
            set(FFMPEG_LIB_DIR "${FFMPEG_MS_LIB_DIR}")
            message(STATUS "Using MS-format FFmpeg import libs for /DELAYLOAD: ${FFMPEG_LIB_DIR}")
        elseif(MSVC_LIB_EXE)
            set(_ms_ok TRUE)
            foreach(_pair
                "avcodec-63.def:avcodec.lib:avcodec-63.dll"
                "avformat-63.def:avformat.lib:avformat-63.dll"
                "avutil-61.def:avutil.lib:avutil-61.dll"
                "swresample-7.def:swresample.lib:swresample-7.dll"
                "swscale-10.def:swscale.lib:swscale-10.dll")
                string(REPLACE ":" ";" _parts "${_pair}")
                list(GET _parts 0 _def)
                list(GET _parts 1 _lib)
                list(GET _parts 2 _dll)
                if(NOT EXISTS "${FFMPEG_MS_LIB_DIR}/${_lib}")
                    execute_process(
                        COMMAND "${MSVC_LIB_EXE}" /NOLOGO /MACHINE:X64
                                "/DEF:${FFMPEG_ROOT}/lib/${_def}"
                                "/OUT:${FFMPEG_MS_LIB_DIR}/${_lib}"
                                "/NAME:${_dll}"
                        RESULT_VARIABLE _res
                        OUTPUT_QUIET ERROR_QUIET
                    )
                    if(NOT _res EQUAL 0)
                        set(_ms_ok FALSE)
                    endif()
                endif()
            endforeach()
            if(_ms_ok)
                set(FFMPEG_LIB_DIR "${FFMPEG_MS_LIB_DIR}")
                message(STATUS "Using MS-format FFmpeg import libs for /DELAYLOAD: ${FFMPEG_LIB_DIR}")
            endif()
        endif()
    endif()
    set(FFMPEG_LIBRARIES
        "${FFMPEG_LIB_DIR}/avcodec.lib"
        "${FFMPEG_LIB_DIR}/avformat.lib"
        "${FFMPEG_LIB_DIR}/avutil.lib"
        "${FFMPEG_LIB_DIR}/swresample.lib"
        "${FFMPEG_LIB_DIR}/swscale.lib"
    )
else()
    message(FATAL_ERROR "FFmpeg development files not found in ${FFMPEG_ROOT}.")
endif()

# ---------------------------------------------------------------------------
# Windows SDK Libraries
# ---------------------------------------------------------------------------
set(WIN32_SYSTEM_LIBS
    advapi32
    d3d11
    dxgi
    d3dcompiler
    dwmapi
    mf
    mfplat
    mfreadwrite
    mfuuid
    ole32
    shell32
    avrt
    mmdevapi
    windowsapp
    windowscodecs
    winmm
)

# ---------------------------------------------------------------------------
# gsr_core (Headless Recording Engine Library)
# ---------------------------------------------------------------------------
set(GSR_CORE_SOURCES
    src/capture/dxgi_capture.cpp
    src/capture/wgc_capture.cpp
    src/capture/webcam_capture.cpp
    src/color_conversion_d3d11.cpp
    src/encoder/video_encoder.cpp
    src/audio/wasapi_capture.cpp
    src/encoder/audio_encoder.cpp
    src/muxer/muxer.cpp
    src/replay_buffer/replay_buffer_engine.cpp
    src/ipc/ipc_server.cpp
    src/recorder.cpp
)

add_library(gsr_core STATIC ${GSR_CORE_SOURCES})
target_include_directories(gsr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/external
    ${FFMPEG_INCLUDE_DIRS}
)
target_link_libraries(gsr_core PUBLIC
    ${FFMPEG_LIBRARIES}
    ${WIN32_SYSTEM_LIBS}
)

# ---------------------------------------------------------------------------
# FFmpeg Runtime DLL list (excluding unused avdevice/avfilter)
# ---------------------------------------------------------------------------
set(FFMPEG_RUNTIME_DLLS
    "${FFMPEG_ROOT}/bin/avcodec-63.dll"
    "${FFMPEG_ROOT}/bin/avformat-63.dll"
    "${FFMPEG_ROOT}/bin/avutil-61.dll"
    "${FFMPEG_ROOT}/bin/swresample-7.dll"
    "${FFMPEG_ROOT}/bin/swscale-10.dll"
)
# Fall back to globbing excluding unused avdevice/avfilter if FFmpeg major versions change
set(FFMPEG_ALL_USED_DLLS "")
foreach(_dll ${FFMPEG_RUNTIME_DLLS})
    if(EXISTS "${_dll}")
        list(APPEND FFMPEG_ALL_USED_DLLS "${_dll}")
    endif()
endforeach()
if(NOT FFMPEG_ALL_USED_DLLS)
    file(GLOB FFMPEG_ALL_USED_DLLS "${FFMPEG_ROOT}/bin/*.dll")
    list(FILTER FFMPEG_ALL_USED_DLLS EXCLUDE REGEX "avdevice|avfilter")
endif()

# ---------------------------------------------------------------------------
# Optional standalone backend test executables (-DBUILD_TESTS=ON)
# ---------------------------------------------------------------------------
option(BUILD_TESTS "Build standalone backend test executables" OFF)
if(BUILD_TESTS)
    add_executable(gsr_capture_test src/test_capture.cpp)
    target_link_libraries(gsr_capture_test PRIVATE gsr_core)

    add_executable(gsr_color_test src/test_color_conversion.cpp)
    target_link_libraries(gsr_color_test PRIVATE gsr_core)

    add_executable(gsr_encoder_test src/test_video_encoder.cpp)
    target_link_libraries(gsr_encoder_test PRIVATE gsr_core)

    add_executable(gsr_audio_test src/test_audio_capture.cpp)
    target_link_libraries(gsr_audio_test PRIVATE gsr_core)

    add_executable(gsr_record_test src/test_recorder.cpp)
    target_link_libraries(gsr_record_test PRIVATE gsr_core)

    add_executable(gsr_replay_test src/test_replay.cpp)
    target_link_libraries(gsr_replay_test PRIVATE gsr_core)

    add_executable(gsr_wgc_test src/test_wgc.cpp)
    target_link_libraries(gsr_wgc_test PRIVATE gsr_core)

    add_executable(gsr_ipc_test src/test_ipc.cpp)
    target_link_libraries(gsr_ipc_test PRIVATE gsr_core)

    foreach(_tgt gsr_ipc_test gsr_wgc_test gsr_replay_test gsr_record_test gsr_audio_test gsr_encoder_test)
        add_custom_command(TARGET ${_tgt} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${FFMPEG_ALL_USED_DLLS}
                "$<TARGET_FILE_DIR:${_tgt}>"
        )
    endforeach()
endif()

# ---------------------------------------------------------------------------
# ImGui Overlay (GUI Frontend)
# ---------------------------------------------------------------------------
add_subdirectory(imgui-overlay-win32-dx11/imgui-overlay)
