/*
 * EKF3 build check on Zephyr — ArduPilot's NavEKF3 + AP_DAL linked to nothing but the DAL.
 *
 * Adapted from ArduPilot's libraries/AP_DAL/examples/AP_DAL_Standalone/main.cpp (GPLv3, as ArduPilot), whose stubs
 * these are (logger, a HAL with every driver nullptr), with two changes so the filter actually starts:
 *   1. AP_Param::setup_object_defaults loads each parameter's default, as AP_Param.cpp does (the upstream example's
 *      empty stub leaves every EKF3 parameter at 0, EK3_ENABLE included, so the filter can never initialise);
 *   2. the DAL is fed frames the way ArduPilot's Replay feeds it (AP_DAL::handle_message): a frame header, the
 *      vehicle state, an INS header, and one IMU's delta-velocity/delta-angle at 400 Hz, from a synthetic stationary
 *      IMU held at a fixed roll and pitch, plus a GPS that reports no fix (EKF3 needs its lag to start). No baro or
 *      compass and no fix, so EKF3 aligns tilt only (no position, no yaw).
 * It prints the RAM EKF3 really takes (object + heap after its cores are built + stack), the attitude it settles to
 * (it should be the tilt fed in), and the cycles per UpdateFilter() on this target.
 */
#include <AP_DAL/AP_DAL.h>
#include <AP_NavEKF3/AP_NavEKF3.h>
#include <AP_NavEKF3/AP_NavEKF3_core.h>
#include <AP_Logger/AP_Logger.h>
#include <AP_InertialSensor/AP_InertialSensor.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/mem_stats.h>

extern "C" int malloc_runtime_stats_get(struct sys_memory_stats *stats);

/* ── AP_Param: defaults only (AP_Param.cpp setup_object_defaults / get_default_value / set_value, no overrides,
 *    no storage) ─────────────────────────────────────────────────────────────────────────────────────────────── */
void AP_Param::setup_object_defaults(const void *object_pointer, const struct GroupInfo *group_info)
{
	ptrdiff_t base = (ptrdiff_t)object_pointer;
	uint8_t type;

	for (uint8_t i = 0; (type = group_info[i].type) != AP_PARAM_NONE; i++) {
		void *ptr = (void *)(base + group_info[i].offset);
		float def = (group_info[i].flags & AP_PARAM_FLAG_DEFAULT_POINTER)
			? *((float *)((ptrdiff_t)ptr - group_info[i].def_value_offset))
			: group_info[i].def_value;

		switch (type) {
		case AP_PARAM_INT8:
			((AP_Int8 *)ptr)->set(def);
			break;
		case AP_PARAM_INT16:
			((AP_Int16 *)ptr)->set(def);
			break;
		case AP_PARAM_INT32:
			((AP_Int32 *)ptr)->set(def);
			break;
		case AP_PARAM_FLOAT:
			((AP_Float *)ptr)->set(def);
			break;
		case AP_PARAM_VECTOR3F:
			((AP_Vector3f *)ptr)->set(Vector3f{def, def, def});
			break;
		default:
			break;
		}
	}
}
template <typename T, ap_var_type PT>
void AP_ParamTBase<T, PT>::set_and_default(const T &v)
{
	this->set(v);    /* no saved defaults here; the value is what EKF3 reads back (its IMU mask) */
}
template class AP_ParamTBase<int8_t, AP_PARAM_INT8>;

/* ── the upstream example's other stubs ───────────────────────────────────────────────────────────────────────── */
int AP_HAL::Util::vsnprintf(char *, size_t, char const *, va_list) { return -1; }
void *nologger = nullptr;
AP_Logger &AP::logger()
{
	return *((AP_Logger *)nologger);  // as upstream: never dereferenced on this path
}
void AP_Logger::WriteBlock(void const *, unsigned short) {}
/* each HAL port defines this (SITL: notes its start time; ESP32: empty). Natively the SITL HAL supplies it. */
void AP_HAL::init() {}
/* AP_DAL_InertialSensor::handle_message(log_RISI) reads the IMU's position offset through AP::ins() (Replay links
 * the real AP_InertialSensor). The read is an inline array lookup, so zeroed storage of the right size and alignment
 * answers "IMU at the reference point, no lever arm" — the same kind of placeholder as upstream's AP::logger(). */
alignas(AP_InertialSensor) static uint8_t ins_zero[sizeof(AP_InertialSensor)];
AP_InertialSensor &AP::ins()
{
	return *reinterpret_cast<AP_InertialSensor *>(ins_zero);
}

/* EKF3 allocates its cores and buffers through hal.util->malloc_type() (AP_DAL.cpp), so unlike the upstream example
 * (which never gets that far) the HAL needs a Util. AP_HAL::Util's own defaults are calloc/free; only the hardware
 * clock pair is pure virtual. */
/* AP_HAL/Util.cpp's one other virtual (its vsnprintf is stubbed above, as upstream): nothing arms here */
void AP_HAL::Util::set_soft_armed(const bool b)
{
	soft_armed = b;
}

class ZephyrUtil : public AP_HAL::Util {
public:
	void set_hw_rtc(uint64_t) override {}
	uint64_t get_hw_rtc() const override { return 0; }
};
static ZephyrUtil zutil;

