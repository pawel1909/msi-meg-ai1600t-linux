#pragma once

// Decimation of a series for a chart (series > 2000 points).
// Min/max per bucket: every bucket keeps its smallest and
// largest point in time order, so peaks and shape are
// preserved. A NaN point (data gap, quality flag) always gets into
// the result, so gaps in the chart do not disappear.

#include <cstddef>
#include <vector>

inline constexpr std::size_t PlotPointLimit = 2000U;

struct XYSeries
{
    std::vector<double> x;
    std::vector<double> y;

    void Clear()
    {
        x.clear();
        y.clear();
    }
};

void DecimateMinMax(const double* x, const double* y, std::size_t count,
                    std::size_t maximumPoints, XYSeries& output);

inline void DecimateMinMax(const std::vector<double>& x, const std::vector<double>& y,
                           std::size_t maximumPoints, XYSeries& output)
{
    DecimateMinMax(x.data(), y.data(), x.size() < y.size() ? x.size() : y.size(),
                   maximumPoints, output);
}
