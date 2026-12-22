if (COVERAGE)
    add_compile_options(--coverage -O0)
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} --coverage")
endif ()

# this is probably only needed for gcc 8. once that's gone, try again without
# this.
if ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "GNU")
    set(CXX_FS_LIB "stdc++fs")
endif()

add_executable(Test
        AuUnitTests.cpp AuEncoderTests.cpp
        AuDecoderTests.cpp AuDecoderTestCases.cpp
        AuMagicTest.cpp NumericPatternTest.cpp DoubleEncodingTest.cpp
        HelpersTest.cpp TimestampPatternTest.cpp ZstdTests.cpp
        CpuAffinityTests.cpp BinaryTest.cpp Utf8Test.cpp
        ../src/ZstdSeekable.cpp ../src/Zindex.cpp ../src/CpuAffinity.cpp)
target_compile_options(Test PRIVATE ${AU_CXX_FLAGS})
target_link_libraries(Test libau gtest gtest_main gmock pthread ${CXX_FS_LIB}
        ${ZLIB_LIBRARIES} re2::re2 zstd_seekable)
au_enable_sanitizers(Test)
add_test(NAME Tests
        COMMAND Test
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
file(COPY cases DESTINATION ${CMAKE_CURRENT_BINARY_DIR})

add_custom_target(unittest Test
        COMMENT "Running unit tests\n\n"
        VERBATIM
        )
