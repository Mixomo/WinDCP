cmake_minimum_required(VERSION 3.24)
project(WinDCP LANGUAGES C CXX CUDA)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_STANDARD 17)
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# RTX 20 / GTX 16 (75, the oldest CUDA 13 compiles for) and newer.
set(CMAKE_CUDA_ARCHITECTURES 75 80 86 89 120)

# Dependencies: build.bat downloads them and passes FFMPEG_DIR (shared FFmpeg build with headers + .lib).
set(FFMPEG_DIR "" CACHE PATH "FFmpeg shared build root (include/, lib/, bin/)")
if(NOT EXISTS "${FFMPEG_DIR}/include/libavformat/avformat.h")
    message(FATAL_ERROR "FFmpeg not found in FFMPEG_DIR='${FFMPEG_DIR}'. Run build.bat with FFMPEG_DIR set.")
endif()
foreach(third imgui openjpeg-2.5.3 expat asdcplib)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${third}")
        message(FATAL_ERROR "third_party/${third} is missing. Run build.bat (it downloads it).")
    endif()
endforeach()

# ---- Third-party: OpenJPEG (JPEG 2000 codec, BSD), expat (XML for asdcplib, MIT) -------------
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build third-party libraries static" FORCE)
set(BUILD_CODEC OFF CACHE BOOL "" FORCE)
set(BUILD_DOC OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_PKGCONFIG_FILES OFF CACHE BOOL "" FORCE)
set(BUILD_THIRDPARTY OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/openjpeg-2.5.3 openjpeg EXCLUDE_FROM_ALL)
set(EXPAT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(EXPAT_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(EXPAT_SHARED_LIBS OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/expat expat EXCLUDE_FROM_ALL)

# ---- asdcplib (BSD, John Hurst): MXF + JPEG 2000 + PCM essence writers -----------------------
set(ASDCP_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/asdcplib)
set(ASDCP_SOURCES
    ${ASDCP_DIR}/KM_fileio.cpp ${ASDCP_DIR}/KM_log.cpp ${ASDCP_DIR}/KM_prng.cpp
    ${ASDCP_DIR}/KM_util.cpp ${ASDCP_DIR}/KM_xml.cpp ${ASDCP_DIR}/KM_tai.cpp
    ${ASDCP_DIR}/AS_DCP_AES_bcrypt.cpp ${ASDCP_DIR}/AS_DCP.cpp ${ASDCP_DIR}/AS_DCP_ATMOS.cpp
    ${ASDCP_DIR}/AS_DCP_DCData.cpp ${ASDCP_DIR}/AS_DCP_JP2K.cpp ${ASDCP_DIR}/AS_DCP_MPEG2.cpp
    ${ASDCP_DIR}/AS_DCP_MXF.cpp ${ASDCP_DIR}/AS_DCP_PCM.cpp ${ASDCP_DIR}/AS_DCP_TimedText.cpp
    ${ASDCP_DIR}/AtmosSyncChannel_Generator.cpp ${ASDCP_DIR}/AtmosSyncChannel_Mixer.cpp
    ${ASDCP_DIR}/CRC16.c ${ASDCP_DIR}/DCData_ByteStream_Parser.cpp ${ASDCP_DIR}/DCData_Sequence_Parser.cpp
    ${ASDCP_DIR}/Dict.cpp ${ASDCP_DIR}/h__Reader.cpp ${ASDCP_DIR}/h__Writer.cpp ${ASDCP_DIR}/Index.cpp
    ${ASDCP_DIR}/JP2K_Codestream_Parser.cpp ${ASDCP_DIR}/JP2K.cpp ${ASDCP_DIR}/JP2K_Sequence_Parser.cpp
    ${ASDCP_DIR}/KLV.cpp ${ASDCP_DIR}/Metadata.cpp ${ASDCP_DIR}/MDD.cpp ${ASDCP_DIR}/MPEG2_Parser.cpp
    ${ASDCP_DIR}/MPEG.cpp ${ASDCP_DIR}/MXF.cpp ${ASDCP_DIR}/MXFTypes.cpp ${ASDCP_DIR}/PCM_Parser.cpp
    ${ASDCP_DIR}/PCMDataProviders.cpp ${ASDCP_DIR}/PCMParserList.cpp ${ASDCP_DIR}/SyncEncoder.c
    ${ASDCP_DIR}/TimedText_Parser.cpp ${ASDCP_DIR}/UUIDInformation.c ${ASDCP_DIR}/Wav.cpp)
add_library(asdcp STATIC ${ASDCP_SOURCES})
target_include_directories(asdcp PUBLIC ${ASDCP_DIR})
target_compile_definitions(asdcp PRIVATE KM_WIN32 HAVE_EXPAT=1 TTMATH_NOASM=1
    ASDCP_PLATFORM="win32" ASDCP_VERSION="1.8.44" PACKAGE_VERSION="1.8.44" _CRT_SECURE_NO_WARNINGS)
target_link_libraries(asdcp PUBLIC expat)
if(MSVC)
    target_compile_options(asdcp PRIVATE /W0)
endif()

# ---- FreeSurround (GPL-2.0-or-later, Christian Kothe) with KISS FFT (BSD): stereo to surround -------
set(FS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/freesurround)
add_library(freesurround STATIC ${FS_DIR}/freesurround_decoder.cpp ${FS_DIR}/channelmaps.cpp ${FS_DIR}/kiss_fft.c ${FS_DIR}/kiss_fftr.c)
target_include_directories(freesurround PUBLIC ${FS_DIR})
target_compile_definitions(freesurround PUBLIC kiss_fft_scalar=double)
if(MSVC)
    target_compile_options(freesurround PRIVATE /W0)
endif()

# ---- FFmpeg (LGPL shared build, DLLs shipped next to WinDCP.exe) -----------------------------
add_library(ffmpeg INTERFACE)
target_include_directories(ffmpeg INTERFACE ${FFMPEG_DIR}/include)
target_link_libraries(ffmpeg INTERFACE
    ${FFMPEG_DIR}/lib/avformat.lib ${FFMPEG_DIR}/lib/avcodec.lib
    ${FFMPEG_DIR}/lib/avutil.lib ${FFMPEG_DIR}/lib/avfilter.lib ${FFMPEG_DIR}/lib/swscale.lib ${FFMPEG_DIR}/lib/swresample.lib)

# ---- Application -------------------------------------------------------------------------------
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui)
set(WINDCP_SOURCES
    src/main.cpp
    src/ui.cpp
    src/fluent.cpp
    src/i18n.cpp
    src/media_source.cpp
    src/ts_timeline.cpp
    src/gpu_convert.cu
    src/j2k_encoder.cpp
    src/dcp_package.cpp
    src/conversion_job.cpp
    src/encode_pool.cpp
    src/preview.cpp
    src/settings.cpp
    src/subtitles.cpp
    src/audio_tools.cpp
    src/audio_level.cpp src/monitor_sound.cpp src/sub_raster.cpp src/speakers.cpp src/sounds.cpp
    src/ltrt_decoder.cpp
    src/project.cpp
    src/verify.cpp
    src/dcp_info.cpp
    src/dcp_tools.cpp
    src/dcp_export.cpp
    src/scope.cpp
    src/live_preview.cpp
    src/color_lut.cpp
    src/crypto_dcp.cpp
    src/xml_tree.cpp
    src/gpu_j2k.cpp
    src/j2k_tileparts.cpp
    src/dcp_player.cpp
    src/fullscreen.cpp
    src/sign_language.cpp
    src/xyz_display.cpp
    src/util.cpp
    src/tips.cpp
    src/layout_check.cpp
    src/windcp.rc
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_win32.cpp
    ${IMGUI_DIR}/backends/imgui_impl_dx11.cpp
)

# WinDCP (converter) and WinDCPPlayer (only the DCP player) come from the same sources.
find_package(CUDAToolkit REQUIRED)
file(GLOB WINDCP_FFMPEG_DLLS ${FFMPEG_DIR}/bin/*.dll)
set(NVJ2K_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/nvjpeg2k)
foreach(app WinDCP WinDCPPlayer WinDCPVerifier)
    add_executable(${app} WIN32 ${WINDCP_SOURCES})
    set_target_properties(${app} PROPERTIES OUTPUT_NAME ${app} CUDA_SEPARABLE_COMPILATION OFF
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/$<CONFIG>)
    target_include_directories(${app} PRIVATE src ${IMGUI_DIR} ${IMGUI_DIR}/backends
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/openjpeg-2.5.3/src/lib/openjp2 ${CMAKE_BINARY_DIR}/openjpeg/src/lib/openjp2
        ${ASDCP_DIR})
    target_compile_definitions(${app} PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX KM_WIN32 HAVE_EXPAT=1 TTMATH_NOASM=1 _CRT_SECURE_NO_WARNINGS OPJ_STATIC IMGUI_ENABLE_TEST_ENGINE)
    target_link_libraries(${app} PRIVATE asdcp expat openjp2 freesurround ffmpeg CUDA::cudart_static
        d3d11 dxgi d3dcompiler dwmapi comctl32 comdlg32 shell32 ole32 uuid rpcrt4 bcrypt crypt32 user32 gdi32 winmm normaliz windowscodecs)
    target_link_libraries(${app} PRIVATE CUDA::cudart_static)
    if(MSVC)
        target_compile_options(${app} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4 /permissive- /utf-8 /EHsc /wd4100 /wd4505>)
    endif()

    # Copy the FFmpeg DLLs next to the executable so the build runs without a PATH change.
    add_custom_command(TARGET ${app} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${WINDCP_FFMPEG_DLLS} $<TARGET_FILE_DIR:${app}>)

    # ---- nvJPEG2000 (NVIDIA): JPEG 2000 encode/decode on the GPU. Optional: without it the CPU codec (OpenJPEG) is used. ----
    if(EXISTS ${NVJ2K_DIR}/include/nvjpeg2k.h)
        message(STATUS "nvJPEG2000 found: GPU JPEG 2000 enabled")
        target_compile_definitions(${app} PRIVATE WINDCP_NVJPEG2K)
        target_include_directories(${app} PRIVATE ${NVJ2K_DIR}/include)
        target_link_libraries(${app} PRIVATE ${NVJ2K_DIR}/lib/nvjpeg2k.lib delayimp)
        target_link_options(${app} PRIVATE /DELAYLOAD:nvjpeg2k_0.dll)
        add_custom_command(TARGET ${app} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${NVJ2K_DIR}/bin/nvjpeg2k_0.dll $<TARGET_FILE_DIR:${app}>)
    else()
        message(STATUS "nvJPEG2000 not found in third_party/nvjpeg2k: JPEG 2000 will run on the CPU")
    endif()
endforeach()
target_compile_definitions(WinDCPPlayer PRIVATE WINDCP_PLAYER)
target_compile_definitions(WinDCPVerifier PRIVATE WINDCP_VERIFIER)
