/*
 * box_ekf.cpp — see box_ekf.h.
 *
 * The ArduPilot stubs (AP_Param defaults, a HAL whose only driver is a Util, no logger) are zephyr/ekf3-sizecheck's
 * src/main.cpp ones, adapted from ArduPilot's libraries/AP_DAL/examples/AP_DAL_Standalone (GPLv3, as ArduPilot).
 * The messages follow ArduPilot @fa6c8232d4: ATTITUDE GCS_Common.cpp send_attitude, ATTITUDE_QUATERNION
 * send_attitude_quaternion, EKF_STATUS_REPORT AP_AHRS.cpp send_ekf_status_report, WIND ArduPlane
 * GCS_MAVLink_Plane.cpp send_wind, VFR_HUD GCS_Common.cpp send_vfr_hud with ArduPlane's vfr_hud_airspeed (the
 * AP_AHRS EKF3-synthetic airspeed: |velocity - wind|, else 0), GLOBAL_POSITION_INT send_global_position_int. What
 * AP_AHRS would add over EKF3 (DCM fallback, home) the box does not have yet: see README "what is not here".
 */
#include <AP_DAL/AP_DAL.h>
#include <AP_NavEKF3/AP_NavEKF3.h>
#include <AP_NavEKF3/AP_NavEKF3_core.h>
#include <AP_Logger/AP_Logger.h>
#include <AP_InertialSensor/AP_InertialSensor.h>
#include <AP_Common/Location.h>

#include "box_ekf.h"

/* ── AP_Param: defaults only (AP_Param.cpp setup_object_defaults, no overrides, no storage) ───────────────── */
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
		case AP_PARAM_INT8: ((AP_Int8 *)ptr)->set(def); break;
		case AP_PARAM_INT16: ((AP_Int16 *)ptr)->set(def); break;
		case AP_PARAM_INT32: ((AP_Int32 *)ptr)->set(def); break;
		case AP_PARAM_FLOAT: ((AP_Float *)ptr)->set(def); break;
		case AP_PARAM_VECTOR3F: ((AP_Vector3f *)ptr)->set(Vector3f{def, def, def}); break;
		default: break;
		}
	}
}
template <typename T, ap_var_type PT>
void AP_ParamTBase<T, PT>::set_and_default(const T &v)
{
	this->set(v);
}
template class AP_ParamTBase<int8_t, AP_PARAM_INT8>;

int AP_HAL::Util::vsnprintf(char *, size_t, char const *, va_list) { return -1; }
void *nologger = nullptr;
AP_Logger &AP::logger()
{
	return *((AP_Logger *)nologger);
}
void AP_Logger::WriteBlock(void const *, unsigned short) {}
void AP_HAL::init() {}
alignas(AP_InertialSensor) static uint8_t ins_zero[sizeof(AP_InertialSensor)];
AP_InertialSensor &AP::ins()
{
	return *reinterpret_cast<AP_InertialSensor *>(ins_zero);
}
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

static NavEKF3 navekf3;
static bool running;
static Vector3f gyro_now;       /* the IMU's rate this frame (rad/s): AP_AHRS get_gyro() is it less EKF3's bias */
static Vector3f force_now;      /* its specific force (m/s/s) */

/* ── the synthetic motion: stationary (no translation, so the specific force is -g in body axes), pitch held at
 *    5 deg, roll swinging 10 +- 8 deg over 12 s. With pitch and yaw constant the body rate is (roll rate, 0, 0). ── */
static const float PITCH = radians(5.0f);
static float roll_at(double t)
{
	float ph = (float)(t / 12.0);  /* the phase in float: ArduPilot's AP_HAL_Macros.h bans double sin() */

	ph -= floorf(ph);
	return radians(10.0f) + radians(8.0f) * sinf(2.0f * (float)M_PI * ph);
}
static Vector3f force_at(float r)
{
	return Vector3f(GRAVITY_MSS * sinf(PITCH), -GRAVITY_MSS * sinf(r) * cosf(PITCH),
			-GRAVITY_MSS * cosf(r) * cosf(PITCH));
}

