cmake_minimum_required(VERSION 3.20)

project(macro_scale_bridge_consumer LANGUAGES CXX)

find_package(macro_scale_bridge 0.2 CONFIG REQUIRED)

add_executable(msb_consumer main.cpp)
target_link_libraries(msb_consumer PRIVATE
    macro_scale_bridge::macro_scale_bridge)
