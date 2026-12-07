# Where LIMA's sources are: <lima>/zephyr, from the LIMA_ZEPHYR environment variable on the first configure, then
# from the CMake cache (the final-link `cmake --build` may re-run CMake without the variable).
if(NOT LIMA_ZEPHYR)
    if(DEFINED ENV{LIMA_ZEPHYR})
        set(LIMA_ZEPHYR "$ENV{LIMA_ZEPHYR}" CACHE PATH "LIMA's zephyr/ directory")
    else()
        message(FATAL_ERROR "Set LIMA_ZEPHYR=<lima>/zephyr: this board builds f10.c, gps.c and gps_feed.c from it")
    endif()
endif()
