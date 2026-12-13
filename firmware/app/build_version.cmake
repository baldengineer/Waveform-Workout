# SPDX-License-Identifier: MIT
# Zephyr's app_version.h expands this macro when the shell reads APP_BUILD_VERSION.
set(APP_BUILD_VERSION WORKOUT_BUILD_ID)

function(workout_build_version)
  # Recheck Git on incremental builds, including commits with no source changes.
  # Only touch the header when its contents change.
  set(header "${ZEPHYR_BINARY_DIR}/include/generated/zephyr/workout_build.h")
  add_custom_target(workout_build_header
    COMMAND "${PYTHON_EXECUTABLE}" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/build_version.py" "${header}"
    BYPRODUCTS "${header}"
    VERBATIM)
  add_dependencies(app_version_h workout_build_header)
  set_property(TARGET app_version_h PROPERTY APP_VERSION_CUSTOMIZATION
               "#include <zephyr/workout_build.h>")
endfunction()
