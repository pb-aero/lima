# Raspberry Pi CM5 / Pi 5 (BCM2712) board sources, pulled in from app/CMakeLists.txt.
# ABI flags WAF passes to aarch64-zephyr-elf-g++ — must match Zephyr's for this SoC
# (Cortex-A76, LP64; as the Zephyr build of rpi_5/bcm2712 compiles its own objects).
set(AP_BOARD_ABI_CFLAGS
    -mcpu=cortex-a76
    -mabi=lp64
    PARENT_SCOPE)

# LIMA's drivers and BB2's own GPS (see lima.cmake for where they come from):
#   spi_rp1_poll.c  polled RP1 SPI (Zephyr routes no RP1 interrupts): ArduPilot's ICM-45686 on SPI0
#   i2c_rp1_poll.c, i2c_rp1_core.c   polled RP1 I2C1: ArduPilot's BMP581 and MMC5983MA, and env_feed.c's sensors
#   env_sensors.c, env_feed.c   CO (ADS1115), charger ADC (BQ25798), BME690 at 1 Hz -> vault EVENTs + NAMED_VALUE_FLOAT
#   i2s_rp1_poll.c, i2s_rp1_core.c   polled RP1 I2S0 + the RP1 audio clock: the AeroMic
#   mic_audio.c, mic_feed.c   48 -> 16 kHz, FLAC, AeroVault AUDIO records (vault2_service.audio_feed's)
#   f10.c, gps.c    f10_reader.py's port, on RP1 UART4 (the chosen aerosense,gps-uart)
#   gps_input.c, gps_feed.c   each fix to ArduPilot as GPS_INPUT through the HAL's loopback serial port
#   the AeroVault (vault_feed.c): ArduPlane's own MAVLink (vault_mav.c), its IMU (ins_tap.c), the landing lock
#   (landing.c), into the v2 ring (aerovault_ring.c) on the W25N01GV on RP1 SPI3 (vault.c, vault_chip_nand.c)
include(${CMAKE_CURRENT_LIST_DIR}/lima.cmake)
set(_fl ${LIMA_ZEPHYR}/cm5-firstlight)
set(_ap ${LIMA_ZEPHYR}/ap-hal-zephyr-cm5)
target_sources(app PRIVATE
    ${_fl}/drivers/spi_rp1_poll.c
    ${_fl}/drivers/i2c_rp1_poll.c
    ${_fl}/drivers/i2c_rp1_core.c
    ${_fl}/src/f10.c
    ${_fl}/src/gps.c
    ${_ap}/src/gps_input.c
    ${_ap}/src/gps_feed.c
    ${_fl}/src/aerovault_ring.c
    ${_fl}/src/vault_mav.c
    ${_fl}/src/landing.c
    ${_fl}/src/vault.c
    ${_ap}/src/ins_tap.c
    ${_ap}/src/vault_chip_nand.c
    ${_ap}/src/vault_feed.c
    ${_fl}/src/env_sensors.c
    ${_ap}/src/env_feed.c
    ${_fl}/drivers/i2s_rp1_poll.c
    ${_fl}/drivers/i2s_rp1_core.c
    ${_fl}/src/mic_audio.c
    ${_ap}/src/mic_feed.c)
target_include_directories(app PRIVATE ${_fl}/src ${_fl}/drivers ${_ap}/src ${ZEPHYR_BASE}/drivers/spi)
# these round like the Python they were checked against: no fused multiply-add
# TARGET_DIRECTORY: properties set here, in a subdirectory, do not reach the parent's app target without it
set_source_files_properties(${_fl}/src/f10.c ${_ap}/src/gps_input.c ${_fl}/src/aerovault_ring.c ${_fl}/src/vault_mav.c
    ${_fl}/src/landing.c ${_fl}/src/env_sensors.c ${_fl}/src/mic_audio.c TARGET_DIRECTORY app PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
