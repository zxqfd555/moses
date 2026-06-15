enable_testing()
find_package(GTest REQUIRED)

# Sanitizers are applied to the test binary unconditionally, exactly like proust.
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set(SANITIZER_FLAGS
        -fsanitize=address,undefined,leak
        -fno-omit-frame-pointer
        -fsanitize-address-use-after-scope
    )
endif()

# Pick up every test_*.cpp without editing this file.
file(GLOB MOSES_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/test_*.cpp)

add_executable(tests ${MOSES_TEST_SOURCES})

if (CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(tests PRIVATE ${SANITIZER_FLAGS})
    target_link_options(tests PRIVATE ${SANITIZER_FLAGS})
endif()

target_link_libraries(tests PRIVATE moses_lib GTest::gtest GTest::gtest_main)
target_include_directories(tests PRIVATE ${CMAKE_SOURCE_DIR}/include)

# Lets tests locate their fixture files (committed JSON samples) at runtime.
target_compile_definitions(tests PRIVATE MOSES_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

include(GoogleTest)
gtest_discover_tests(tests)
