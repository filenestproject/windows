cmake_minimum_required(VERSION 3.25)

project(FileNestWindows VERSION 0.1.0 LANGUAGES CXX)

option(FILENEST_BUILD_TESTS "Build FileNest unit tests" ON)

add_library(filenest_core
    src/cfapi/filename.cpp
    src/cfapi/placeholder_identity.cpp
    src/cfapi/range.cpp
    src/client/filenest_client.cpp
    src/client/http_transport.cpp
    src/client/url.cpp
    src/config/config.cpp
    src/core/error.cpp
    src/core/json.cpp
    src/core/log.cpp
    src/core/utf8.cpp
    src/model/protocol.cpp
)

target_include_directories(filenest_core PUBLIC src)
target_compile_features(filenest_core PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(filenest_core PRIVATE /W4 /WX /permissive- /EHsc /utf-8)
else()
    target_compile_options(filenest_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(WIN32)
    add_executable(filenest
        src/app/main.cpp
        src/cfapi/sync_provider.cpp
        src/client/winhttp_transport.cpp
        src/config/credential_store.cpp
        src/config/windows_config.cpp
        src/core/windows_error.cpp
        src/core/windows_utf.cpp
    )

    target_compile_features(filenest PRIVATE cxx_std_20)
    target_compile_definitions(filenest PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00)
    target_compile_options(filenest PRIVATE /W4 /WX /permissive- /EHsc /utf-8)
    target_link_libraries(filenest PRIVATE filenest_core CldApi Winhttp Advapi32 Shell32 Ole32)
endif()

if(FILENEST_BUILD_TESTS)
    enable_testing()
    add_executable(filenest_tests tests/test_main.cpp)
    target_link_libraries(filenest_tests PRIVATE filenest_core)
    target_compile_features(filenest_tests PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(filenest_tests PRIVATE /W4 /WX /permissive- /EHsc /utf-8)
    else()
        target_compile_options(filenest_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    add_test(NAME filenest_tests COMMAND filenest_tests)
endif()
