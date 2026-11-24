cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(Demo_controlador_RGB_por_gestos)

target_sources(app PRIVATE
    src/main.c
    src/tof_display.c

    drivers/vl53l7cx/src/vl53l7cx_api.c
    drivers/vl53l7cx/platform/platform.c
    tof_gesture/src/tof_gesture.c
)

target_include_directories(app PRIVATE
    include
    drivers/vl53l7cx/inc
    drivers/vl53l7cx/platform
    tof_gesture/inc
)
