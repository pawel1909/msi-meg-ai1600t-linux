#pragma once

// Events view - table of psud events with filters (type, level,
// period, active only) and details with a mini chart around the event.

#include "Core/ApiClient.h"
#include "Core/ApiTypes.h"
#include "TelemetryTypes.h"
#include "Widgets/PlotHelpers.h"

#include <array>
#include <cstdint>
#include <string>

struct AppContext;

class EventsView
{
public:
    explicit EventsView(AppContext& context);
    void Draw();
    // Visual tests (--select-event): select the newest event once loaded.
    void SelectNewestOnLoad() noexcept { selectNewest_ = true; }

private:
    [[nodiscard]] std::string ListPath(std::int64_t nowUtc) const;
    [[nodiscard]] std::string Signature() const;
    void RequestIfNeeded(bool force);
    void Refresh();
    void DrawFilters(bool& force);
    void DrawSummary();
    void DrawTable(float height);
    void DrawDetails();
    void RequestDetail(const EventRecord& event);

    AppContext& context_;
    int rangeIndex_ = 6;                          // 7 days
    std::array<bool, 6> types_{true, true, true, true, true, true};
    std::array<bool, 3> levels_{true, true, true};
    bool activeOnly_ = false;

    std::string requestedSignature_;
    std::int64_t requestedAt_ = 0;
    std::uint64_t listRevision_ = 0;
    std::uint64_t summaryRevision_ = 0;
    std::uint64_t detailRevision_ = 0;
    ApiResponse listResponse_;
    ApiResponse summaryResponse_;
    EventList list_;
    EventSummary summary_;
    std::string parseError_;

    bool selectNewest_ = false;
    std::int64_t selectedId_ = -1;
    EventRecord selected_;
    std::int64_t detailFrom_ = 0;
    std::int64_t detailTo_ = 0;
    std::size_t detailField_ = 0;
    bool detailFieldKnown_ = false;
    AggregateHistory detail_;
    AggregatePlotSeries detailSeries_;
    ApiResponse detailResponse_;
};
