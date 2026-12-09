/*
 * Shadows ArduPilot's AP_HAL/board/empty.h (this dir is on the include path ahead of $ARDUPILOT/libraries).
 *
 * Upstream's empty.h #defines HAL_Semaphore as Empty::Semaphore but never declares it, so any library with a
 * HAL_Semaphore member (AP_HAL/utility/RingBuffer.h ...) fails: "'Empty' does not name a type". sitl.h ends by
 * including its own Semaphores.h; AP_HAL_Empty/Semaphores.h can't be included here the same way, because it pulls in
 * all of AP_HAL.h while AP_HAL_Boards.h is still half-read. So this declares the same class with the same light
 * includes sitl.h's chain uses; its three methods are in src/shim/empty_semaphore.cpp, with AP_HAL_Empty's logic.
 */
#pragma once
#include_next <AP_HAL/board/empty.h>

#ifndef HAL_PARAM_DEFAULTS_PATH
#define HAL_PARAM_DEFAULTS_PATH nullptr   /* as sitl.h; AP_HAL_Boards.h sets it only after the board header */
#endif

/* AP_Filesystem.h (AP_Param, StorageManager, AP_BoardConfig in the -DAHRS build) wants POSIX stat and a dirent; as
 * its own ChibiOS branch does, give it a dirent of its shape and the file-type numbers. picolibc has sys/stat.h. */
#include <stdint.h>
#include <sys/stat.h>
#define DT_REG 0
#define DT_DIR 1
#define DT_LNK 10
#ifdef __cplusplus
struct dirent {
    char d_name[255];
    uint8_t d_type;
};
#endif

#ifdef __cplusplus
#include <stdint.h>
#include <AP_HAL/AP_HAL_Macros.h>
#include <AP_HAL/Semaphores.h>
#include <AP_HAL_Empty/AP_HAL_Empty_Namespace.h>

class Empty::Semaphore : public AP_HAL::Semaphore {
public:
    bool give() override;
    bool take(uint32_t timeout_ms) override;
    bool take_nonblocking() override;
    bool check_owner() { return true; }
private:
    bool _taken;
};
#endif
