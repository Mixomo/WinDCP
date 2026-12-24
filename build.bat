@echo off
rem ============================================================================
rem  WinDCP - the one build script
rem
rem    build.bat                  compile 64-bit  -> build\Release\WinDCP.exe (to run / test)
rem    build.bat debug            Debug build
rem    build.bat clean            remove build\ and start from scratch (options can be combined)
rem    build.bat release          clean build + self-contained zip: dist\WinDCP-<version>-win-x64.zip
rem
rem  Needs: Visual Studio 2022 (C++ workload), CMake and the CUDA Toolkit (CUDA_PATH).
rem  FFmpeg 8.1 (LGPL shared) is downloaded into third_party\ffmpeg; the system FFmpeg is never used.
rem  Downloads into third_party\ on first build: FFmpeg, Dear ImGui, OpenJPEG 2.5.3, expat 2.6.4, nvJPEG2000 (GPU JPEG 2000).
rem ============================================================================
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0"
set "TAR=%SystemRoot%\System32\tar.exe"
set "VERSION=1.0.0"

set "IMGUI_VER=v1.91.9"
set "IMGUI_URL=https://github.com/ocornut/imgui/archive/refs/tags/%IMGUI_VER%.zip"
set "OPJ_VER=2.5.3"
set "OPJ_URL=https://github.com/uclouvain/openjpeg/archive/refs/tags/v%OPJ_VER%.zip"
set "FFMPEG_TAG=8.1.4 autobuild-2026-12-18-12-47 LGPL-shared"
set "FFMPEG_FOLDER=ffmpeg-n8.1.4-43-gfc652537fd-win64-lgpl-shared-8.1"
set "FFMPEG_URL=https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-12-18-12-47/%FFMPEG_FOLDER%.zip"
set "EXPAT_TAG=R_2_6_4"
set "EXPAT_URL=https://github.com/libexpat/libexpat/archive/refs/tags/%EXPAT_TAG%.zip"

set "BUILD_TYPE=Release"
set "BUILD_DIR=build"
set "CLEAN="
set "RELEASE="
for %%A in (%*) do (
    if /i "%%A"=="clean" set "CLEAN=1"
    if /i "%%A"=="debug" set "BUILD_TYPE=Debug"
    if /i "%%A"=="release" set "RELEASE=1"
)
if defined RELEASE (
    set "CLEAN=1"
    set "BUILD_TYPE=Release"
)
if defined CLEAN (
    echo [build] Cleaning %BUILD_DIR%
    if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"
)

rem ---- 1. Toolchain ---------------------------------------------------------
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [build] ERROR: vswhere.exe not found. Install "Visual Studio 2022" with the "Desktop development with C++" workload.
    exit /b 1
)
set "VSINSTALL="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (
    echo [build] ERROR: no MSVC C++ toolchain found.
    exit /b 1
)
rem The Visual Studio generator finds MSVC and the CUDA MSBuild rules itself, so no vcvars environment
rem is needed (vcvars64 is fragile when the calling PATH has entries with parentheses).

where cmake >nul 2>nul
if errorlevel 1 (
    if exist "%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" (
        set "PATH=%VSINSTALL%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;!PATH!"
    ) else (
        echo [build] CMake not found, installing with winget...
        winget install --id Kitware.CMake -e --accept-source-agreements --accept-package-agreements
        set "PATH=%ProgramFiles%\CMake\bin;!PATH!"
        where cmake >nul 2>nul || (echo [build] ERROR: CMake install failed. & exit /b 1)
    )
)

if not defined CUDA_PATH (
    echo [build] ERROR: CUDA_PATH is not set. Install the NVIDIA CUDA Toolkit.
    exit /b 1
)
where nvcc >nul 2>nul || set "PATH=%CUDA_PATH%\bin;!PATH!"

rem ---- 2. Third-party sources -------------------------------------------------
if not exist "third_party" mkdir third_party

rem FFmpeg: pinned LGPL shared build (headers, import libraries, DLLs). Always the one below, never
rem the system installation, so the package is reproducible and self-contained.
set "FFMPEG_DIR=%~dp0third_party\ffmpeg"
if not exist "%FFMPEG_DIR%\include\libavformat\avformat.h" (
    echo [build] Downloading FFmpeg %FFMPEG_TAG%...
    curl.exe -L --fail -o third_party\ffmpeg.zip "%FFMPEG_URL%" || (echo [build] ERROR: FFmpeg download failed. & exit /b 1)
    if exist third_party\ffmpeg-tmp rmdir /s /q third_party\ffmpeg-tmp
    "%TAR%" -xf third_party\ffmpeg.zip -C third_party || (echo [build] ERROR: FFmpeg extraction failed. & exit /b 1)
    if exist "%FFMPEG_DIR%" rmdir /s /q "%FFMPEG_DIR%"
    ren "third_party\%FFMPEG_FOLDER%" ffmpeg || (echo [build] ERROR: could not place FFmpeg. & exit /b 1)
    del /q third_party\ffmpeg.zip
)
if not exist "%FFMPEG_DIR%\include\libavformat\avformat.h" (
    echo [build] ERROR: FFmpeg headers missing in "%FFMPEG_DIR%".
    exit /b 1
)

