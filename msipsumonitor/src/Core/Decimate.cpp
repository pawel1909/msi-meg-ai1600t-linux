#include "Core/Decimate.h"

#include <cmath>
#include <limits>

void DecimateMinMax(const double* x, const double* y, std::size_t count,
                    std::size_t maximumPoints, XYSeries& output)
{
    output.Clear();
    if (count == 0U)
        return;
    if (maximumPoints < 4U)
        maximumPoints = 4U;
    if (count <= maximumPoints)
    {
        output.x.assign(x, x + count);
        output.y.assign(y, y + count);
        return;
    }

    const std::size_t buckets = maximumPoints / 2U;
    const std::size_t bucketSize = (count + buckets - 1U) / buckets;
    output.x.reserve(maximumPoints + 16U);
    output.y.reserve(maximumPoints + 16U);

    constexpr std::size_t None = std::numeric_limits<std::size_t>::max();
    std::size_t minimum = None;
    std::size_t maximum = None;
    const auto flush = [&]() {
        if (minimum == None)
            return;
        const std::size_t first = minimum < maximum ? minimum : maximum;
        const std::size_t second = minimum < maximum ? maximum : minimum;
        output.x.push_back(x[first]);
        output.y.push_back(y[first]);
        if (second != first)
        {
            output.x.push_back(x[second]);
            output.y.push_back(y[second]);
        }
        minimum = None;
        maximum = None;
    };

    for (std::size_t index = 0U; index < count; ++index)
    {
        if (index % bucketSize == 0U)
            flush();
        if (!std::isfinite(y[index]))
        {
            flush();
            // A single NaN is enough for ImPlot to break the line.
            if (output.y.empty() || std::isfinite(output.y.back()))
            {
                output.x.push_back(x[index]);
                output.y.push_back(std::numeric_limits<double>::quiet_NaN());
            }
            continue;
        }
        if (minimum == None || y[index] < y[minimum])
            minimum = index;
        if (maximum == None || y[index] > y[maximum])
            maximum = index;
    }
    flush();
}
