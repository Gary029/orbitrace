add_executable(orbitraced main.c sampler.c procinfo.c blame.c actuate.c report.c downlink.c)
target_link_libraries(orbitraced orbitrace m socket)
