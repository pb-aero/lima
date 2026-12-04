# QEMU virt Cortex-A53 — ABI flags matching Zephyr's qemu_cortex_a53 compile (LP64, A53).
set(AP_BOARD_ABI_CFLAGS
    -mcpu=cortex-a53
    -mabi=lp64
    PARENT_SCOPE)
