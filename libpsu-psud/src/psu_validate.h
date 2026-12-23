#ifndef LIBPSU_PSU_VALIDATE_H
#define LIBPSU_PSU_VALIDATE_H

/*
 * Sample validation. Public: psu_validate(), psu_quality_name().
 * The consistency thresholds (warnings) are here because they do not depend on the model.
 */

#include "psu.h"

#define PSU_CHECK_12V_MIN 11.4  /* ATX: 12 V ±5% */
#define PSU_CHECK_12V_MAX 12.6
#define PSU_CHECK_5V_MIN 4.75
#define PSU_CHECK_5V_MAX 5.25
#define PSU_CHECK_3V3_MIN 3.135
#define PSU_CHECK_3V3_MAX 3.465
#define PSU_CHECK_EFFICIENCY_MAX 100.0
#define PSU_CHECK_TEMPERATURE_MIN 10.0
#define PSU_CHECK_TEMPERATURE_MAX 90.0

#endif
