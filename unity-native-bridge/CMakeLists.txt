cmake_minimum_required(VERSION 3.18)

project(MediaSFUNativeBridge LANGUAGES C CXX)

option(MEDIASFU_UNITY_BRIDGE_BUILD_TESTS "Build unity-native-bridge smoke tests" ON)
set(MEDIASFU_UNITY_BRIDGE_LIBRARY_TYPE "SHARED" CACHE STRING "Library type for MediaSFUNativeBridge (STATIC or SHARED)")
set_property(CACHE MEDIASFU_UNITY_BRIDGE_LIBRARY_TYPE PROPERTY STRINGS SHARED STATIC)
option(MEDIASFU_UNITY_BRIDGE_ENABLE_DESKTOP_BACKEND "Build the real desktop mediasoup/WebRTC backend when desktop dependencies are available" ON)
set(MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR "" CACHE PATH "Full WebRTC source checkout root used by the desktop backend")
set(MEDIASFU_UNITY_DESKTOP_WEBRTC_OUT_DIR "" CACHE PATH "Full WebRTC output directory used by the desktop backend final link")
set(MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_SOURCE_DIR "" CACHE PATH "libmediasoupclient source root used by the desktop backend")
set(MEDIASFU_UNITY_DESKTOP_WEBRTC_LIBRARY "" CACHE FILEPATH "Desktop libwebrtc library path")
set(MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_LIBRARY "" CACHE FILEPATH "Desktop libmediasoupclient library path")
set(MEDIASFU_UNITY_DESKTOP_SDPTRANSFORM_LIBRARY "" CACHE FILEPATH "Desktop libsdptransform library path")
# How the Windows desktop backend handles H264. mediafoundation: the decoder
# and encoder that ship with Windows (hardware encoder first, then the
# Microsoft software encoder); build libwebrtc with rtc_use_h264=false. ffmpeg:
# libwebrtc's FFmpeg decoder; build libwebrtc with rtc_use_h264=true,
# proprietary_codecs=true and ffmpeg_branding="Chrome". none: no H264 receive.
set(MEDIASFU_UNITY_DESKTOP_H264_DECODER "mediafoundation" CACHE STRING "Windows desktop H264 decoder: mediafoundation, ffmpeg or none")
set_property(CACHE MEDIASFU_UNITY_DESKTOP_H264_DECODER PROPERTY STRINGS mediafoundation ffmpeg none)

add_library(MediaSFUNativeBridge ${MEDIASFU_UNITY_BRIDGE_LIBRARY_TYPE}
    src/MediaSfuUnityOperationBackend.c
    src/MediaSfuUnityBridgeStub.c
)

if(ANDROID)
    target_sources(MediaSFUNativeBridge PRIVATE
        src/MediaSfuUnityAndroidJniBackend.c
    )
endif()