extern "C" void box_ekf_truth(uint32_t i, float *roll_deg, float *pitch_deg)
{
	*roll_deg = degrees(roll_at((double)i / BOX_IMU_HZ));
	*pitch_deg = degrees(PITCH);
}

extern "C" void box_ekf_begin(size_t heap_free)
{
	AP_DAL &dal = AP::dal();
	log_RFRN st{};

	st.EAS2TAS = 1.0f;
	st.available_memory = heap_free;
	st.vehicle_class = (uint8_t)AP_DAL::VehicleClass::FIXED_WING;
	st.ekf_type = 3;
	dal.handle_message(st);

	log_RISH ins{};
	ins.loop_rate_hz = BOX_IMU_HZ;
	ins.loop_delta_t = 1.0f / BOX_IMU_HZ;
	ins.accel_count = 1;
	ins.gyro_count = 1;
	dal.handle_message(ins);

	/* a GPS that is connected with no fix (EKF3 will not start a core before the GPS reports its lag) */
	log_RGPH gh{};
	gh.num_sensors = 1;
	gh.primary_sensor = 0;
	dal.handle_message(gh);
	log_RGPI gi{};
	gi.lag_sec = 0.2f;
	gi.get_lag_returncode = 1;
	gi.status = 1;
	gi.instance = 0;
	dal.handle_message(gi);
}

extern "C" bool box_ekf_step(uint32_t i)
{
	AP_DAL &dal = AP::dal();
	const float dt = 1.0f / BOX_IMU_HZ;
	const double t0 = (double)i / BOX_IMU_HZ, t1 = (double)(i + 1) / BOX_IMU_HZ;
	const float r0 = roll_at(t0), r1 = roll_at(t1);

	log_RFRH fr{};
	fr.time_us = 1000000ULL + (uint64_t)i * (1000000ULL / BOX_IMU_HZ);
	dal.handle_message(fr);
	log_RISI s{};
	s.delta_velocity = force_at(roll_at(0.5 * (t0 + t1))) * dt;
	s.delta_angle = Vector3f(r1 - r0, 0, 0);
	s.delta_velocity_dt = dt;
	s.delta_angle_dt = dt;
	s.use_accel = s.use_gyro = 1;
	s.get_delta_velocity_ret = s.get_delta_angle_ret = 1;
	s.instance = 0;
	dal.handle_message(s);
	gyro_now = s.delta_angle / dt;
	force_now = s.delta_velocity / dt;

	if (!running) {
		running = navekf3.InitialiseFilter();
	}
	if (running) {
		navekf3.UpdateFilter();
	}
	return running;
}

