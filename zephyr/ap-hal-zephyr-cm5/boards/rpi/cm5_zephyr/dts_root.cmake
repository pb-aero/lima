# Included by app/CMakeLists.txt before find_package(Zephyr): the RP1 SPI driver's binding lives in LIMA.
include(${CMAKE_CURRENT_LIST_DIR}/lima.cmake)
list(APPEND DTS_ROOT "${LIMA_ZEPHYR}/cm5-firstlight")
