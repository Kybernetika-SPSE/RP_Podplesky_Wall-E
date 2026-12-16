cmake_minimum_required(VERSION 3.10)
project(WallECppController)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Najdi knihovnu hidapi pro komunikaci s myší Logitech Superstrike
find_package(PkgConfig REQUIRED)
pkg_check_modules(HIDAPI REQUIRED hidapi-hidraw)

include_directories(include ${HIDAPI_INCLUDE_DIRS})

add_executable(walle_controller
    src/main.cpp
    src/gpio_line.cpp
    src/pca9685.cpp
    src/ina219.cpp
    src/motor.cpp
    src/encoder.cpp
    src/pid_controller.cpp
    src/sys_metrics.cpp
    src/sys_control.cpp
    src/web_debug.cpp
)

target_link_libraries(walle_controller ${HIDAPI_LIBRARIES} pthread)

add_executable(test_mouse
    src/test_mouse.cpp
)
target_link_libraries(test_mouse pthread)

add_executable(walle_estop_safe
    src/estop_safe.cpp
    src/gpio_line.cpp
)
