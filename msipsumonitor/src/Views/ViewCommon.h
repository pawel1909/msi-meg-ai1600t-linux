#pragma once

// View helpers (request state, required psud
// version, time ranges).

#include "Core/ApiClient.h"
#include "TelemetryTypes.h"
#include "Localization/Loc.h"

#include <array>
#include <cstdint>

namespace ViewCommon
{
struct RangeOption
{
    std::int64_t seconds;
    Ui::TextId label;
};

// Ranges of Analytics and Events (1 min ... 1 year).
inline constexpr std::array<RangeOption, 10> Ranges{{
    {60, Ui::TextId::Range1m},
    {300, Ui::TextId::Range5m},
    {900, Ui::TextId::Range15m},
    {3600, Ui::TextId::Range1h},
    {6 * 3600, Ui::TextId::Range6h},
    {24 * 3600, Ui::TextId::Range24h},
    {7 * 86400, Ui::TextId::Range7d},
    {30 * 86400, Ui::TextId::Range30d},
    {90 * 86400, Ui::TextId::Range90d},
    {365 * 86400, Ui::TextId::Range1y},
}};

[[nodiscard]] std::int64_t NowUtc() noexcept;
[[nodiscard]] const char* PsudForRevision(int revision) noexcept;

// Draws a note and returns false when psud lacks the required API revision
// (or does not answer). An unavailable feature is not an error.
[[nodiscard]] bool RequireApi(const TelemetrySnapshot& snapshot, int revision);

// Row of range buttons; returns true on a change.
bool RangeButtons(const char* id, int& index, int first = 0,
                  int last = static_cast<int>(Ranges.size()) - 1);

// Request state under the view header: "Loading..." or an error.
// Returns true when body holds a result to show.
bool ResponseState(const ApiResponse& response);

// Greyed text with a value - helper for summary lines.
void Hint(const char* text);
} // namespace ViewCommon