target_include_directories(MediaSFUNativeBridge
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_definitions(MediaSFUNativeBridge
    PRIVATE
        MEDIASFU_UNITY_BRIDGE_EXPORTS
)

set_target_properties(MediaSFUNativeBridge PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    OUTPUT_NAME MediaSFUNativeBridge
)

if(MEDIASFU_UNITY_BRIDGE_ENABLE_DESKTOP_BACKEND AND
   WIN32 AND
   EXISTS "${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}" AND
   EXISTS "${MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_SOURCE_DIR}" AND
   EXISTS "${MEDIASFU_UNITY_DESKTOP_WEBRTC_LIBRARY}" AND
   EXISTS "${MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_LIBRARY}" AND
   EXISTS "${MEDIASFU_UNITY_DESKTOP_SDPTRANSFORM_LIBRARY}")
    target_sources(MediaSFUNativeBridge PRIVATE
        src/MediaSfuUnityDesktopBackend.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/webrtc_test/test/test_video_capturer.cc
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/webrtc_test/test/vcm_capturer.cc
        ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}/pc/test/fake_audio_capture_module.cc
    )

    target_include_directories(MediaSFUNativeBridge
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/third_party/webrtc_test
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}/third_party/abseil-cpp
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}/buildtools/third_party/libc++
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}/buildtools/third_party/libc++/trunk/include
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_SOURCE_DIR}/third_party/libyuv/include
            ${MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_SOURCE_DIR}/include
            ${MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_SOURCE_DIR}/deps/libsdptransform/include
    )

    target_compile_definitions(MediaSFUNativeBridge
        PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
            UNICODE
            _UNICODE
            _HAS_NODISCARD
            _LIBCPP_ABI_UNSTABLE
            _LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS
            _LIBCPP_ENABLE_NODISCARD
            _LIBCPP_NO_AUTO_LINK
            __STD_C
            _CRT_RAND_S
            _CRT_SECURE_NO_DEPRECATE
            _SCL_SECURE_NO_DEPRECATE
            _ATL_NO_OPENGL
            _SECURE_ATL
            WEBRTC_WIN
            WEBRTC_LIBRARY_IMPL
            WEBRTC_ENABLE_PROTOBUF=1
            WEBRTC_INCLUDE_INTERNAL_AUDIO_DEVICE
            WEBRTC_HAVE_SCTP
            RTC_ENABLE_VP9
            RTC_ENABLE_WIN_WGC
            WEBRTC_NON_STATIC_TRACE_EVENT_HANDLERS=0
            WEBRTC_ENABLE_AVX2
            ABSL_ALLOCATOR_NOTHROW=1
            DYNAMIC_ANNOTATIONS_ENABLED=0
            PSAPI_VERSION=2
            CERT_CHAIN_PARA_HAS_EXTRA_FIELDS
            WINAPI_FAMILY=WINAPI_FAMILY_DESKTOP_APP
            NTDDI_VERSION=NTDDI_WIN10_VB
            _WIN32_WINNT=0x0A00
            WINVER=0x0A00
            NVALGRIND
    )

    if(MEDIASFU_UNITY_DESKTOP_H264_DECODER STREQUAL "mediafoundation")
        target_sources(MediaSFUNativeBridge PRIVATE
            src/MediaSfuUnityMfCommon.cpp
            src/MediaSfuUnityMfH264Decoder.cpp
            src/MediaSfuUnityMfH264Encoder.cpp)
        target_compile_definitions(MediaSFUNativeBridge PRIVATE MEDIASFU_UNITY_MF_H264)
    elseif(MEDIASFU_UNITY_DESKTOP_H264_DECODER STREQUAL "ffmpeg")
        target_compile_definitions(MediaSFUNativeBridge PRIVATE WEBRTC_USE_H264)
    elseif(NOT MEDIASFU_UNITY_DESKTOP_H264_DECODER STREQUAL "none")
        message(FATAL_ERROR "MEDIASFU_UNITY_DESKTOP_H264_DECODER must be mediafoundation, ffmpeg or none")
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(MediaSFUNativeBridge
            PRIVATE
                /MT
                /bigobj
                /utf-8
                /Zc:twoPhase
                /Zc:sizedDealloc-
                /wd4577
        )
    endif()

    if(EXISTS "${MEDIASFU_UNITY_DESKTOP_WEBRTC_OUT_DIR}")
        file(GLOB_RECURSE MEDIASFU_UNITY_DESKTOP_WEBRTC_EXTRA_LIBS
            "${MEDIASFU_UNITY_DESKTOP_WEBRTC_OUT_DIR}/obj/*.lib")
        file(GLOB_RECURSE MEDIASFU_UNITY_DESKTOP_WEBRTC_LIBCXX_OBJECTS
            "${MEDIASFU_UNITY_DESKTOP_WEBRTC_OUT_DIR}/obj/buildtools/third_party/libc++/libc++/*.obj")

        target_link_libraries(MediaSFUNativeBridge
            PRIVATE
                ${MEDIASFU_UNITY_DESKTOP_WEBRTC_EXTRA_LIBS}
                ${MEDIASFU_UNITY_DESKTOP_WEBRTC_LIBCXX_OBJECTS}
        )
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_link_options(MediaSFUNativeBridge
            PRIVATE
                /nodefaultlib:c++.lib
                /nodefaultlib:c++abi.lib
                /nodefaultlib:libc++.lib
                /nodefaultlib:libc++abi.lib
        )
    endif()

    target_link_libraries(MediaSFUNativeBridge
        PRIVATE
            ${MEDIASFU_UNITY_DESKTOP_MEDIASOUPCLIENT_LIBRARY}
            ${MEDIASFU_UNITY_DESKTOP_SDPTRANSFORM_LIBRARY}
            ${MEDIASFU_UNITY_DESKTOP_WEBRTC_LIBRARY}
            libcpmt
            dmoguids
            msdmo
            wmcodecdspuuid
            strmiids
            amstrmid
            secur32
            iphlpapi
            winmm
            ws2_32
            crypt32
            shcore
            ole32
    )
endif()

if(MEDIASFU_UNITY_BRIDGE_BUILD_TESTS)
    enable_testing()

    add_executable(MediaSFUNativeBridgeOperationBackendSmokeTest
        tests/MediaSfuUnityOperationBackendSmokeTest.c
    )

    target_include_directories(MediaSFUNativeBridgeOperationBackendSmokeTest
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )

    target_link_libraries(MediaSFUNativeBridgeOperationBackendSmokeTest
        PRIVATE
            MediaSFUNativeBridge
    )

    set_target_properties(MediaSFUNativeBridgeOperationBackendSmokeTest PROPERTIES
        BUILD_RPATH $<TARGET_FILE_DIR:MediaSFUNativeBridge>
    )

    add_test(
        NAME MediaSFUNativeBridgeOperationBackendSmokeTest
        COMMAND MediaSFUNativeBridgeOperationBackendSmokeTest
    )
endif()
