#pragma once

// Sessions view - start and stop of a measurement session (POST with CSRF
// protection, docs/SESSIONS.md), session list for a period, details with
// statistics and a power chart, and a comparison of 2-4 sessions (table +
// overlaid power charts against time since the session start).

#include "Core/ApiClient.h"
#include "Core/ApiTypes.h"
#include "TelemetryTypes.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct AppContext;

class SessionsView
{
public:
    explicit SessionsView(AppContext& context);
    void Draw();
    // Visual tests (--select-session): select the newest session once loaded
    // and compare the two newest.
    void SelectNewestOnLoad(bool compareTab) noexcept
    {
        selectNewest_ = true;
        compareOnLoad_ = compareTab;
    }

private:
    struct PowerTrace
    {
        std::vector<double> x;        // minutes since the session start or UTC time
        std::vector<double> average;
        std::vector<double> minimum;
        std::vector<double> maximum;
    };

    void RequestIfNeeded(bool force);
    void Refresh();
    void DrawControl();
    void DrawStartForm();
    void DrawList(float height);
    void DrawDetails();
    void DrawCompare();
    void RequestDetail(std::int64_t id);
    void RequestCompare();
    void RequestTrace(const std::string& key, const SessionRecord& session);
    [[nodiscard]] bool ParseTrace(const ApiResponse& response, const SessionRecord& session,
                                  bool relative, PowerTrace& trace) const;
    [[nodiscard]] std::string SelectedProfile() const;

    AppContext& context_;
    int rangeIndex_ = 7;                         // 30 days
    std::string requestedSignature_;
    std::int64_t listRequestedAt_ = 0;
    std::int64_t currentRequestedAt_ = 0;

    std::uint64_t currentRevision_ = 0;
    std::uint64_t listRevision_ = 0;
    std::uint64_t profilesRevision_ = 0;
    std::uint64_t writeRevision_ = 0;
    std::uint64_t detailRevision_ = 0;
    std::uint64_t detailTraceRevision_ = 0;
    std::uint64_t compareRevision_ = 0;
    std::array<std::uint64_t, 4> compareTraceRevisions_{};

    ApiResponse currentResponse_;
    ApiResponse listResponse_;
    ApiResponse detailResponse_;
    ApiResponse detailTraceResponse_;
    ApiResponse compareResponse_;
    SessionCurrent current_;
    bool currentKnown_ = false;
    SessionList list_;
    SessionProfiles profiles_;
    std::string parseError_;

    // Formularz startu i stopu.
    int profileChoice_ = 0;                      // indeks w ProfileChoices()
    std::array<char, 33> customProfile_{};
    std::array<char, 81> name_{};
    std::array<char, 1001> note_{};
    std::array<char, 1001> stopNote_{};
    bool writePending_ = false;
    std::string writeMessage_;
    bool writeFailed_ = false;

    // Selection and comparison.
    bool selectNewest_ = false;
    std::int64_t selectedId_ = -1;
    SessionDetail detail_;
    bool detailKnown_ = false;
    std::int64_t detailRequestedAt_ = 0;
    PowerTrace detailTrace_;
    std::vector<std::int64_t> compareIds_;
    std::vector<SessionDetail> compare_;
    std::array<PowerTrace, 4> compareTraces_;
    bool compareOnLoad_ = false;
    int tabRequest_ = 0;                         // 1 = Details, 2 = Comparison
};
