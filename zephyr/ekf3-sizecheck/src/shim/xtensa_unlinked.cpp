/*
 * Link stubs for the Xtensa (ESP32-S3) build only. These functions belong to libraries this app does not build
 * (AP_AHRS, AP_Terrain, AP_CustomRotations). On AArch64 the linker's --gc-sections dropped every caller (Location's
 * altitude-frame and origin helpers, custom-rotation branches of Vector3::rotate and Quaternion::from_rotation), so
 * they were never needed; the Xtensa link keeps those callers' literal pools, and with them the references.
 * Each stub panics: if EKF3 ever reached one, the run would stop loudly rather than compute with a made-up value.
 */
#include <zephyr/kernel.h>
#include <AP_AHRS/AP_AHRS.h>
#include <AP_Terrain/AP_Terrain.h>
#include <AP_CustomRotations/AP_CustomRotations.h>

#define UNLINKED(what) do { printk("UNLINKED %s called\n", what); k_panic(); } while (0)

namespace AP {
AP_AHRS &ahrs()
{
	UNLINKED("AP::ahrs");
	__builtin_unreachable();
}
AP_Terrain *terrain()
{
	UNLINKED("AP::terrain");
	return nullptr;
}
AP_CustomRotations &custom_rotations()
{
	UNLINKED("AP::custom_rotations");
	__builtin_unreachable();
}
}

bool AP_AHRS::get_origin(Location &ret) const
{
	(void)ret;
	UNLINKED("AP_AHRS::get_origin");
	return false;
}

#if AP_TERRAIN_AVAILABLE
bool AP_Terrain::height_amsl(const Location &loc, float &height, bool corrected)
{
	(void)loc, (void)height, (void)corrected;
	UNLINKED("AP_Terrain::height_amsl");
	return false;
}
#endif

void AP_CustomRotations::from_rotation(enum Rotation r, QuaternionD &q)
{
	(void)r, (void)q;
	UNLINKED("AP_CustomRotations::from_rotation");
}
void AP_CustomRotations::from_rotation(enum Rotation r, Quaternion &q)
{
	(void)r, (void)q;
	UNLINKED("AP_CustomRotations::from_rotation");
}
void AP_CustomRotations::rotate(enum Rotation r, Vector3d &v)
{
	(void)r, (void)v;
	UNLINKED("AP_CustomRotations::rotate");
}
void AP_CustomRotations::rotate(enum Rotation r, Vector3f &v)
{
	(void)r, (void)v;
	UNLINKED("AP_CustomRotations::rotate");
}
