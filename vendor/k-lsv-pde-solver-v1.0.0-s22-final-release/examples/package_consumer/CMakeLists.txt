cmake_minimum_required(VERSION 3.21)

project(klsv_package_consumer LANGUAGES CXX)

find_package(klsv_pde 1.0 CONFIG REQUIRED)

add_executable(klsv_package_consumer main.cpp)
target_link_libraries(klsv_package_consumer PRIVATE klsv::pde)
