#include "stats.h"

#include <inttypes.h>
#include <syslog.h>

void stats_record_read(psud_stats_t *stats, int result,
                       const psu_reading_t *reading)
{
    if (reading != NULL) {
        if (reading->attempts > 1u) {
            stats->retries += reading->attempts - 1u;
        }
        stats->drained_frames += reading->drained_frames;
    }
    if (result == PSU_OK) {
        ++stats->reads_ok;
        if (reading != NULL) {
            stats->last_success_utc = reading->telemetry.timestamp_utc;
            if (reading->quality != PSU_QUALITY_OK) {
                ++stats->flagged_samples;
            }
            if ((reading->quality & PSU_QUALITY_HARD_MASK) != 0u) {
                ++stats->hard_flagged_samples;
            }
        }
        return;
    }
    stats->last_error = result;
    switch (result) {
    case PSU_ERR_TIMEOUT:
        ++stats->timeouts;
        break;
    case PSU_ERR_PROTOCOL:
    case PSU_ERR_PARTIAL_TRANSFER:
        ++stats->protocol_errors;
        break;
    case PSU_ERR_NAK:
        ++stats->naks;
        break;
    case PSU_ERR_DISCONNECTED:
        ++stats->disconnects;
        break;
    default:
        ++stats->other_errors;
        break;
    }
}

void stats_log(const psud_stats_t *stats, int priority, const char *prefix)
{
    syslog(priority,
           "%s: reads=%" PRIu64 " flagged=%" PRIu64 " (hard=%" PRIu64 ")"
           " timeouts=%" PRIu64 " protocol=%" PRIu64 " nak=%" PRIu64
           " disconnects=%" PRIu64 " other=%" PRIu64 " init_failures=%" PRIu64
           " reconnects=%" PRIu64 " retries=%" PRIu64 " drained=%" PRIu64
           " ring_overwrites=%" PRIu64 " early_flushes=%" PRIu64
           " flush_failures=%" PRIu64 " last_success_utc=%" PRId64,
           prefix, stats->reads_ok, stats->flagged_samples,
           stats->hard_flagged_samples, stats->timeouts,
           stats->protocol_errors, stats->naks, stats->disconnects,
           stats->other_errors, stats->init_failures, stats->reconnects,
           stats->retries, stats->drained_frames, stats->ring_overwrites,
           stats->early_flushes, stats->flush_failures,
           stats->last_success_utc);
}
