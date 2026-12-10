add_library(fswcommon STATIC fsw_common.c)
target_include_directories(fswcommon PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fswcommon PUBLIC orbitrace)

foreach(prog bus_server attitude_ctl ai_detector hk_logger telemetry_replay fsw_launch fsw_inject
             nav_filter mem_scrub mode_mgr)
  add_executable(${prog} ${prog}.c)
  target_link_libraries(${prog} fswcommon m)
endforeach()
