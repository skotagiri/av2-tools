add_library(av2_demux_impl STATIC av2_demuxer.cpp)

target_include_directories(av2_demux_impl
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${libisomedia_SOURCE_DIR}/IsoLib/libisomediafile/src
)

target_link_libraries(av2_demux_impl
  PUBLIC
    av2_obu
    av2_cenc
    libisomediafile
)

if(BUILD_ENCRYPTION_TOOLS)
  target_sources(av2_demux_impl PRIVATE cenc_track.cpp)
  target_compile_definitions(av2_demux_impl PUBLIC AV2_ENCRYPTION=1)
endif()

set_property(TARGET av2_demux_impl PROPERTY CXX_STANDARD 17)
set_property(TARGET av2_demux_impl PROPERTY CXX_STANDARD_REQUIRED ON)

add_executable(av2_demux main.cpp)

target_link_libraries(av2_demux
  PRIVATE
    av2_demux_impl
    CLI11::CLI11
)

target_compile_options(av2_demux PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

install(TARGETS av2_demux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
