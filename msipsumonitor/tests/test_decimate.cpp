// Min/max decimation - point limit, peaks and gaps preserved.
#include "Core/Decimate.h"
#include "test_check.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

int main()
{
    const double nan = std::numeric_limits<double>::quiet_NaN();
    XYSeries output;

    // Few points: a 1:1 copy.
    std::vector<double> x{1, 2, 3}, y{5, nan, 7};
    DecimateMinMax(x, y, 2000, output);
    CHECK(output.x == x && output.y.size() == 3U && std::isnan(output.y[1]));

    // 100,000 points of a sine with one peak and one gap.
    std::vector<double> bigX, bigY;
    for (int i = 0; i < 100000; ++i)
    {
        bigX.push_back(i);
        bigY.push_back(std::sin(i / 500.0) * 100.0);
    }
    bigY[54321] = 5000.0;                    // pik
    for (int i = 70000; i < 70010; ++i)
        bigY[i] = nan;                       // przerwa
    DecimateMinMax(bigX, bigY, 2000, output);
    CHECK(output.x.size() == output.y.size());
    CHECK(output.y.size() <= 2000U + 4U);
    CHECK(std::find(output.y.begin(), output.y.end(), 5000.0) != output.y.end());
    CHECK(std::count_if(output.y.begin(), output.y.end(), [](double v) { return std::isnan(v); }) == 1);
    // The minimum and maximum of the whole series stay.
    double minimum = 1e9, maximum = -1e9;
    for (double v : output.y)
        if (!std::isnan(v))
        {
            minimum = std::min(minimum, v);
            maximum = std::max(maximum, v);
        }
    CHECK(minimum < -99.9 && maximum == 5000.0);
    // Time increases (required by ImPlot).
    CHECK(std::is_sorted(output.x.begin(), output.x.end()));

    // 3600 samples (GUI history): shape and extremes preserved.
    std::vector<double> hx, hy;
    for (int i = 0; i < 3600; ++i)
    {
        hx.push_back(i);
        hy.push_back(i % 7);
    }
    DecimateMinMax(hx, hy, 2000, output);
    CHECK(output.y.size() <= 3600U);
    CHECK(*std::max_element(output.y.begin(), output.y.end()) == 6.0);

    DecimateMinMax(nullptr, nullptr, 0, 2000, output);
    CHECK(output.x.empty());
    return 0;
}
