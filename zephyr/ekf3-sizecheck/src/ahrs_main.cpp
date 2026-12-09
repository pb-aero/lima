/*
 * AHRS build check (cmake -DAHRS=ON): ArduPilot's AP_AHRS (EKF3 + DCM fallback, wind-synthetic airspeed) over the
 * sensor front-ends a box would run (INS, baro, compass, GPS), on a HAL of nullptr drivers. Build-only, for the
 * ESP32-S3 RAM check (esp32/RESULTS-ESP32S3-RAM-2026-12-09.md): it has not run, and on a board the Empty HAL would
 * find no sensors. It calls what a box's main loop calls, so the linker keeps what a box would keep.
 *
 * AP_HAL's system functions (time, panic) come from Zephyr here.
 */
#include <AP_HAL/AP_HAL.h>
#include <AP_AHRS/AP_AHRS.h>
#include <AP_InertialSensor/AP_InertialSensor.h>
#include <AP_Baro/AP_Baro.h>
#include <AP_Compass/AP_Compass.h>
#include <AP_GPS/AP_GPS.h>
#include <AP_SerialManager/AP_SerialManager.h>
#include <AP_BoardConfig/AP_BoardConfig.h>
#include <AP_Param/AP_Param.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

/* ArduPilot's AP_HAL_Empty no longer builds against this ArduPilot (abstract Scheduler/Util, an old HAL
 * constructor), so the HAL is the EKF3 check's: every driver nullptr but a Util (src/main.cpp). Never run. */
class ZephyrUtil : public AP_HAL::Util {
public:
	void set_hw_rtc(uint64_t) override {}
	uint64_t get_hw_rtc() const override { return 0; }
};
static ZephyrUtil zutil;
class AP_HAL_Box : public AP_HAL::HAL {
public:
	AP_HAL_Box()
		: AP_HAL::HAL(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
			      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
			      &zutil, nullptr, nullptr,
#if AP_SIM_ENABLED
			      nullptr,
#endif
#if HAL_WITH_DSP
			      nullptr,
#endif
			      nullptr)
	{
	}
	void run(int argc, char *const argv[], Callbacks *callbacks) const override {}
};
static AP_HAL_Box _hal;
const AP_HAL::HAL &hal = _hal;

/* ── AP_HAL system functions on Zephyr ───────────────────────────────────────────────────────────────────────── */
void AP_HAL::init() {}
uint32_t AP_HAL::millis() { return k_uptime_get_32(); }
uint64_t AP_HAL::millis64() { return k_uptime_get(); }
uint32_t AP_HAL::micros() { return (uint32_t)k_ticks_to_us_floor64(k_uptime_ticks()); }
uint64_t AP_HAL::micros64() { return k_ticks_to_us_floor64(k_uptime_ticks()); }
void AP_HAL::panic(const char *errormsg, ...)
{
	printk("PANIC %s\n", errormsg);
	k_panic();
	for (;;) {
	}
}

/* ── features the box does not have, referenced without a feature switch ──────────────────────────────────── */
#include <AP_Notify/AP_Notify.h>
class AP_WheelEncoder;
namespace AP {
AP_WheelEncoder *wheelencoder() { return nullptr; }  /* AP_DAL.cpp asks unconditionally; no wheels here */
}
struct AP_Notify::notify_flags_and_values_type AP_Notify::flags;  /* AP_Notify not built: no LEDs/buzzer via AP */

/* ── the box's ArduPilot objects ─────────────────────────────────────────────────────────────────────────────── */
static AP_BoardConfig board_config;
static AP_SerialManager serial_manager;
static AP_InertialSensor ins;
static AP_Baro baro;
static Compass compass;
static AP_GPS gps;
static AP_AHRS ahrs;

/* the parameter table a vehicle hands AP_Param: empty here, so every parameter keeps the default its object's
 * constructor set (AP_Param::setup_object_defaults); a box would list its groups and keep them in storage */
const AP_Param::Info var_info[] = {
	AP_VAREND
};
static AP_Param param_loader(var_info);

int main(void)
{
	AP_Param::setup();
	board_config.init();
	serial_manager.init();
	ins.init(400);
	baro.init();
	compass.init();
	gps.init();
	ahrs.init();

	for (;;) {
		ins.wait_for_sample();
		ins.update();
		baro.update();
		compass.read();
		gps.update();
		ahrs.update();

		float eas;
		Vector3f wind = ahrs.wind_estimate();
		if (ahrs.airspeed_EAS(eas)) {
			printk("eas %d wind %d\n", (int)eas, (int)wind.x);
		}
	}
	return 0;
}
