# Analytics

psud computes analytics on demand from the stored data, read-only
(`src/analytics.c`, `src/api_analytics.c`).

| Endpoint | Question |
|---|---|
| `/api/v1/analytics/load-profile` | how much time is spent at which power and load |
| `/api/v1/analytics/thermal` | how temperature and fan depend on power |
| `/api/v1/analytics/efficiency` | what efficiency the PSU reports at a given load |
| `/api/v1/analytics/rails` | how stable 12 V, 5 V and 3.3 V are against nominal |
| `/api/v1/analytics/dynamics` | how fast and how much power changes |
| `/api/v1/analytics/compare` | how two periods differ |

Parameters: [HTTP_API.md](HTTP_API.md).

## Source and accuracy

`resolution=auto` uses `raw` up to 1 day, `1m` up to 31 days and `1h` beyond.
Explicit limits: `raw` 7 days, `1m` 400 days, `1h` 3660 days.

- Samples with a hard quality flag (`quality & 11 ≠ 0`) are always excluded.
- **Exact at every resolution:** counts, averages, minima, maxima, energy from
  samples.
- **Approximate for `1m`/`1h`** (`"distribution": "bucket_means"`): histogram,
  load ranges, percentiles, standard deviation, correlation, scatter and
  estimated input power, because short peaks blur into the bucket mean. Use
  `resolution=raw` for exact distributions.
- `coverage_percent` = valid samples × current sampling period / range length.
- `aggregates_complete: false` means the backfill of old data is still running.
- What cannot be computed is `null`.

## Definitions

- **Standard deviation:** population, weighted. **Percentile:** nearest rank,
  always an actual value. **Correlation:** weighted Pearson.
- **Power bin:** `[k × bin_w; (k+1) × bin_w)`, `bin_w` 25–400 W (50).
- **Load ranges** relative to 1600 W: 0–10, 10–20, 20–50, 50–80, 80–100, ≥ 100 %.

### `load-profile`

`power_w` (avg, min, max, stddev, p50, p95, p99), `load_avg_percent`,
`load_max_percent`, `histogram[]`, `load_ranges[]`.

### `thermal`

`temperature_c`, `fan_rpm`, `correlation.power_temperature`,
`correlation.power_fan`, `bins[]`, and `scatter` when `points=1…2000`. The fan
has a semi-passive mode (0 rpm at low load), so read the correlation together
with the bins.

### `efficiency`

Uses only the efficiency **reported by the PSU**; psud does not measure it.
`input_power_estimated_w_avg` is the mean of `P / (η/100)` and
`losses_estimated_w_avg` the mean of `P / (η/100) − P`, both assuming that the
reported power is output power, which is not confirmed.

### `rails`

For `12v`, `5v`, `3v3`: `voltage_v`, `current_a`, `deviation_percent` from
nominal, `within_atx_band` (±5 %, for reference only) and
`outside_band_percent` (an upper bound for aggregates).

### `dynamics`

Always from raw samples. For windows of 1, 10 and 60 s: number of `pairs`,
`max_rise_w`, `max_fall_w` with times, and percentiles of the absolute change. A
data gap is not shown as a jump. Changes shorter than the sampling period, such
as microsecond ATX 3.x peaks, are not visible.

### `compare`

`preset=day|week|month` (the last period against the one before it) or explicit
`a_from`, `a_to`, `b_from`, `b_to`. Returns `a`, `b`, `delta` and
`delta_percent` for power, energy, load ranges, efficiency, temperature, fan and
voltages. Check `coverage_percent` of both periods before drawing conclusions.

## Cache and cost

Successful responses are cached for 60 s (16 entries) and then carry
`"cached": true`. Measured on synthetic data: a year of hour aggregates takes
10–16 ms, 7 days of raw samples about 0.3–0.4 s. Long queries hold the API
thread for that time.

1600 W, nominal voltages and ATX bands are constants in `analytics.c`/`.h`.
Change them when porting to another PSU model.