extern "C" void box_ekf_msgs(struct box_msgs *m, uint32_t boot_ms)
{
	*m = {};
	Vector3f e, bias, vel, wind;
	Quaternion q;

	navekf3.getEulerAngles(e);
	navekf3.getGyroBias(-1, bias);
	navekf3.getQuaternion(q);
	navekf3.getVelNED(vel);
	const bool have_wind = navekf3.getWind(wind);
	const Vector3f omega = gyro_now - bias;

	/* ATTITUDE: millis, roll/pitch/yaw rad, the corrected gyro */
	m->att = {boot_ms, e.x, e.y, e.z, omega.x, omega.y, omega.z};
	/* ATTITUDE_QUATERNION: q1..q4 as get_quaternion gives them, the same rates */
	m->att_q = {boot_ms, q.q1, q.q2, q.q3, q.q4, omega.x, omega.y, omega.z};

	/* EKF_STATUS_REPORT: AP_AHRS::send_ekf_status_report, flags built bit for bit */
	nav_filter_status fs;
	float velVar, posVar, hgtVar, tasVar, terrVar;
	Vector3f magVar;
	Vector2f offset;

	navekf3.getFilterStatus(fs);
	m->ekf_ok = navekf3.getVariances(velVar, posVar, hgtVar, magVar, tasVar, offset) &&
		    navekf3.getTerrainAltVariance(terrVar);
	if (m->ekf_ok) {
		uint16_t f = 0;

		f |= fs.flags.attitude ? 1 : 0;                 /* EKF_ATTITUDE */
		f |= fs.flags.horiz_vel ? 2 : 0;                /* EKF_VELOCITY_HORIZ */
		f |= fs.flags.vert_vel ? 4 : 0;                 /* EKF_VELOCITY_VERT */
		f |= fs.flags.horiz_pos_rel ? 8 : 0;            /* EKF_POS_HORIZ_REL */
		f |= fs.flags.horiz_pos_abs ? 16 : 0;           /* EKF_POS_HORIZ_ABS */
		f |= fs.flags.vert_pos ? 32 : 0;                /* EKF_POS_VERT_ABS */
		f |= fs.flags.terrain_alt ? 64 : 0;             /* EKF_POS_VERT_AGL */
		f |= fs.flags.const_pos_mode ? 128 : 0;         /* EKF_CONST_POS_MODE */
		f |= fs.flags.pred_horiz_pos_rel ? 256 : 0;     /* EKF_PRED_POS_HORIZ_REL */
		f |= fs.flags.pred_horiz_pos_abs ? 512 : 0;     /* EKF_PRED_POS_HORIZ_ABS */
		f |= !fs.flags.initalized ? 1024 : 0;           /* EKF_UNINITIALIZED */
		f |= fs.flags.gps_glitching ? (1 << 15) : 0;
		m->ekf = {f, velVar, posVar, hgtVar, fmaxf(fmaxf(magVar.x, magVar.y), magVar.z), terrVar, tasVar};
	}

	/* WIND (ArduPlane): the direction it comes from, horizontal speed, vertical; zero while EKF3 has no wind states */
	if (!have_wind) {
		wind.zero();
	}
	m->wind = {degrees(atan2f(-wind.y, -wind.x)), wind.xy().length(), wind.z};

	/* VFR_HUD: ArduPlane's airspeed = AP_AHRS EKF3-synthetic EAS (|vel - wind|, AHRS_WIND_MAX 0: >= 0, EAS2TAS 1),
	 * else 0 ("lying is worst"); groundspeed |vel.xy|; heading (int16)yaw deg; no throttle; alt from the location */
	Location loc;
	const bool have_loc = navekf3.getLLH(loc);

	m->airspeed_ok = have_wind;
	m->hud = {have_wind ? MAX(0.0f, (vel - wind).length()) : 0.0f, vel.xy().length(), (int16_t)degrees(e.z), 0,
		  have_loc ? loc.alt * 0.01f : 0.0f, -vel.z};

	/* GLOBAL_POSITION_INT: sent stale as ArduPilot does (zeros before a position); relative alt from the EKF origin
	 * (the box has no home yet); hdg the yaw in centidegrees 0..35999 (AP_AHRS update_cd_values) */
	postype_t posD = 0;
	navekf3.getPosD(posD);
	int32_t ycd = (int32_t)(degrees(e.z) * 100);

	if (ycd < 0) {
		ycd += 36000;
	}
	m->gp = {boot_ms, have_loc ? loc.lat : 0, have_loc ? loc.lng : 0, have_loc ? loc.alt * 10 : 0,
		 (int32_t)(-posD * 1000.0f), (int16_t)(vel.x * 100), (int16_t)(vel.y * 100), (int16_t)(vel.z * 100),
		 (uint16_t)ycd};
}

/* the vault's IMU sample, scaled as the CM5's ins_tap.c scales ArduPilot's (2048 LSB/g, 16.4 LSB/dps, rint, clamped) */
static int16_t lsb(double x)
{
	double r = rint(x);

	return r > 32767 ? 32767 : r < -32768 ? -32768 : (int16_t)r;
}

extern "C" void box_ekf_imu(int16_t v[6])
{
	const double ka = 2048.0 / GRAVITY_MSS, kg = RAD_TO_DEG * 16.4;

	for (int k = 0; k < 3; k++) {
		v[k] = lsb((double)force_now[k] * ka);
		v[3 + k] = lsb((double)gyro_now[k] * kg);
	}
}
