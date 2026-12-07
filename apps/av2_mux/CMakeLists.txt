# Everything except main(), so the CLI and the tests share one compilation of the mux.
add_library(av2_mux_impl STATIC
  mux_strategy.cpp
  av2_codec_config.cpp
  mp4_writer.cpp
  av2_muxer.cpp
  display_order_lifter.cpp
  frame_header_helpers.cpp
  colr_info.cpp
  mux_log.cpp
  ref_frame_buffer.cpp
)

target_include_directories(av2_mux_impl
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${libisomedia_SOURCE_DIR}/IsoLib/libisomediafile/src
)

target_link_libraries(av2_mux_impl
  PUBLIC
    av2_obu       # Brings spdlog and nlohmann_json transitively
    av2_cenc      # keyspec, and with BUILD_ENCRYPTION_TOOLS the cbcs cipher and span builder
    libisomediafile   # ISOBMFF reference SW from MPEG
)

if(BUILD_ENCRYPTION_TOOLS)
  target_sources(av2_mux_impl PRIVATE mp4_protection.cpp)
  target_compile_definitions(av2_mux_impl PUBLIC AV2_ENCRYPTION=1)
endif()

set_property(TARGET av2_mux_impl PROPERTY CXX_STANDARD 17)
set_property(TARGET av2_mux_impl PROPERTY CXX_STANDARD_REQUIRED ON)

target_compile_options(av2_mux_impl PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

add_executable(av2_mux main.cpp)

target_link_libraries(av2_mux
  PRIVATE
    av2_mux_impl
    CLI11::CLI11
)

target_compile_options(av2_mux PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

install(TARGETS av2_mux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
