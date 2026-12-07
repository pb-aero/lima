# QEMU virt Cortex-A53 — ABI flags matching Zephyr's qemu_cortex_a53 compile (LP64, A53).
set(AP_BOARD_ABI_CFLAGS
    -mcpu=cortex-a53
    -mabi=lp64
    PARENT_SCOPE)

# BB2's own GPS as on the CM5, but with no UART: gps.c built with GPS_SYNTH takes its bytes from gps_synth.c, a
# generated F10 (3D fix at 12.3 N 45.6 E). Everything past the UART is the CM5's code: f10.c, gps_input.c,
# gps_feed.c and the HAL's loopback serial port. The AeroVault as on the CM5 (vault_feed.c), on a RAM chip
# (vault_chip_ram.c) that qemu/vault_dump.sh reads back for vault2.py's own reader. The mic as on the CM5 past the
# I2S receiver (mic_audio.c, mic_feed.c), its frames made by mic_feed.c itself under MIC_SYNTH (a 1 kHz tone).
include(${CMAKE_CURRENT_LIST_DIR}/lima.cmake)
set(_fl ${LIMA_ZEPHYR}/cm5-firstlight)
set(_ap ${LIMA_ZEPHYR}/ap-hal-zephyr-cm5)
target_sources(app PRIVATE
    ${_fl}/src/f10.c
    ${_fl}/src/gps.c
    ${_fl}/src/gps_synth.c
    ${_ap}/src/gps_input.c
    ${_ap}/src/gps_feed.c
    ${_fl}/src/aerovault_ring.c
    ${_fl}/src/vault_mav.c
    ${_fl}/src/landing.c
    ${_ap}/src/ins_tap.c
    ${_ap}/src/vault_chip_ram.c
    ${_ap}/src/vault_feed.c
    ${_fl}/src/mic_audio.c
    ${_ap}/src/mic_feed.c)
target_include_directories(app PRIVATE ${_fl}/src ${_ap}/src)
# TARGET_DIRECTORY: properties set here, in a subdirectory, do not reach the parent's app target without it
set_source_files_properties(${_fl}/src/f10.c ${_ap}/src/gps_input.c ${_fl}/src/aerovault_ring.c ${_fl}/src/vault_mav.c
    ${_fl}/src/landing.c ${_fl}/src/mic_audio.c TARGET_DIRECTORY app PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
set_source_files_properties(${_fl}/src/gps.c TARGET_DIRECTORY app PROPERTIES COMPILE_DEFINITIONS "GPS_SYNTH")
set_source_files_properties(${_ap}/src/mic_feed.c TARGET_DIRECTORY app PROPERTIES COMPILE_DEFINITIONS "MIC_SYNTH")
