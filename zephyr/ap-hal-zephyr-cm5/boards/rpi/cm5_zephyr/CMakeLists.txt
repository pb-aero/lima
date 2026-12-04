# Raspberry Pi CM5 / Pi 5 (BCM2712) board sources, pulled in from app/CMakeLists.txt.
# ABI flags WAF passes to aarch64-zephyr-elf-g++ — must match Zephyr's for this SoC
# (Cortex-A76, LP64; as the Zephyr build of rpi_5/bcm2712 compiles its own objects).
set(AP_BOARD_ABI_CFLAGS
    -mcpu=cortex-a76
    -mabi=lp64
    PARENT_SCOPE)
