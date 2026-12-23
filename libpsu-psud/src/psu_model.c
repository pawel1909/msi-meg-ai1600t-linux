/*
 * PSU model table.
 *
 * The ranges are "physically impossible for a working device" limits,
 * deliberately wide: a value outside them is certainly a read or decoding
 * error, so it gets PSU_QUALITY_OUT_OF_RANGE and is excluded from
 * energy integration. Narrower consistency checks (e.g. 12 V within the ATX
 * tolerance) are in psu_validate.c as the PSU_QUALITY_IMPLAUSIBLE warning.
 *
 * Ai1600T: rated 1600 W, 12 V up to about 133 A. The power and current limits
 * leave room for short excursions (ATX 3.x allows 200% power for 100 us;
 * the reading is averaged, so 2x the rated power is enough).
 */

#include "psu_model.h"

#include <stddef.h>

static const psu_model_t models[] = {
    {
        PSU_DEFAULT_VID, PSU_DEFAULT_PID, "MSI MEG Ai1600T PCIE5",
        {-10.0, 3200.0},  /* total_power_w */
        {0.0, 110.0},     /* efficiency_percent (>100 is only a warning) */
        {-20.0, 125.0},   /* temperature_c */
        {9.0, 15.0},      /* voltage_12v */
        {-2.0, 200.0},    /* current_12v */
        {3.5, 6.5},       /* voltage_5v */
        {-2.0, 40.0},     /* current_5v */
        {2.3, 4.5},       /* voltage_3v3 */
        {-2.0, 40.0},     /* current_3v3 */
        {0.0, 6000.0}     /* fan_rpm */
    }
};

const psu_model_t *psu_model_find(uint16_t vendor_id, uint16_t product_id)
{
    size_t index;

    for (index = 0u; index < sizeof(models) / sizeof(models[0]); ++index) {
        if (models[index].vendor_id == vendor_id &&
            models[index].product_id == product_id) {
            return &models[index];
        }
    }
    return NULL;
}

const psu_model_t *psu_model_default(void)
{
    return &models[0];
}
