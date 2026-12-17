cmake_minimum_required(VERSION 3.21)

if(NOT version AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../.git")
  execute_process(
    COMMAND git describe --tags --match "v[0-9]*.[0-9]*.[0-9]*" --always --dirty
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
    OUTPUT_VARIABLE description OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(description MATCHES "^v([0-9]+[.][0-9]+[.][0-9]+(-[0-9]+-g[0-9a-f]+)?(-dirty)?)$")
    set(version "${CMAKE_MATCH_1}")
  elseif(description MATCHES "^[0-9a-f]+(-dirty)?$")
    set(version "dev-${description}")
  endif()
endif()

if(NOT version)
  set(version dev)
endif()
file(CONFIGURE OUTPUT Version.h CONTENT "#define PRINTYPO_VERSION \"@version@\"\n")
