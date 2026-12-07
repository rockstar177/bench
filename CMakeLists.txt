cmake_minimum_required(VERSION 3.16)
project(bench LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4)
add_library(benchdev STATIC
    et5410.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c
    tcp_port.h)
target_compile_options(benchdev PRIVATE -Wall -Wextra)

add_executable(bench-gui bench_gui.c)
target_link_libraries(bench-gui PRIVATE benchdev PkgConfig::GTK4 m)
target_compile_options(bench-gui PRIVATE -Wall -Wextra)

add_executable(rdtest rdtest.c)
target_compile_options(rdtest PRIVATE -Wall -Wextra)
target_link_libraries(rdtest PRIVATE benchdev)

if(WIN32)
    set_target_properties(bench-gui PROPERTIES WIN32_EXECUTABLE ON)  # = -mwindows
    target_sources(bench-gui PRIVATE bench.rc)                       # иконка
    target_link_libraries(benchdev PUBLIC ws2_32)
endif()

include(GNUInstallDirs)
install(TARGETS bench-gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})