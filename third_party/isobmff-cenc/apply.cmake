# Applies the CENC overlay to a fetched libisomedia tree. Run from FetchContent's PATCH_COMMAND:
#   cmake -DLIBISOMEDIA_SRC=<dir> -DOVERLAY=<this dir> -DENABLE=<ON|OFF> -P apply.cmake
if(NOT ENABLE)
  return()
endif()

get_filename_component(LIBISOMEDIA_SRC "${LIBISOMEDIA_SRC}" ABSOLUTE)
set(ATOM_DIR "${LIBISOMEDIA_SRC}/IsoLib/libisomediafile/src")

file(GLOB OVERLAY_SOURCES "${OVERLAY}/src/*.c" "${OVERLAY}/src/*.h")
foreach(f ${OVERLAY_SOURCES})
  file(COPY "${f}" DESTINATION "${ATOM_DIR}")
endforeach()

find_program(GIT_EXECUTABLE git REQUIRED)
file(GLOB PATCHES "${OVERLAY}/patches/*.patch")
list(SORT PATCHES)
foreach(p ${PATCHES})
  # Already applied if the reverse applies cleanly.
  execute_process(COMMAND "${GIT_EXECUTABLE}" apply --reverse --check "${p}"
                  WORKING_DIRECTORY "${LIBISOMEDIA_SRC}"
                  RESULT_VARIABLE already OUTPUT_QUIET ERROR_QUIET)
  if(already EQUAL 0)
    continue()
  endif()
  execute_process(COMMAND "${GIT_EXECUTABLE}" apply "${p}"
                  WORKING_DIRECTORY "${LIBISOMEDIA_SRC}" RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "CENC overlay: failed to apply ${p}")
  endif()
endforeach()
