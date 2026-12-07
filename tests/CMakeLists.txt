# Use FetchContent to get Google Test
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG        v1.17.0
)

# For Windows: Prevent overriding the parent project's compiler/linker settings
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# av2_add_test(<target> <ctest name> SOURCES ... [LIBS ...] [INCLUDES ...])
# Builds a gtest executable with the shared include paths, C++17 and warning flags.
function(av2_add_test target ctest_name)
  cmake_parse_arguments(T "" "" "SOURCES;LIBS;INCLUDES" ${ARGN})
  add_executable(${target} ${T_SOURCES})
  target_link_libraries(${target} PRIVATE av2_obu gtest_main gtest ${T_LIBS})
  target_include_directories(${target} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
    ${T_INCLUDES}
  )
  target_compile_options(${target} PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
  set_property(TARGET ${target} PROPERTY CXX_STANDARD 17)
  set_property(TARGET ${target} PROPERTY CXX_STANDARD_REQUIRED ON)
  add_test(NAME ${ctest_name} COMMAND ${target})
endfunction()

av2_add_test(test_tile_grid TileGridTests SOURCES core/test_tile_grid.cpp)
av2_add_test(test_ref_state RefStateTests SOURCES core/test_ref_state.cpp)
av2_add_test(test_frame_header_layout FrameHeaderLayoutTests
  SOURCES core/test_frame_header_layout.cpp)
av2_add_test(test_obu_parser OBUParserTests SOURCES core/test_obu_parser.cpp)

if(BUILD_CONTAINER_TOOLS)
  av2_add_test(test_av2_isobmff AV2ISOBMFFTests
    SOURCES core/test_av2_isobmff.cpp
    LIBS av2_mux_impl av2_demux_impl libisomediafile
    INCLUDES ${CMAKE_SOURCE_DIR}/apps/av2_mux ${CMAKE_SOURCE_DIR}/apps/av2_demux)
endif()

if(BUILD_ENCRYPTION_TOOLS)
  av2_add_test(test_subsample_mapper SubsampleMapperTests
    SOURCES core/test_subsample_mapper.cpp LIBS av2_cenc)
  av2_add_test(test_cbcs_cipher CbcsCipherTests
    SOURCES core/test_cbcs_cipher.cpp LIBS av2_cenc)
  av2_add_test(test_sample_spans SampleSpansTests
    SOURCES core/test_sample_spans.cpp LIBS av2_cenc)
  av2_add_test(test_sample_encryptor SampleEncryptorTests
    SOURCES core/test_sample_encryptor.cpp LIBS av2_cenc)
  av2_add_test(test_sample_decryptor SampleDecryptorTests
    SOURCES core/test_sample_decryptor.cpp LIBS av2_cenc)
  # Real-stream cbcs validation; a case is skipped, with its reason, when AV2_CONTENT_DIR does not
  # hold its stream.
  av2_add_test(test_cenc_content CencContentTests
    SOURCES core/test_cenc_content.cpp
    LIBS av2_mux_impl av2_demux_impl av2_cenc libisomediafile)
  av2_add_test(test_mp4_protection Mp4ProtectionTests
    SOURCES core/test_mp4_protection.cpp
    LIBS av2_mux_impl av2_cenc libisomediafile)
  target_compile_definitions(test_mp4_protection PRIVATE
    AV2_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
endif()
