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
  src/net.c src/iso_io.c src/client.c src/typed.c src/thread.c src/server_io.c src/partner_io.c src/logo_client.c src/ppi_client.c src/discovery_io.c)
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

add_executable(s7-test-snap7-features tests/test_snap7_features.c)
target_link_libraries(s7-test-snap7-features PRIVATE s7)
target_compile_options(s7-test-snap7-features PRIVATE ${S7_C_WARNINGS})
add_test(NAME snap7-features COMMAND s7-test-snap7-features)

add_executable(s7-test-partner tests/test_partner.c)
target_link_libraries(s7-test-partner PRIVATE s7)
target_compile_options(s7-test-partner PRIVATE ${S7_C_WARNINGS})
add_test(NAME partner COMMAND s7-test-partner)

add_executable(s7-test-robustness tests/test_robustness.c)
target_link_libraries(s7-test-robustness PRIVATE s7)
target_compile_options(s7-test-robustness PRIVATE ${S7_C_WARNINGS})
add_test(NAME robustness COMMAND s7-test-robustness)

# Driven by integration/stress.py, not by ctest.
add_executable(s7-stress tests/stress.c)
target_link_libraries(s7-stress PRIVATE s7)
target_compile_options(s7-stress PRIVATE ${S7_C_WARNINGS})

add_executable(s7-test-ppi tests/test_ppi.c)
target_link_libraries(s7-test-ppi PRIVATE s7)
target_compile_options(s7-test-ppi PRIVATE ${S7_C_WARNINGS})
add_test(NAME ppi COMMAND s7-test-ppi)

# A scripted PLC over the library's internal sockets and threads.
add_executable(s7-test-review tests/test_review.c)
target_link_libraries(s7-test-review PRIVATE s7)
target_include_directories(s7-test-review PRIVATE src)
target_compile_options(s7-test-review PRIVATE ${S7_C_WARNINGS})
add_test(NAME review COMMAND s7-test-review)
set_tests_properties(review PROPERTIES TIMEOUT 60)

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

# Installation: the library, the headers, the tools and a CMake package, so that find_package(s7) gives
# s7::s7 (C) and s7::cpp (C++).
set_target_properties(s7_cpp PROPERTIES EXPORT_NAME cpp)
install(TARGETS s7 s7_cpp EXPORT s7-targets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS s7-cli s7-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/s7 DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/include/s7/version.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/s7)
set(S7_CMAKE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/s7)
install(EXPORT s7-targets NAMESPACE s7:: DESTINATION ${S7_CMAKE_DIR})
configure_package_config_file(cmake/s7-config.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/s7-config.cmake
                              INSTALL_DESTINATION ${S7_CMAKE_DIR})
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/s7-config-version.cmake COMPATIBILITY SameMinorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/s7-config.cmake ${CMAKE_CURRENT_BINARY_DIR}/s7-config-version.cmake
        DESTINATION ${S7_CMAKE_DIR})
# Relative to the .pc file, so that `cmake --install --prefix DIR` gives a working file.
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}" OR IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
  set(S7_PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
  set(S7_PC_LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
  set(S7_PC_INCLUDEDIR "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
else()
  file(RELATIVE_PATH S7_PC_UP "/root/${CMAKE_INSTALL_LIBDIR}/pkgconfig" "/root")
  string(REGEX REPLACE "/$" "" S7_PC_UP "${S7_PC_UP}")
  set(S7_PC_PREFIX "\${pcfiledir}/${S7_PC_UP}")
  set(S7_PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
  set(S7_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()
if(WIN32)
  set(S7_PC_LIBS_PRIVATE "-lws2_32")
else()
  set(S7_PC_LIBS_PRIVATE "-lpthread")
endif()
configure_file(cmake/s7.pc.in ${CMAKE_CURRENT_BINARY_DIR}/s7.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/s7.pc DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
