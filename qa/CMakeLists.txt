cmake_minimum_required(VERSION 3.24)
project(PaDeskInteractionTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(BUILD_TESTING OFF)
set(PADESK_RTC OFF CACHE BOOL "Run local integration without any external STUN service")
find_package(Qt6 6.6 REQUIRED COMPONENTS Test Widgets Qml Quick QuickControls2 Svg GuiPrivate)
set(app "${CMAKE_CURRENT_LIST_DIR}/../desktop")
add_subdirectory("${app}" app EXCLUDE_FROM_ALL)

add_executable(padesk_ui_qa ui.cpp)
target_link_libraries(padesk_ui_qa PRIVATE deskcore Qt6::Quick Qt6::Qml Qt6::QuickControls2 Qt6::Svg Qt6::Test Qt6::GuiPrivate)
padesk_target(padesk_ui_qa)
if(WIN32 AND PADESK_RTC AND PADESK_RTC_ROOT)
    # Imported targets created in the desktop subdirectory are directory-scoped.
    # Load the same package in this scope so the native QA executable is runnable.
    find_package(LibDataChannel CONFIG REQUIRED PATHS "${PADESK_RTC_ROOT}" NO_DEFAULT_PATH)
    add_custom_command(TARGET padesk_ui_qa POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "$<TARGET_FILE:LibDataChannel::LibDataChannel>" "$<TARGET_FILE_DIR:padesk_ui_qa>")
endif()
file(GLOB_RECURSE resources CONFIGURE_DEPENDS
    "${app}/qml/*.qml" "${app}/qml/*.js" "${app}/qml/qmldir")
list(APPEND resources "${app}/assets/harbor.svg" "${app}/assets/padesk.svg")
qt_add_resources(padesk_ui_qa "test_ui" PREFIX "/" BASE "${app}" FILES ${resources})
enable_testing()
add_test(NAME padesk_interaction COMMAND padesk_ui_qa)
set_tests_properties(padesk_interaction PROPERTIES TIMEOUT 540)
