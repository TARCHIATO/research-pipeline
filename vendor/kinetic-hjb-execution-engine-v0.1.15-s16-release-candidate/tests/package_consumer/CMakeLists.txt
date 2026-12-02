cmake_minimum_required(VERSION 3.20)

project(kinetic_hjb_package_consumer LANGUAGES CXX)

find_package(kinetic_hjb 0.1.15 CONFIG REQUIRED)

add_executable(package_consumer main.cpp)
target_link_libraries(package_consumer PRIVATE kinetic_hjb::kinetic_hjb)
