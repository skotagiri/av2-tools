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

# Core tests
add_executable(test_obu_parser
  core/test_obu_parser.cpp
)

# Link libraries
target_link_libraries(test_obu_parser
  PRIVATE
    av2_obu
    gtest_main
    gtest
)

# Include directories
target_include_directories(test_obu_parser
  PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)

# Add test to CTest
add_test(NAME OBUParserTests COMMAND test_obu_parser)

# Set C++ standard
set_property(TARGET test_obu_parser PROPERTY CXX_STANDARD 17)
set_property(TARGET test_obu_parser PROPERTY CXX_STANDARD_REQUIRED ON)

# Compiler flags for tests
target_compile_options(test_obu_parser PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
)

if(BUILD_CONTAINER_TOOLS)
  add_executable(test_av2_isobmff
    core/test_av2_isobmff.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/av2_codec_config.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/av2_muxer.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_writer.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mux_strategy.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/display_order_lifter.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/frame_header_helpers.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/colr_info.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mux_log.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/ref_frame_buffer.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_demux/av2_demuxer.cpp
  )

  target_link_libraries(test_av2_isobmff
    PRIVATE
      av2_obu
      libisomediafile
      gtest_main
      gtest
  )

  target_include_directories(test_av2_isobmff
    PRIVATE
      ${CMAKE_SOURCE_DIR}/src
      ${CMAKE_SOURCE_DIR}/include
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
      ${CMAKE_SOURCE_DIR}/apps/av2_demux
  )

  add_test(NAME AV2ISOBMFFTests COMMAND test_av2_isobmff)

  set_property(TARGET test_av2_isobmff PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_av2_isobmff PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_av2_isobmff PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
endif()

# Tile layout tests (tile grid / tile group parsing, AVM golden references)
add_executable(test_tile_layout
  core/test_tile_layout.cpp
)
target_link_libraries(test_tile_layout PRIVATE av2_obu gtest_main gtest)
target_include_directories(test_tile_layout PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/include)
target_compile_definitions(test_tile_layout PRIVATE AV2_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
set_property(TARGET test_tile_layout PROPERTY CXX_STANDARD 17)
set_property(TARGET test_tile_layout PROPERTY CXX_STANDARD_REQUIRED ON)
add_test(NAME TileLayoutTests COMMAND test_tile_layout)

# CENC tests (need the container-tool dependencies: mbedTLS)
if(BUILD_CONTAINER_TOOLS)
  add_executable(test_cbcs_cipher core/test_cbcs_cipher.cpp)
  target_link_libraries(test_cbcs_cipher PRIVATE av2_cenc gtest_main gtest)
  set_property(TARGET test_cbcs_cipher PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_cbcs_cipher PROPERTY CXX_STANDARD_REQUIRED ON)
  add_test(NAME CbcsCipherTests COMMAND test_cbcs_cipher)

  add_executable(test_subsample_mapper core/test_subsample_mapper.cpp)
  target_link_libraries(test_subsample_mapper PRIVATE av2_cenc gtest_main gtest)
  set_property(TARGET test_subsample_mapper PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_subsample_mapper PROPERTY CXX_STANDARD_REQUIRED ON)
  add_test(NAME SubsampleMapperTests COMMAND test_subsample_mapper)

  add_executable(test_cenc_boxes core/test_cenc_boxes.cpp)
  target_link_libraries(test_cenc_boxes PRIVATE av2_cenc gtest_main gtest)
  set_property(TARGET test_cenc_boxes PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_cenc_boxes PROPERTY CXX_STANDARD_REQUIRED ON)
  add_test(NAME CencBoxesTests COMMAND test_cenc_boxes)

  add_executable(test_mp4_cenc_edit core/test_mp4_cenc_edit.cpp)
  target_link_libraries(test_mp4_cenc_edit PRIVATE av2_cenc gtest_main gtest)
  set_property(TARGET test_mp4_cenc_edit PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_mp4_cenc_edit PROPERTY CXX_STANDARD_REQUIRED ON)
  add_test(NAME Mp4CencEditTests COMMAND test_mp4_cenc_edit)

  add_test(NAME CencRoundTrip
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/cenc_roundtrip.sh
      $<TARGET_FILE:av2_mux> $<TARGET_FILE:av2_demux> ${CMAKE_SOURCE_DIR}/tests/data)
endif()
