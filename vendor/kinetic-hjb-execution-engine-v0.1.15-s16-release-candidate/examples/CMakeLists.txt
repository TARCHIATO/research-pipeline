add_executable(kinetic_hjb_example basic.cpp)
target_link_libraries(
    kinetic_hjb_example
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

add_executable(kinetic_hjb_liquidation_example liquidation.cpp)
target_link_libraries(
    kinetic_hjb_liquidation_example
    PRIVATE
        kinetic_hjb::kinetic_hjb
        kinetic_hjb_development_options)

