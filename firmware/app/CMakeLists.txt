# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20.0)
list(APPEND BOARD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
include(build_version.cmake)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(waveform_workout)
workout_build_version()
target_sources(app PRIVATE src/main.c src/lesson.c src/outputs.c src/usb_console.c src/i2c_scan.c)
# Precompute A at the board's reference voltage so both drift channels
# can play a full-resolution sine without a second 2 KB RAM buffer.
dt_nodelabel(dac_a_path NODELABEL dac_a REQUIRED)
dt_prop(vref_mv PATH "${dac_a_path}" PROPERTY "zephyr,vref-mv" REQUIRED)
set(sines "${CMAKE_CURRENT_BINARY_DIR}/drift_sines.h")
add_custom_command(OUTPUT "${sines}"
  COMMAND "${PYTHON_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/drift_sines.py" "${sines}" "${vref_mv}"
  DEPENDS drift_sines.py VERBATIM)
target_sources(app PRIVATE "${sines}")
target_include_directories(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(NOT CONFIG_WORKOUT_FILTER_TEST)
  target_sources(app PRIVATE src/preset_store.c src/trainer_shell.c)
endif()
target_sources_ifdef(CONFIG_WORKOUT_OLED app PRIVATE src/oled.c)
target_sources_ifdef(CONFIG_SHELL_BACKEND_RTT app PRIVATE src/rtt_wake.c)
