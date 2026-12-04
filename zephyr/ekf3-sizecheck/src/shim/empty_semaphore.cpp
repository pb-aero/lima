/* Empty::Semaphore's methods, the logic of ArduPilot's AP_HAL_Empty/Semaphores.cpp (single thread, no blocking).
 * Declared in src/shim/AP_HAL/board/empty.h. Fine for this check: EKF3 runs on one thread here. */
#include <AP_HAL/AP_HAL_Boards.h>

bool Empty::Semaphore::give()
{
    if (_taken) {
        _taken = false;
        return true;
    }
    return false;
}

bool Empty::Semaphore::take(uint32_t timeout_ms)
{
    (void)timeout_ms;
    return take_nonblocking();
}

bool Empty::Semaphore::take_nonblocking()
{
    if (!_taken) {
        _taken = true;
        return true;
    }
    return false;
}
