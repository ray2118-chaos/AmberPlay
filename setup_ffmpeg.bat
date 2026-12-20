@echo off
setlocal enabledelayedexpansion

echo ===========================================================================
echo   AmberPlay - FFmpeg Development Environment Setup
echo ===========================================================================

set "ROOT_DIR=%~dp0"
set "EXTERNAL_DIR=%ROOT_DIR%external"
set "FFMPEG_DIR=%EXTERNAL_DIR%\ffmpeg"
set "ZIP_FILE=%EXTERNAL_DIR%\ffmpeg.zip"
set "URL=https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl-shared.zip"

if exist "%FFMPEG_DIR%\include\libavcodec\avcodec.h" (
    if exist "%FFMPEG_DIR%\lib\avcodec.lib" (
        echo [OK] FFmpeg is already installed in:
        echo      %FFMPEG_DIR%
        goto done
    )
)

if not exist "%EXTERNAL_DIR%" mkdir "%EXTERNAL_DIR%"

echo [*] Downloading official FFmpeg Windows 64-bit shared dev package...
echo [*] URL: %URL%
curl.exe -L --progress-bar -o "%ZIP_FILE%" "%URL%"

if not exist "%ZIP_FILE%" (
    echo [ERROR] Download failed. Please check your internet connection.
    pause
    exit /b 1
)

echo [*] Extracting FFmpeg package...
if exist "%EXTERNAL_DIR%\tmp_ffmpeg" rmdir /s /q "%EXTERNAL_DIR%\tmp_ffmpeg"
mkdir "%EXTERNAL_DIR%\tmp_ffmpeg"

powershell -NoProfile -Command "Expand-Archive -Path '%ZIP_FILE%' -DestinationPath '%EXTERNAL_DIR%\tmp_ffmpeg' -Force"

for /d %%D in ("%EXTERNAL_DIR%\tmp_ffmpeg\*") do (
    if exist "%%D\include" (
        if exist "%FFMPEG_DIR%" rmdir /s /q "%FFMPEG_DIR%"
        move /y "%%D" "%FFMPEG_DIR%" >nul
    )
)

rmdir /s /q "%EXTERNAL_DIR%\tmp_ffmpeg" 2>nul
del /f /q "%ZIP_FILE%" 2>nul

if exist "%FFMPEG_DIR%\include\libavcodec\avcodec.h" (
    echo [SUCCESS] FFmpeg successfully configured in:
    echo           %FFMPEG_DIR%
) else (
    echo [WARNING] Extraction completed. Please check %FFMPEG_DIR%
)

:done
echo.
echo ===========================================================================
echo   Setup complete! You can now build AmberPlay:
echo     cmake -B build -S .
echo     cmake --build build --config Release --target overlay
echo   (Output binary: build\imgui-overlay-win32-dx11\imgui-overlay\Release\AmberPlay.exe)
echo ===========================================================================
echo.
pause

