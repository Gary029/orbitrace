# orbitrace_cfs.cmake - include from a cFS arch_build_custom*.cmake to build cFS with Orbitrace.
#
#   set(ORBITRACE_ROOT /path/to/orbitrace)
#   include(${ORBITRACE_ROOT}/integrations/cfs/orbitrace_cfs.cmake)
#
# Defines ORBITRACE for every cFS source in this arch build (enables the hooks in
# cfe_es_perf.c and the posix os-impl-mutex.c), builds liborbitrace + the cFS hook code
# as one static library, and links it into OSAL so core-<cpu> picks it up.
if (NOT ORBITRACE_ROOT)
    get_filename_component(ORBITRACE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
endif ()

message(STATUS "Orbitrace hooks enabled, ORBITRACE_ROOT=${ORBITRACE_ROOT}")

add_definitions(-DORBITRACE)
include_directories(${ORBITRACE_ROOT}/integrations/cfs ${ORBITRACE_ROOT}/lib/liborbitrace)

add_library(orbitrace_cfs STATIC
    ${ORBITRACE_ROOT}/lib/liborbitrace/orbitrace.c
    ${ORBITRACE_ROOT}/integrations/cfs/orbitrace_cfs.c
)
# The sample arch_build_custom.cmake adds -std=c99 -pedantic -Werror for cFS code;
# liborbitrace uses QNX/GNU extensions, so give this library its own options.
set_property(TARGET orbitrace_cfs PROPERTY COMPILE_OPTIONS -std=gnu11 -Wall -O2)
set_property(TARGET orbitrace_cfs PROPERTY POSITION_INDEPENDENT_CODE ON)

# The osal target is created later, in a subdirectory (process_arch); link it once it exists.
# Linking a target from another directory needs CMP0079 (cFE declares cmake 3.10).
function(orbitrace_cfs_link_osal)
    cmake_policy(SET CMP0079 NEW)
    target_link_libraries(osal PUBLIC orbitrace_cfs)
endfunction()
cmake_language(DEFER CALL orbitrace_cfs_link_osal)