if not exist "third_party\imgui\imgui.cpp" (
    echo [build] Downloading Dear ImGui %IMGUI_VER%...
    curl.exe -L --fail -o third_party\imgui.zip "%IMGUI_URL%" || (echo [build] ERROR: download failed. & exit /b 1)
    "%TAR%" -xf third_party\imgui.zip -C third_party || (echo [build] ERROR: extraction failed. & exit /b 1)
    if exist third_party\imgui rmdir /s /q third_party\imgui
    ren "third_party\imgui-%IMGUI_VER:~1%" imgui || (echo [build] ERROR: could not rename ImGui folder. & exit /b 1)
    del /q third_party\imgui.zip
)

if not exist "third_party\openjpeg-%OPJ_VER%\CMakeLists.txt" (
    echo [build] Downloading OpenJPEG %OPJ_VER%...
    curl.exe -L --fail -o third_party\openjpeg.zip "%OPJ_URL%" || (echo [build] ERROR: download failed. & exit /b 1)
    "%TAR%" -xf third_party\openjpeg.zip -C third_party || (echo [build] ERROR: extraction failed. & exit /b 1)
    del /q third_party\openjpeg.zip
)

if not exist "third_party\expat\CMakeLists.txt" (
    echo [build] Downloading expat %EXPAT_TAG%...
    curl.exe -L --fail -o third_party\expat.zip "%EXPAT_URL%" || (echo [build] ERROR: download failed. & exit /b 1)
    if exist third_party\expat_tmp rmdir /s /q third_party\expat_tmp
    "%TAR%" -xf third_party\expat.zip -C third_party || (echo [build] ERROR: extraction failed. & exit /b 1)
    move "third_party\libexpat-%EXPAT_TAG%\expat" third_party\expat >nul || (echo [build] ERROR: could not place expat. & exit /b 1)
    rmdir /s /q "third_party\libexpat-%EXPAT_TAG%"
    del /q third_party\expat.zip
)

rem Our changes to downloaded libraries (copy keeps the date of the patched file, so nothing is rebuilt needlessly).
copy /y "patches\openjpeg\t1.c" "third_party\openjpeg-%OPJ_VER%\src\lib\openjp2\t1.c" >nul || (echo [build] ERROR: could not patch OpenJPEG. & exit /b 1)

rem nvJPEG2000 (NVIDIA): JPEG 2000 encode/decode on the GPU. Free, redistributable, closed source; fetched from NVIDIA's
rem redistributable server like FFmpeg. If it cannot be fetched the program still builds and uses the CPU codec.
set "NVJ_VER=0.12.0.58"
set "NVJ_CUDA=cuda12"
echo %CUDA_PATH% | findstr /i "v13" >nul && set "NVJ_CUDA=cuda13"
if "%NVJ_CUDA%"=="cuda13" (set "NVJ_SHA=5b997b560a03a176b4ac0c76a8f3debfc770e948abf9926ed9a30b845a7c5d50") else (set "NVJ_SHA=8a4dc41d951f9d0503a97442d5ba661ca516668501349713e6c880a93a591b5f")
set "NVJ_URL=https://developer.download.nvidia.com/compute/nvjpeg2000/redist/libnvjpeg_2k/windows-x86_64/libnvjpeg_2k-windows-x86_64-%NVJ_VER%_%NVJ_CUDA%-archive.zip"
if not exist "third_party\nvjpeg2k\include\nvjpeg2k.h" (
    echo [build] Downloading nvJPEG2000 %NVJ_VER% for %NVJ_CUDA%...
    curl.exe -L --fail -o third_party\nvjpeg2k.zip "%NVJ_URL%" || echo [build] WARNING: nvJPEG2000 download failed, JPEG 2000 will run on the CPU.
    if exist third_party\nvjpeg2k.zip (
        set "NVJ_GOT="
        for /f "skip=1 delims=" %%H in ('certutil -hashfile third_party\nvjpeg2k.zip SHA256') do if not defined NVJ_GOT set "NVJ_GOT=%%H"
        set "NVJ_GOT=!NVJ_GOT: =!"
        if /i "!NVJ_GOT!"=="!NVJ_SHA!" (
            "%TAR%" -xf third_party\nvjpeg2k.zip -C third_party
            ren "third_party\libnvjpeg_2k-windows-x86_64-%NVJ_VER%_%NVJ_CUDA%-archive" nvjpeg2k
        ) else (
            echo [build] WARNING: nvJPEG2000 checksum mismatch, the file was discarded. JPEG 2000 will run on the CPU.
        )
        del /q third_party\nvjpeg2k.zip
    )
)

