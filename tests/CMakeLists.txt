if(TARGET gyldan::testing AND GYLDAN_RADIX_MAP_USE_TESTING_SUPPORT)
    add_executable(radix_tests radix_test.cpp runtime_radix_test.cpp look_aside_test.cpp allocation_probe.cpp)
    target_link_libraries(radix_tests PRIVATE gyldan::testing)
    set(extended_tests ON)
    include(CheckCXXSourceCompiles)
    set(CMAKE_CXX_STANDARD 23)
    check_cxx_source_compiles("
        #include <bit>
        #include <type_traits>
        struct Value {
            unsigned word;
            explicit Value(unsigned n) : word(n) {}
            Value(const Value&) = delete;
            Value(Value&&) = delete;
            Value& operator=(const Value&) = default;
        };
        static_assert(std::is_trivially_copyable_v<Value>);
        int main() { const Value value = std::bit_cast<Value>(0U); return static_cast<int>(value.word); }
    " GYLDAN_RADIX_IMMOVABLE_BIT_CAST)
    if(GYLDAN_RADIX_IMMOVABLE_BIT_CAST)
        target_sources(radix_tests PRIVATE immovable_test.cpp)
    else()
        message(STATUS "Compiler limitation: bit_cast of immovable plain values is unavailable; ordinary plain values remain supported")
        add_test(NAME Capability.ImmovableBitCast COMMAND ${CMAKE_COMMAND} -E false)
        set_tests_properties(Capability.ImmovableBitCast PROPERTIES SKIP_RETURN_CODE 1)
    endif()
else()
    message(STATUS "Building standalone model suite: gyldan-base/store and GoogleTest only")
    add_executable(radix_tests minimal_test.cpp)
endif()
target_link_libraries(radix_tests PRIVATE gyldan::radix_map GTest::gtest_main)
if(MSVC)
    target_compile_options(radix_tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus)
else()
    target_compile_options(radix_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Werror)
endif()
include(GoogleTest)
gtest_discover_tests(radix_tests DISCOVERY_MODE PRE_TEST)
if(extended_tests)
    find_package(Threads REQUIRED)
    target_link_libraries(radix_tests PRIVATE Threads::Threads)
    gyldan_check_headers(radix_tests ${PROJECT_SOURCE_DIR})
    gyldan_check_sources(SourceRules ${PROJECT_SOURCE_DIR})
    if(GYLDAN_RADIX_MAP_INSTALL)
        gyldan_check_consumers(${PROJECT_SOURCE_DIR} ${PROJECT_BINARY_DIR})
    endif()
    include(FetchContent)
    FetchContent_GetProperties(googletest)
    add_test(NAME Consumer.without-test-support COMMAND ${CMAKE_COMMAND}
        -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/standalone -DCONFIG=$<CONFIG>
        "-DGENERATOR=${CMAKE_GENERATOR}" "-DGENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
        "-DGENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}" "-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DOSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}" "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}"
        "-DLINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}" "-DDEPENDENCY_ROOT=${GYLDAN_DEPENDENCY_ROOT}"
        "-DGOOGLETEST_SOURCE=${googletest_SOURCE_DIR}"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_standalone.cmake)
    set_tests_properties(Consumer.without-test-support PROPERTIES TIMEOUT 300)
endif()
