#pragma once

// Main window - navigation sidebar, status bar and views.

#include <memory>

struct AppContext;
class OverviewView;
class AnalyticsView;
class EventsView;
class SessionsView;
class DiagnosticsView;
class SettingsView;
class AboutView;

class MainWindow
{
public:
    enum class View
    {
        Overview = 0,
        Analytics,
        Events,
        Sessions,
        Diagnostics,
        Settings,
        About,
        Count
    };

    explicit MainWindow(AppContext& context);
    ~MainWindow();

    void Draw();
    // After a language change: views are created again (panel labels are
    // taken from Loc at construction).
    void RebuildViews();
    void SetView(View view) noexcept { currentView = view; }
    [[nodiscard]] static bool ParseView(const char* name, View& view) noexcept;
    // Visual tests: Analytics tab and event selection.
    bool SelectAnalyticsTab(const char* name);
    void SelectNewestEvent();
    void SelectNewestSession(bool compareTab);

private:
    void DrawSidebar(float width);
    void DrawStatusBar();
    void HandleShortcuts();

    AppContext& context;
    View currentView = View::Overview;
    std::unique_ptr<OverviewView> overview;
    std::unique_ptr<AnalyticsView> analytics;
    std::unique_ptr<EventsView> events;
    std::unique_ptr<SessionsView> sessions;
    std::unique_ptr<DiagnosticsView> diagnostics;
    std::unique_ptr<SettingsView> settings;
    std::unique_ptr<AboutView> about;
};
