# A project that uses an installed s7-c; CI's install job builds it.
cmake_minimum_required(VERSION 3.21)
project(s7-consumer LANGUAGES C CXX)
find_package(s7 0.1 REQUIRED)
add_executable(consumer-c main.c)
target_link_libraries(consumer-c PRIVATE s7::s7)
add_executable(consumer-cpp main.cpp)
target_link_libraries(consumer-cpp PRIVATE s7::cpp)
