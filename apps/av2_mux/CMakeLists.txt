add_executable(av2_mux
  main.cpp
  mux_strategy.cpp
  av2_codec_config.cpp
  mp4_writer.cpp
  av2_muxer.cpp
  display_order_lifter.cpp
  frame_header_helpers.cpp
  colr_info.cpp
  mux_log.cpp
  ref_frame_buffer.cpp
        protection.cpp
        protection.h
)

if(BUILD_ENCRYPTION_TOOLS)
  target_sources(av2_mux PRIVATE mp4_protection.cpp subsample_mapper.cpp sample_spans.cpp cbcs_cipher.cpp sample_encryptor.cpp sample_aux_info.cpp)
  target_link_libraries(av2_mux PRIVATE OpenSSL::Crypto)
  target_compile_definitions(av2_mux PRIVATE AV2_ENCRYPTION=1)
endif()

target_include_directories(av2_mux
  PRIVATE
    ${libisomedia_SOURCE_DIR}/IsoLib/libisomediafile/src
)

target_link_libraries(av2_mux
  PRIVATE
    av2_obu       # Brings spdlog and nlohmann_json transitively
    CLI11::CLI11
    libisomediafile   # ISOBMFF reference SW from MPEG
)

target_compile_options(av2_mux PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

install(TARGETS av2_mux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