rem ---- 3. Configure and build -------------------------------------------------
echo [build] Configuring (%BUILD_TYPE%)...
cmake -S . -B "%BUILD_DIR%" -G "Visual Studio 17 2022" -A x64 -DFFMPEG_DIR="%FFMPEG_DIR%" || (echo [build] ERROR: configure failed. & exit /b 1)
echo [build] Compiling...
cmake --build "%BUILD_DIR%" --config %BUILD_TYPE% --parallel || (echo [build] ERROR: compilation failed. & exit /b 1)
if not exist "%BUILD_DIR%\%BUILD_TYPE%\WinDCP.exe" (
    echo [build] ERROR: WinDCP.exe was not produced.
    exit /b 1
)
echo [build] OK: %BUILD_DIR%\%BUILD_TYPE%\WinDCP.exe

if not defined RELEASE exit /b 0

rem ---- 4. Release: self-contained folder + zip -------------------------------
set "PKG=WinDCP-%VERSION%-win-x64"
set "OUT=dist\%PKG%"
if exist "dist\%PKG%" rmdir /s /q "dist\%PKG%"
if exist "dist\%PKG%.zip" del /q "dist\%PKG%.zip"
mkdir "%OUT%" || exit /b 1
copy /y "%BUILD_DIR%\%BUILD_TYPE%\WinDCP.exe" "%OUT%\" >nul || exit /b 1
copy /y "%BUILD_DIR%\%BUILD_TYPE%\WinDCPPlayer.exe" "%OUT%\" >nul || exit /b 1
copy /y "%BUILD_DIR%\%BUILD_TYPE%\WinDCPVerifier.exe" "%OUT%\" >nul || exit /b 1
rem FFmpeg runtime DLLs (LGPL shared build) so the package needs nothing installed.
for %%D in ("%FFMPEG_DIR%\bin\*.dll") do copy /y "%%~D" "%OUT%\" >nul
copy /y "%FFMPEG_DIR%\LICENSE.txt" "%OUT%\FFMPEG-LICENSE.txt" >nul 2>nul
if exist "third_party\nvjpeg2k\bin\nvjpeg2k_0.dll" (
    copy /y "third_party\nvjpeg2k\bin\nvjpeg2k_0.dll" "%OUT%\" >nul
    copy /y "third_party\nvjpeg2k\LICENSE" "%OUT%\NVJPEG2K-LICENSE.txt" >nul
)
copy /y README.md "%OUT%\" >nul 2>nul
copy /y README.es.md "%OUT%\" >nul || exit /b 1
mkdir "%OUT%\licenses" || exit /b 1
copy /y "third_party\asdcplib\COPYING" "%OUT%\licenses\asdcplib.txt" >nul || exit /b 1
copy /y "third_party\openjpeg-2.5.3\LICENSE" "%OUT%\licenses\openjpeg.txt" >nul || exit /b 1
copy /y "third_party\expat\COPYING" "%OUT%\licenses\expat.txt" >nul || exit /b 1
copy /y "third_party\imgui\LICENSE.txt" "%OUT%\licenses\dear-imgui.txt" >nul || exit /b 1
copy /y "third_party\freesurround\README.md" "%OUT%\licenses\freesurround.txt" >nul || exit /b 1
copy /y "third_party\freesurround\LICENSE-kissfft.txt" "%OUT%\licenses\kissfft.txt" >nul || exit /b 1
copy /y "res\fonts\LiberationSans-LICENSE.txt" "%OUT%\licenses\liberation-fonts.txt" >nul || exit /b 1
copy /y res\windcp.ico "%OUT%\WinDCP.ico" >nul || exit /b 1
copy /y LICENSE "%OUT%\LICENSE" >nul || exit /b 1
copy /y NOTICE.md "%OUT%\" >nul || exit /b 1
copy /y "%CUDA_PATH%\EULA.txt" "%OUT%\CUDA-EULA.txt" >nul || (echo [build] ERROR: CUDA EULA not found. & exit /b 1)
"%TAR%" -a -c -f "dist\%PKG%.zip" -C dist "%PKG%" || (echo [build] ERROR: zip failed. & exit /b 1)
echo [build] Release: dist\%PKG%.zip
exit /b 0
