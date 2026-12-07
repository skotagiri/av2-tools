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

# Tile grid tests
add_executable(test_tile_grid
  core/test_tile_grid.cpp
)
target_link_libraries(test_tile_grid
  PRIVATE
    av2_obu
    gtest_main
    gtest
)
target_include_directories(test_tile_grid
  PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
add_test(NAME TileGridTests COMMAND test_tile_grid)
set_property(TARGET test_tile_grid PROPERTY CXX_STANDARD 17)
set_property(TARGET test_tile_grid PROPERTY CXX_STANDARD_REQUIRED ON)
target_compile_options(test_tile_grid PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
)

# Reference state tests
add_executable(test_ref_state
  core/test_ref_state.cpp
)
target_link_libraries(test_ref_state
  PRIVATE
    av2_obu
    gtest_main
    gtest
)
target_include_directories(test_ref_state
  PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
add_test(NAME RefStateTests COMMAND test_ref_state)
set_property(TARGET test_ref_state PROPERTY CXX_STANDARD 17)
set_property(TARGET test_ref_state PROPERTY CXX_STANDARD_REQUIRED ON)
target_compile_options(test_ref_state PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
)

# Frame header layout tests
add_executable(test_frame_header_layout
  core/test_frame_header_layout.cpp
)
target_link_libraries(test_frame_header_layout
  PRIVATE
    av2_obu
    gtest_main
    gtest
)
target_include_directories(test_frame_header_layout
  PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/include
)
add_test(NAME FrameHeaderLayoutTests COMMAND test_frame_header_layout)
set_property(TARGET test_frame_header_layout PROPERTY CXX_STANDARD 17)
set_property(TARGET test_frame_header_layout PROPERTY CXX_STANDARD_REQUIRED ON)
target_compile_options(test_frame_header_layout PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
)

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
  )

  target_link_libraries(test_av2_isobmff
    PRIVATE
      av2_demuxer
      av2_cenc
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
  )

  if(BUILD_ENCRYPTION_TOOLS)
    target_sources(test_av2_isobmff PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_protection.cpp
    )
    target_compile_definitions(test_av2_isobmff PRIVATE AV2_ENCRYPTION=1)
  endif()

  add_test(NAME AV2ISOBMFFTests COMMAND test_av2_isobmff)

  if(BUILD_ENCRYPTION_TOOLS)
    # Real-stream cbcs validation; skipped unless AV2_CONTENT_DIR points at the streams.
    add_executable(test_cenc_content
      core/test_cenc_content.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/av2_codec_config.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/av2_muxer.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_writer.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_protection.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/mux_strategy.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/display_order_lifter.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/frame_header_helpers.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/colr_info.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/mux_log.cpp
      ${CMAKE_SOURCE_DIR}/apps/av2_mux/ref_frame_buffer.cpp
    )
    target_link_libraries(test_cenc_content
      PRIVATE av2_demuxer av2_cenc av2_obu libisomediafile gtest_main gtest)
    target_include_directories(test_cenc_content
      PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_SOURCE_DIR}/apps/av2_mux
    )
    target_compile_definitions(test_cenc_content PRIVATE AV2_ENCRYPTION=1)
    set_property(TARGET test_cenc_content PROPERTY CXX_STANDARD 17)
    set_property(TARGET test_cenc_content PROPERTY CXX_STANDARD_REQUIRED ON)
    add_test(NAME CencContentTests COMMAND test_cenc_content)
  endif()

  set_property(TARGET test_av2_isobmff PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_av2_isobmff PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_av2_isobmff PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
endif()

if(BUILD_ENCRYPTION_TOOLS)
  add_executable(test_cenc_atoms
    core/test_cenc_atoms.cpp
  )

  target_link_libraries(test_cenc_atoms
    PRIVATE
      libisomediafile
      gtest_main
      gtest
  )

  add_test(NAME CencAtomsTests COMMAND test_cenc_atoms)

  set_property(TARGET test_cenc_atoms PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_cenc_atoms PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_cenc_atoms PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
endif()

if(BUILD_ENCRYPTION_TOOLS)
  add_executable(test_mp4_protection
    core/test_mp4_protection.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/av2_codec_config.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_writer.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mp4_protection.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/frame_header_helpers.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/colr_info.cpp
    ${CMAKE_SOURCE_DIR}/apps/av2_mux/mux_log.cpp
  )

  target_compile_definitions(test_mp4_protection PRIVATE AV2_ENCRYPTION=1)

  target_link_libraries(test_mp4_protection
    PRIVATE
      av2_obu
      av2_cenc
      libisomediafile
      gtest_main
      gtest
  )

  target_include_directories(test_mp4_protection
    PRIVATE
      ${CMAKE_SOURCE_DIR}/src
      ${CMAKE_SOURCE_DIR}/include
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
  )

  add_test(NAME Mp4ProtectionTests COMMAND test_mp4_protection)

  set_property(TARGET test_mp4_protection PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_mp4_protection PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_mp4_protection PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
endif()

if(BUILD_ENCRYPTION_TOOLS)
  add_executable(test_subsample_mapper
    core/test_subsample_mapper.cpp
  )

  target_link_libraries(test_subsample_mapper
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_subsample_mapper
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
  )

  add_test(NAME SubsampleMapperTests COMMAND test_subsample_mapper)

  set_property(TARGET test_subsample_mapper PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_subsample_mapper PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_subsample_mapper PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )

  add_executable(test_cbcs_cipher
    core/test_cbcs_cipher.cpp
  )

  target_link_libraries(test_cbcs_cipher
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_cbcs_cipher
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
  )

  add_test(NAME CbcsCipherTests COMMAND test_cbcs_cipher)

  set_property(TARGET test_cbcs_cipher PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_cbcs_cipher PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_cbcs_cipher PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )

  add_executable(test_sample_spans
    core/test_sample_spans.cpp
  )

  target_link_libraries(test_sample_spans
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_sample_spans
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
      ${CMAKE_SOURCE_DIR}/include
  )

  add_test(NAME SampleSpansTests COMMAND test_sample_spans)

  set_property(TARGET test_sample_spans PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_sample_spans PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_sample_spans PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )

  add_executable(test_sample_encryptor
    core/test_sample_encryptor.cpp
  )

  target_link_libraries(test_sample_encryptor
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_sample_encryptor
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
      ${CMAKE_SOURCE_DIR}/include
  )

  add_test(NAME SampleEncryptorTests COMMAND test_sample_encryptor)

  set_property(TARGET test_sample_encryptor PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_sample_encryptor PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_sample_encryptor PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )

  add_executable(test_sample_aux_info
    core/test_sample_aux_info.cpp
  )

  target_link_libraries(test_sample_aux_info
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_sample_aux_info
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
      ${CMAKE_SOURCE_DIR}/include
  )

  add_test(NAME SampleAuxInfoTests COMMAND test_sample_aux_info)

  set_property(TARGET test_sample_aux_info PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_sample_aux_info PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_sample_aux_info PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )

  add_executable(test_sample_decryptor
    core/test_sample_decryptor.cpp
  )

  target_link_libraries(test_sample_decryptor
    PRIVATE
      av2_cenc
      gtest_main
      gtest
  )

  target_include_directories(test_sample_decryptor
    PRIVATE
      ${CMAKE_SOURCE_DIR}/apps/av2_mux
      ${CMAKE_SOURCE_DIR}/include
  )

  add_test(NAME SampleDecryptorTests COMMAND test_sample_decryptor)

  set_property(TARGET test_sample_decryptor PROPERTY CXX_STANDARD 17)
  set_property(TARGET test_sample_decryptor PROPERTY CXX_STANDARD_REQUIRED ON)

  target_compile_options(test_sample_decryptor PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -g -O0>
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /Od>
  )
endif()
