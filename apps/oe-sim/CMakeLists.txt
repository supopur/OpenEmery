add_executable(oe-sim main.cpp allocations.cpp drive_check.cpp fire_tools.cpp incident_profile.cpp
               lod_bench.cpp net_bench.cpp hose_bench.cpp query_bench.cpp trip_check.cpp)
target_link_libraries(oe-sim PRIVATE oe::vfs oe::codec oe::sim oe::net oe::server)
oe_set_warnings(oe-sim)
