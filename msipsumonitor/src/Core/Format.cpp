#include "Core/Format.h"

#include <cmath>
#include <cstdio>
#include <ctime>

namespace Format
{
std::string Number(double value, int decimals, char decimalSeparator)
{
    if (!std::isfinite(value))
        return Missing;
    if (decimals < 0)
        decimals = 0;
    if (decimals > 6)
        decimals = 6;
    char buffer[64];
    const int length = std::snprintf(buffer, sizeof buffer, "%.*f", decimals, value);
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof buffer)
        return Missing;
    std::string text(buffer, static_cast<std::size_t>(length));
    // "-0" / "-0.0" after rounding looks like an error.
    if (text.front() == '-' && text.find_first_not_of("-0.") == std::string::npos)
        text.erase(0, 1);
    for (char& character : text)
        if (character == '.')
            character = decimalSeparator;
    return text;
}

std::string Value(double value, int decimals, const char* unit, char decimalSeparator)
{
    std::string text = Number(value, decimals, decimalSeparator);
    if (unit != nullptr && unit[0] != '\0')
    {
        text += ' ';
        text += unit;
    }
    return text;
}

int PowerDecimals(double watts) noexcept
{
    return std::isfinite(watts) && std::fabs(watts) < 100.0 ? 1 : 0;
}

std::string Power(double watts, char decimalSeparator)
{
    return Value(watts, PowerDecimals(watts), "W", decimalSeparator);
}

std::string Signed(double value, int decimals, const char* unit, char decimalSeparator)
{
    std::string text = Value(value, decimals, unit, decimalSeparator);
    const std::string number = Number(value, decimals, decimalSeparator);
    const bool zero = number.find_first_not_of("0.,") == std::string::npos;
    if (std::isfinite(value) && value > 0.0 && !zero)
        text.insert(text.begin(), '+');
    return text;
}

std::string Duration(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0)
        return Missing;
    const long long total = std::llround(seconds);
    char buffer[64];
    if (total < 60)
        std::snprintf(buffer, sizeof buffer, "%lld s", total);
    else if (total < 3600)
        std::snprintf(buffer, sizeof buffer, "%lld min %02lld s", total / 60, total % 60);
    else if (total < 86400)
        std::snprintf(buffer, sizeof buffer, "%lld h %02lld min", total / 3600, (total % 3600) / 60);
    else
        std::snprintf(buffer, sizeof buffer, "%lld d %lld h", total / 86400, (total % 86400) / 3600);
    return buffer;
}

std::string LocalTime(std::int64_t utcSeconds, bool withDate)
{
    if (utcSeconds <= 0)
        return Missing;
    const std::time_t time = static_cast<std::time_t>(utcSeconds);
    std::tm local{};
    if (localtime_r(&time, &local) == nullptr)
        return Missing;
    char buffer[32];
    std::strftime(buffer, sizeof buffer, withDate ? "%Y-%m-%d %H:%M:%S" : "%H:%M:%S", &local);
    return buffer;
}

std::string FileStamp(std::int64_t utcSeconds)
{
    const std::time_t time = static_cast<std::time_t>(utcSeconds);
    std::tm local{};
    if (localtime_r(&time, &local) == nullptr)
        return "0";
    char buffer[32];
    std::strftime(buffer, sizeof buffer, "%Y%m%d-%H%M%S", &local);
    return buffer;
}
} // namespace Format
