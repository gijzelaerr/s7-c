cmake_minimum_required(VERSION 3.21...3.31)
project(s7
  VERSION 0.1.0
  DESCRIPTION "An unofficial classic S7 client, server emulator and tools for Siemens PLCs"
  HOMEPAGE_URL "https://github.com/gijzelaerr/s7-c"
  LANGUAGES C)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(S7_C_WARNINGS -Wall -Wextra -Wpedantic -Wconversion -Werror)
endif()

add_library(s7
  src/buffer.c
  src/protocol.c
  src/status.c
  src/tags.c
  src/values.c
  src/szl.c
  src/db.c
  src/iso.c
  src/optimizer.c src/logo.c src/partner.c src/ppi.c src/discovery.c src/server.c
  src/net.c src/iso_io.c src/client.c src/thread.c src/server_io.c src/partner_io.c src/logo_client.c src/ppi_client.c src/discovery_io.c)
add_library(s7::s7 ALIAS s7)
target_include_directories(s7 PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
                                     $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
                                     $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
set_target_properties(s7 PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}
                                    WINDOWS_EXPORT_ALL_SYMBOLS ON)
add_library(s7_cpp INTERFACE)
add_library(s7::cpp ALIAS s7_cpp)
target_link_libraries(s7_cpp INTERFACE s7)
target_compile_features(s7_cpp INTERFACE cxx_std_17)
configure_file(include/s7/version.h.in include/s7/version.h @ONLY)
target_compile_options(s7 PRIVATE ${S7_C_WARNINGS})
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
target_link_libraries(s7 PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(s7 PUBLIC ws2_32)
  target_compile_definitions(s7 PRIVATE _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)
endif()

add_executable(s7-decode-oracle tools/decode_oracle.c tools/oracle_kinds.c tools/oracle_more.c tools/oracle_ppi.c)
target_link_libraries(s7-decode-oracle PRIVATE s7)
target_compile_options(s7-decode-oracle PRIVATE ${S7_C_WARNINGS})

add_executable(s7-server tools/s7_server.c)
target_link_libraries(s7-server PRIVATE s7)
target_compile_options(s7-server PRIVATE ${S7_C_WARNINGS})

add_executable(s7-partner-peer tools/partner_peer.c)
target_link_libraries(s7-partner-peer PRIVATE s7)
target_compile_options(s7-partner-peer PRIVATE ${S7_C_WARNINGS})

add_executable(s7-cli tools/s7_cli.c)
target_link_libraries(s7-cli PRIVATE s7)
target_compile_options(s7-cli PRIVATE ${S7_C_WARNINGS})

enable_testing()
add_executable(s7-test-codecs tests/test_codecs.c)
target_link_libraries(s7-test-codecs PRIVATE s7)
target_compile_options(s7-test-codecs PRIVATE ${S7_C_WARNINGS})
add_test(NAME codecs COMMAND s7-test-codecs)

add_executable(s7-test-emulator tests/emulator_test.c)
target_link_libraries(s7-test-emulator PRIVATE s7)
target_compile_options(s7-test-emulator PRIVATE ${S7_C_WARNINGS})
add_test(NAME emulator COMMAND s7-test-emulator)
set_tests_properties(emulator PROPERTIES SKIP_RETURN_CODE 77)

add_executable(s7-test-requests tests/test_requests.c)
target_link_libraries(s7-test-requests PRIVATE s7)
target_compile_options(s7-test-requests PRIVATE ${S7_C_WARNINGS})
add_test(NAME requests COMMAND s7-test-requests ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/requests.txt)

add_executable(s7-test-server tests/test_server.c)
target_link_libraries(s7-test-server PRIVATE s7)
target_compile_options(s7-test-server PRIVATE ${S7_C_WARNINGS})
add_test(NAME server COMMAND s7-test-server)

add_executable(s7-test-partner tests/test_partner.c)
target_link_libraries(s7-test-partner PRIVATE s7)
target_compile_options(s7-test-partner PRIVATE ${S7_C_WARNINGS})
add_test(NAME partner COMMAND s7-test-partner)

add_executable(s7-test-ppi tests/test_ppi.c)
target_link_libraries(s7-test-ppi PRIVATE s7)
target_compile_options(s7-test-ppi PRIVATE ${S7_C_WARNINGS})
add_test(NAME ppi COMMAND s7-test-ppi)

add_executable(s7-test-discovery tests/test_discovery.c)
target_link_libraries(s7-test-discovery PRIVATE s7)
target_compile_options(s7-test-discovery PRIVATE ${S7_C_WARNINGS})
add_test(NAME discovery COMMAND s7-test-discovery)

# The C++17 wrapper is header-only (include/s7/*.hpp) over the C library.
option(S7_CXX "Build the C++17 wrapper's tests" ON)
if(S7_CXX)
  enable_language(CXX)
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(S7_CXX_WARNINGS -Wall -Wextra -Wpedantic -Werror)
  elseif(MSVC)
    set(S7_CXX_WARNINGS /W4 /WX)
  endif()
  add_executable(s7-test-cpp tests/test_cpp.cpp)
  target_link_libraries(s7-test-cpp PRIVATE s7_cpp)
  target_compile_options(s7-test-cpp PRIVATE ${S7_CXX_WARNINGS})
  add_test(NAME cpp COMMAND s7-test-cpp)
endif()
