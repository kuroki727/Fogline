cmake_minimum_required(VERSION 3.21)
project(Fogline VERSION 0.2.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Quick QuickControls2 Network Concurrent)
qt_standard_project_setup(REQUIRES 6.5 SUPPORTS_UP_TO 6.8)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(LIBSECRET QUIET IMPORTED_TARGET libsecret-1)
endif()

add_library(fogline_protocol STATIC src/protocols/vless.cpp src/protocols/parser.cpp src/subscriptions/subscription.cpp src/core/config.cpp)
target_include_directories(fogline_protocol PUBLIC src)
target_link_libraries(fogline_protocol PUBLIC Qt6::Core Qt6::Network)

add_library(fogline_runtime STATIC
    src/network/core_manager.cpp src/network/core_manager.hpp src/storage/storage.cpp
    src/subscriptions/manager.cpp src/subscriptions/manager.hpp)
target_link_libraries(fogline_runtime PUBLIC fogline_protocol PRIVATE Qt6::Concurrent)
if(TARGET PkgConfig::LIBSECRET)
    target_link_libraries(fogline_runtime PRIVATE PkgConfig::LIBSECRET)
    target_compile_definitions(fogline_runtime PRIVATE FOGLINE_LIBSECRET)
endif()

qt_add_executable(fogline src/app/main.cpp src/app/controller.cpp src/app/controller.hpp
    src/appearance/theme.cpp src/appearance/theme.hpp)
target_include_directories(fogline PRIVATE src/app src/appearance)
target_compile_definitions(fogline PRIVATE FOGLINE_NAME="${PROJECT_NAME}" FOGLINE_VERSION="${PROJECT_VERSION}-dev")
target_link_libraries(fogline PRIVATE fogline_runtime Qt6::Quick Qt6::QuickControls2 Qt6::Concurrent)
qt_add_qml_module(fogline URI Fogline VERSION 1.0
    QML_FILES qml/Main.qml qml/components/Action.qml qml/components/Field.qml
    RESOURCES resources/palettes/themes.json
)
install(TARGETS fogline RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    qt_add_executable(protocol_tests tests/protocol_tests.cpp)
    target_link_libraries(protocol_tests PRIVATE fogline_protocol Qt6::Test)
    add_test(NAME protocol_tests COMMAND protocol_tests)
    qt_add_executable(subscription_tests tests/subscription_tests.cpp)
    target_link_libraries(subscription_tests PRIVATE fogline_runtime Qt6::Test)
    add_test(NAME subscription_tests COMMAND subscription_tests)
    qt_add_executable(core_manager_tests tests/core_manager_tests.cpp)
    target_link_libraries(core_manager_tests PRIVATE fogline_runtime Qt6::Test)
    add_test(NAME core_manager_tests COMMAND core_manager_tests)
    set_tests_properties(core_manager_tests PROPERTIES TIMEOUT 90)
endif()
