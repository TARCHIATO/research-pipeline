add_executable(kinetic_hjb_benchmark benchmark.cpp)
target_link_libraries(
    kinetic_hjb_benchmark
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

