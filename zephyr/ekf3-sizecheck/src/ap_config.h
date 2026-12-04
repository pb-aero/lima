/* What ArduPilot's waf configure writes to build/<board>/ap_config.h and forces in with -include, cut to what these
 * libraries read. Values as waf found them for the SITL build of AP_DAL_Standalone (C++ <cmath> has isfinite & co
 * in std::), which holds for GCC's libstdc++ too. */
#pragma once
#define WAF_BUILD 1
#define _GNU_SOURCE 1        /* as waf's ap_config.h; picolibc hides M_SQRT1_2 & co. without it */
#define AP_SIM_ENABLED 0     /* waf: 1 for SITL, 0 for every hardware board */
#define __STDC_FORMAT_MACROS 1
#define HAVE_CMATH_ISFINITE 1
#define HAVE_CMATH_ISINF 1
#define HAVE_CMATH_ISNAN 1
#define NEED_CMATH_ISFINITE_STD_NAMESPACE 1
#define NEED_CMATH_ISINF_STD_NAMESPACE 1
#define NEED_CMATH_ISNAN_STD_NAMESPACE 1
