// Formatting of numbers, units and time.
#include "Core/Format.h"
#include "test_check.h"

#include <cmath>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <string>

int main()
{
    setenv("TZ", "UTC", 1);
    tzset();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    CHECK(Format::Number(12.345, 2, ',') == "12,35");
    CHECK(Format::Number(12.345, 2, '.') == "12.35");
    CHECK(Format::Number(nan, 2, ',') == "--");
    CHECK(Format::Number(std::numeric_limits<double>::infinity(), 1, ',') == "--");
    CHECK(Format::Number(-0.04, 1, ',') == "0,0");           // no "-0,0"
    CHECK(Format::Value(nan, 1, "W", ',') == "-- W");        // a missing value is never shown as 0
    CHECK(Format::Value(3.3, 2, "V", ',') == "3,30 V");

    // Power: 1 decimal below 100 W, then whole watts (like the widget).
    CHECK(Format::Power(41.25, ',') == "41,2 W" || Format::Power(41.25, ',') == "41,3 W");
    CHECK(Format::Power(99.94, '.') == "99.9 W");
    CHECK(Format::Power(412.4, ',') == "412 W");
    CHECK(Format::Power(nan, ',') == "-- W");

    CHECK(Format::Signed(5.0, 1, "W", ',') == "+5,0 W");
    CHECK(Format::Signed(-5.0, 1, "W", ',') == "-5,0 W");
    CHECK(Format::Signed(0.0, 1, "W", ',') == "0,0 W");
    CHECK(Format::Signed(0.01, 1, "%", ',') == "0,0 %");

    CHECK(Format::Duration(0) == "0 s");
    CHECK(Format::Duration(45) == "45 s");
    CHECK(Format::Duration(185) == "3 min 05 s");
    CHECK(Format::Duration(3900) == "1 h 05 min");
    CHECK(Format::Duration(3 * 86400 + 4 * 3600 + 59) == "3 d 4 h");
    CHECK(Format::Duration(-1) == "--");
    CHECK(Format::Duration(nan) == "--");

    CHECK(Format::LocalTime(1797186400) == "2026-12-13 18:26:40");
    CHECK(Format::LocalTime(1797186400, false) == "18:26:40");
    CHECK(Format::LocalTime(0) == "--");
    CHECK(Format::FileStamp(1797186400) == "20261213-182640");
    return 0;
}
