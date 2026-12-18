# Optional RTC acceleration. HTTPS-only builds use network/feed.h as well.
target_sources(deskcore PRIVATE src/network/feed.h src/network/blockhash.h src/network/blockhash.cpp)
if(WIN32)
    target_link_libraries(deskcore PRIVATE bcrypt)
endif()
if(TARGET LibDataChannel::LibDataChannel AND PADESK_RTC)
    target_sources(deskcore PRIVATE
        src/network/filelink.cpp src/network/filelink.h
        src/network/iceguard.h
        src/network/peerrelay.cpp src/network/peerrelay.h
    )
    if(BUILD_TESTING)
        add_executable(network_tests src/network/tests.cpp)
        target_link_libraries(network_tests PRIVATE deskcore Qt6::Test)
        padesk_target(network_tests)
        if(WIN32)
            # Node drives this headless, loopback-only client from an isolated fixture.
            add_executable(network_browser EXCLUDE_FROM_ALL src/network/browser_lab.cpp)
            target_link_libraries(network_browser PRIVATE deskcore Qt6::Gui)
            padesk_target(network_browser)
            add_custom_command(TARGET network_browser POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:LibDataChannel::LibDataChannel>" "$<TARGET_FILE_DIR:network_browser>")

            # Synthetic local-only 1/4 GiB restart test. Never part of the app package.
            add_executable(network_large EXCLUDE_FROM_ALL src/network/large.cpp
                src/network/blockhash.cpp src/network/blockhash.h src/crypto.cpp src/crypto.h)
            target_include_directories(network_large PRIVATE src)
            target_link_libraries(network_large PRIVATE
                Qt6::Core Qt6::Network sodium_external crypt32 bcrypt psapi)
            padesk_target(network_large)

            # An operator-only tool. No application settings, production URL or data store.
            # Build explicitly with --target network_lab. Never bundle with the client.
            add_executable(network_lab EXCLUDE_FROM_ALL
                src/network/lab.h src/network/lab.cpp src/network/labrtc.cpp
                src/network/blockhash.cpp src/network/blockhash.h
                src/crypto.cpp src/crypto.h)
            target_include_directories(network_lab PRIVATE src)
            target_compile_definitions(network_lab PRIVATE
                PADESK_LAB_LOCAL_IPV4="${PADESK_LAB_LOCAL_IPV4}"
                PADESK_LAB_PEER_IPV4="${PADESK_LAB_PEER_IPV4}"
                PADESK_LAN_CERT_SHA256="${PADESK_LAN_CERT_SHA256}")
            target_link_libraries(network_lab PRIVATE
                Qt6::Core Qt6::Network sodium_external LibDataChannel::LibDataChannel crypt32 bcrypt)
            padesk_target(network_lab)
            add_custom_command(TARGET network_lab POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:LibDataChannel::LibDataChannel>" "$<TARGET_FILE_DIR:network_lab>")

            add_custom_command(TARGET network_tests POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "$<TARGET_FILE:LibDataChannel::LibDataChannel>" "$<TARGET_FILE_DIR:network_tests>")
        endif()
        add_test(NAME desktop_network COMMAND network_tests)
        set_tests_properties(desktop_network PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software" TIMEOUT 240)
    endif()
endif()
