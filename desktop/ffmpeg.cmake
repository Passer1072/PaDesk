# Optional Linux H.264 viewer. Prefer the same FFmpeg libraries Qt Multimedia
# ships; mixing two ABIs in one process is not a supported configuration.
if(UNIX AND NOT APPLE)
    option(PADESK_FFMPEG "Enable the native H.264 decoder on Linux" ON)
    set(PADESK_FFMPEG_ROOT "" CACHE PATH "Optional FFmpeg development prefix")
    if(PADESK_FFMPEG)
        get_filename_component(_qt_lib "${Qt6_DIR}/../.." ABSOLUTE)
        find_path(PADESK_AV_INCLUDE libavcodec/avcodec.h
            HINTS "${PADESK_FFMPEG_ROOT}/include" "${PADESK_RTC_ROOT}/include")
        find_library(PADESK_AV_CODEC NAMES avcodec
            HINTS "${_qt_lib}" "${PADESK_FFMPEG_ROOT}/lib")
        find_library(PADESK_AV_UTIL NAMES avutil
            HINTS "${_qt_lib}" "${PADESK_FFMPEG_ROOT}/lib")
        if(PADESK_AV_INCLUDE AND PADESK_AV_CODEC AND PADESK_AV_UTIL AND
           EXISTS "${PADESK_AV_INCLUDE}/libavutil/avconfig.h")
            target_sources(deskcore PRIVATE src/video_ffmpeg.cpp)
            target_compile_definitions(deskcore PUBLIC PADESK_HAS_AVCODEC=1)
            target_include_directories(deskcore PRIVATE "${PADESK_AV_INCLUDE}")
            target_link_libraries(deskcore PRIVATE "${PADESK_AV_CODEC}" "${PADESK_AV_UTIL}")
            # Qt's OpenSSL stub does not export the versioned RAND_bytes used by
            # some Linux FFmpeg packages. Keep the system OpenSSL 3 provider live.
            if(EXISTS "${_qt_lib}/libQt6FFmpegStub-crypto.so.3")
                find_library(PADESK_AV_CRYPTO NAMES libcrypto.so.3)
                if(PADESK_AV_CRYPTO)
                    target_link_libraries(deskcore PRIVATE "-Wl,--push-state,--no-as-needed"
                        "${PADESK_AV_CRYPTO}" "-Wl,--pop-state")
                endif()
            endif()
            if(BUILD_TESTING)
                add_executable(video_decode tests/test_video_decode.cpp)
                target_link_libraries(video_decode PRIVATE deskcore)
                padesk_target(video_decode)
            endif()
            message(STATUS "PaDesk optional H.264 receiver with ${PADESK_AV_CODEC}")
        else()
            message(STATUS "FFmpeg development kit unavailable, using negotiated JPEG fallback")
        endif()
    endif()
endif()
