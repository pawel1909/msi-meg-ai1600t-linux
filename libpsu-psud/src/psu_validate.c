/*
 * Validation of a decoded sample.
 *
 * The result is the mask described in psu.h (flags, fields with a hard error,
 * fields with a warning). Hard flags (OUT_OF_RANGE, NON_FINITE)
 * exclude the sample from energy; IMPLAUSIBLE is only a warning, because
 * the E0 frame layout has not been confirmed on the Ai1600T yet.
 */

#include "psu_validate.h"

#include <math.h>
#include <stddef.h>

typedef struct {
    double value;
    psu_range_t range;
    uint32_t field;
} field_check_t;

uint32_t psu_validate(const psu_model_t *model, const psu_telemetry_t *t)
{
    field_check_t checks[10];
    uint32_t flags = 0u;
    uint32_t fields = 0u;
    uint32_t soft_fields = 0u;
    size_t index;

    if (t == NULL) {
        return PSU_QUALITY_PROTOCOL_ERROR;
    }
    if (model == NULL) {
        model = psu_model_default();
    }
    checks[0] = (field_check_t){t->total_power_w, model->total_power_w, PSU_FIELD_TOTAL_POWER};
    checks[1] = (field_check_t){t->efficiency_percent, model->efficiency_percent, PSU_FIELD_EFFICIENCY};
    checks[2] = (field_check_t){t->temperature_c, model->temperature_c, PSU_FIELD_TEMPERATURE};
    checks[3] = (field_check_t){t->voltage_12v, model->voltage_12v, PSU_FIELD_VOLTAGE_12V};
    checks[4] = (field_check_t){t->current_12v, model->current_12v, PSU_FIELD_CURRENT_12V};
    checks[5] = (field_check_t){t->voltage_5v, model->voltage_5v, PSU_FIELD_VOLTAGE_5V};
    checks[6] = (field_check_t){t->current_5v, model->current_5v, PSU_FIELD_CURRENT_5V};
    checks[7] = (field_check_t){t->voltage_3v3, model->voltage_3v3, PSU_FIELD_VOLTAGE_3V3};
    checks[8] = (field_check_t){t->current_3v3, model->current_3v3, PSU_FIELD_CURRENT_3V3};
    checks[9] = (field_check_t){t->fan_rpm, model->fan_rpm, PSU_FIELD_FAN};

    for (index = 0u; index < sizeof(checks) / sizeof(checks[0]); ++index) {
        if (!isfinite(checks[index].value)) {
            flags |= PSU_QUALITY_NON_FINITE;
            fields |= checks[index].field;
        } else if (checks[index].value < checks[index].range.minimum ||
                   checks[index].value > checks[index].range.maximum) {
            flags |= PSU_QUALITY_OUT_OF_RANGE;
            fields |= checks[index].field;
        }
    }

    /* Consistency checks: only for fields that passed the hard check. */
    if ((fields & PSU_FIELD_VOLTAGE_12V) == 0u &&
        (t->voltage_12v < PSU_CHECK_12V_MIN || t->voltage_12v > PSU_CHECK_12V_MAX)) {
        soft_fields |= PSU_FIELD_VOLTAGE_12V;
    }
    if ((fields & PSU_FIELD_VOLTAGE_5V) == 0u &&
        (t->voltage_5v < PSU_CHECK_5V_MIN || t->voltage_5v > PSU_CHECK_5V_MAX)) {
        soft_fields |= PSU_FIELD_VOLTAGE_5V;
    }
    if ((fields & PSU_FIELD_VOLTAGE_3V3) == 0u &&
        (t->voltage_3v3 < PSU_CHECK_3V3_MIN || t->voltage_3v3 > PSU_CHECK_3V3_MAX)) {
        soft_fields |= PSU_FIELD_VOLTAGE_3V3;
    }
    if ((fields & PSU_FIELD_EFFICIENCY) == 0u &&
        t->efficiency_percent > PSU_CHECK_EFFICIENCY_MAX) {
        soft_fields |= PSU_FIELD_EFFICIENCY;
    }
    if ((fields & PSU_FIELD_TEMPERATURE) == 0u &&
        (t->temperature_c < PSU_CHECK_TEMPERATURE_MIN ||
         t->temperature_c > PSU_CHECK_TEMPERATURE_MAX)) {
        soft_fields |= PSU_FIELD_TEMPERATURE;
    }
    if (soft_fields != 0u) {
        flags |= PSU_QUALITY_IMPLAUSIBLE;
    }
    return flags | (fields << PSU_QUALITY_FIELD_SHIFT) |
           (soft_fields << PSU_QUALITY_WARN_FIELD_SHIFT);
}

const char *psu_quality_name(uint32_t flag)
{
    switch (flag) {
    case PSU_QUALITY_OK:
        return "ok";
    case PSU_QUALITY_OUT_OF_RANGE:
        return "out_of_range";
    case PSU_QUALITY_NON_FINITE:
        return "non_finite";
    case PSU_QUALITY_IMPLAUSIBLE:
        return "implausible";
    case PSU_QUALITY_PROTOCOL_ERROR:
        return "protocol_error";
    default:
        return "unknown";
    }
}
