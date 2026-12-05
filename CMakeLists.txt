cmake_minimum_required(VERSION 3.16)
project(bench LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4)

add_executable(bench-gui
    bench_gui.c
    et5410.c
    rd6018.c
    modbus_rtu.c
    serial_port.c
    tcp_port.c
    modbus_tcp.c
    modbus_tcp.c
)
add_executable(rdtest rdtest.c rd6018.c modbus_rtu.c modbus_tcp.c serial_port.c tcp_port.c)
target_link_libraries(bench-gui PRIVATE PkgConfig::GTK4)
target_compile_options(bench-gui PRIVATE -Wall -Wextra)

if(WIN32)
    set_target_properties(bench-gui PROPERTIES WIN32_EXECUTABLE ON)  # = -mwindows
    target_sources(bench-gui PRIVATE bench.rc)                       # иконка
endif()

include(GNUInstallDirs)
install(TARGETS bench-gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})