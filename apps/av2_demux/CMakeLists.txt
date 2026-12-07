add_executable(av2_demux
  main.cpp
)

target_link_libraries(av2_demux
  PRIVATE
    av2_demuxer
    av2_cenc
    av2_obu
    CLI11::CLI11
)

target_compile_options(av2_demux PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic>
  $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

install(TARGETS av2_demux RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