class AP_HAL_DAL_Standalone : public AP_HAL::HAL {
public:
	AP_HAL_DAL_Standalone()
		/* every driver nullptr but util (the 21st); the list follows HAL.h's own #ifs (SITL has 26, this fewer) */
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
AP_HAL_DAL_Standalone _hal;
const AP_HAL::HAL &hal = _hal;

NavEKF3 navekf3;

/* ── the run ──────────────────────────────────────────────────────────────────────────────────────────────────── */
#define RATE_HZ 400
#define SECONDS 30
#ifndef ROLL_DEG
#define ROLL_DEG 10.0f
#endif
#ifndef PITCH_DEG
#define PITCH_DEG 5.0f
#endif

static size_t heap_used(size_t *free_b)
{
	struct sys_memory_stats s;

	if (malloc_runtime_stats_get(&s) != 0) {
		return (size_t)-1;
	}
	if (free_b) {
		*free_b = s.free_bytes;
	}
	return s.allocated_bytes;
}

static unsigned us(uint64_t cycles)
{
	return (unsigned)(cycles * 1000000ULL / sys_clock_hw_cycles_per_sec());
}

int main(void)
{
	printk("EKF3 build check (ArduPilot NavEKF3 + AP_DAL, HAL_BOARD_EMPTY) on %s\n", CONFIG_BOARD_TARGET);
	printk("sizeof(NavEKF3) = %u B, sizeof(NavEKF3_core) = %u B, sizeof(AP_DAL) = %u B\n",
	       (unsigned)sizeof(NavEKF3), (unsigned)sizeof(NavEKF3_core), (unsigned)sizeof(AP_DAL));

	AP_DAL &dal = AP::dal();
	size_t free_b = 0;
	size_t h0 = heap_used(&free_b);

	log_RFRN st {};
	st.EAS2TAS = 1.0f;
	st.available_memory = free_b;                       /* EKF3 refuses to start without room for its cores */
	st.vehicle_class = (uint8_t)AP_DAL::VehicleClass::FIXED_WING;
	st.ekf_type = 3;
	dal.handle_message(st);

	const float dt = 1.0f / RATE_HZ;
	log_RISH ins {};
	ins.loop_rate_hz = RATE_HZ;
	ins.loop_delta_t = dt;
	ins.accel_count = 1;
	ins.gyro_count = 1;
	dal.handle_message(ins);

	/* a GPS that is connected but has no fix — what a box sees on the ground before lock. EKF3's default sources
	 * use GPS, and setup_core() will not start a core until the GPS reports its lag (AP_NavEKF3_core.cpp). */
	log_RGPH gh {};
	gh.num_sensors = 1;
	gh.primary_sensor = 0;
	dal.handle_message(gh);
	log_RGPI gi {};
	gi.lag_sec = 0.2f;
	gi.get_lag_returncode = 1;
	gi.status = 1;                                      /* AP_GPS NO_FIX (AP_GPS_FixType::NONE); 0 = NO_GPS */
	gi.instance = 0;
	dal.handle_message(gi);

	/* a stationary IMU at roll R, pitch P (NED body axes): the specific force is -g rotated into the body */
	const float r = radians(ROLL_DEG), p = radians(PITCH_DEG);
	const Vector3f f(GRAVITY_MSS * sinf(p), -GRAVITY_MSS * sinf(r) * cosf(p), -GRAVITY_MSS * cosf(r) * cosf(p));

	bool init = false;
	int init_at = -1;
	size_t h_init = 0;
	uint64_t upd_cycles = 0, upd_max = 0;
	unsigned updates = 0;

	for (int i = 0; i < RATE_HZ * SECONDS; i++) {
		log_RFRH fr {};
		fr.time_us = 1000000ULL + (uint64_t)i * (1000000ULL / RATE_HZ);
		dal.handle_message(fr);
		log_RISI s {};
		s.delta_velocity = f * dt;
		s.delta_angle = Vector3f();
		s.delta_velocity_dt = dt;
		s.delta_angle_dt = dt;
		s.use_accel = s.use_gyro = 1;
		s.get_delta_velocity_ret = s.get_delta_angle_ret = 1;
		s.instance = 0;
		dal.handle_message(s);

		if (!init) {                                    /* as AP_DAL::handle_message(log_RFRF...) does in Replay */
			init = navekf3.InitialiseFilter();
			if (init) {
				init_at = i;
				h_init = heap_used(nullptr);
			}
		}
		if (init) {
			uint32_t c0 = k_cycle_get_32();

			navekf3.UpdateFilter();
			uint32_t c = k_cycle_get_32() - c0;

			upd_cycles += c;
			upd_max = c > upd_max ? c : upd_max;
			updates++;
		}
	}

	Vector3f e;
	navekf3.getEulerAngles(e);
	size_t h1 = heap_used(nullptr);
	size_t stack_unused = 0;

	k_thread_stack_space_get(k_current_get(), &stack_unused);
	printk("InitialiseFilter() true at frame %d; %u UpdateFilter() calls over %u s of IMU at %u Hz\n", init_at,
	       updates, SECONDS, RATE_HZ);
	printk("heap (EKF3 cores + their buffers): %u B before, %u B after init, %u B at end\n", (unsigned)h0,
	       (unsigned)h_init, (unsigned)h1);
	printk("main stack: %u of %u B used (peak)\n", (unsigned)(CONFIG_MAIN_STACK_SIZE - stack_unused),
	       (unsigned)CONFIG_MAIN_STACK_SIZE);
	printk("UpdateFilter(): mean %u us, max %u us (%u Hz cycle counter, THIS target)\n",
	       updates ? us(upd_cycles / updates) : 0, us(upd_max), (unsigned)sys_clock_hw_cycles_per_sec());
	printk("attitude fed: roll %.2f pitch %.2f deg; EKF3 says: roll %.2f pitch %.2f deg; healthy() = %d\n",
	       (double)ROLL_DEG, (double)PITCH_DEG, (double)degrees(e.x), (double)degrees(e.y), navekf3.healthy());
	printk("EKF3 CHECK DONE\n");
	return 0;
}
