#pragma once

// psud API response types used by the GUI views
// (/health, /version, /events, /events/summary, /diagnostics).
// The fields are described in docs/HTTP_API.md. Missing number = NaN, missing time = 0.

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

inline constexpr double NoValue = std::numeric_limits<double>::quiet_NaN();

struct HealthInfo
{
    bool available = false;
    std::string status;               // ok, degraded, disconnected, error
    std::vector<std::string> reasons;
    std::string source;               // hardware, simulated
    bool connected = false;
    std::int64_t serverTimeUtc = 0;
    bool hasLastSample = false;
    std::int64_t lastSampleAgeSeconds = 0;
    std::int64_t sampleIntervalMs = 0;
    std::int64_t staleAfterSeconds = 5;
    std::int64_t uptimeSeconds = 0;
    std::int64_t flushSeconds = 0;
    std::string databaseConnection;   // open, unavailable
};

struct VersionInfo
{
    bool available = false;
    std::string daemon;
    std::string libpsu;
    std::string apiPath;
    int apiRevision = 0;
    int schemaVersion = -1;           // -1 = null (database unavailable)
    int schemaSupported = -1;
    std::string psuModel;
    std::string source;
    std::string sqlite;
};

// Minimum API revisions for GUI features (HTTP_API.md).
namespace ApiRevision
{
inline constexpr int Health = 3;        // psud 1.4.0: /health, /version, /diagnostics
inline constexpr int Aggregate = 4;     // psud 1.5.0: /telemetry/aggregate, /storage
inline constexpr int Analytics = 5;     // psud 1.6.0: /analytics/*
inline constexpr int Events = 6;        // psud 1.7.0: /events*
inline constexpr int Sessions = 7;      // psud 1.8.0: /sessions*
} // namespace ApiRevision

struct EventRecord
{
    std::int64_t id = 0;
    std::string type;
    std::string rule;
    std::string parameter;            // pusty = null
    std::string level;                // info, warning, critical
    std::int64_t startUtc = 0;
    std::int64_t endUtc = 0;          // 0 = ongoing
    bool active = false;
    double durationSeconds = 0.0;
    double value = NoValue;
    double threshold = NoValue;
    std::int64_t occurrences = 1;
    std::string description;
};

struct EventList
{
    std::int64_t fromUtc = 0;
    std::int64_t toUtc = 0;
    std::vector<EventRecord> events;
    bool truncated = false;
    std::size_t skipped = 0;          // records with a bad structure
};

struct EventSummary
{
    bool available = false;
    std::int64_t total = 0;
    std::int64_t levelInfo = 0;
    std::int64_t levelWarning = 0;
    std::int64_t levelCritical = 0;
    std::int64_t activeCount = 0;
    std::int64_t activeInfo = 0;
    std::int64_t activeWarning = 0;
    std::int64_t activeCritical = 0;
    bool detection = true;
    std::string rulesSource;          // file, defaults, defaults_after_error, none
    std::string rulesPath;
    std::string rulesError;
};

struct DiagnosticCheck
{
    std::string id;
    std::string level;                // OK, INFO, WARNING, ERROR, CRITICAL
    std::string title;
    std::string detail;
};

struct DiagnosticsReport
{
    std::int64_t generatedUtc = 0;
    std::string overall;
    std::string health;
    std::string source;
    std::string daemon;
    std::vector<DiagnosticCheck> checks;
};

// Measurement sessions (/api/v1/sessions*, docs/SESSIONS.md).
struct SessionRecord
{
    std::int64_t id = 0;
    std::string profile;
    bool builtinProfile = false;
    std::string name;
    std::string note;
    std::int64_t startUtc = 0;
    std::int64_t stopUtc = 0;         // 0 = ongoing
    bool active = false;
    double durationSeconds = 0.0;
    std::string source;               // hardware, simulated
    std::string startClient;
    std::string stopClient;
};

// Order of session statistics fields as in the API (analytics.c).
namespace SessionField
{
inline constexpr std::size_t Count = 10;
inline constexpr const char* ApiNames[Count] = {
    "total_power_w", "efficiency_percent", "temperature_c",
    "voltage_12v", "current_12v", "voltage_5v", "current_5v",
    "voltage_3v3", "current_3v3", "fan_rpm"
};
} // namespace SessionField

struct SessionFieldStats
{
    double average = NoValue;
    double minimum = NoValue;
    double maximum = NoValue;
};

struct SessionStats
{
    bool available = false;
    std::string resolution;           // raw, 1m
    std::int64_t fromUtc = 0;
    std::int64_t toUtc = 0;
    double durationSeconds = 0.0;
    std::int64_t samples = 0;
    std::int64_t flaggedSamples = 0;
    std::int64_t validSamples = 0;
    double coveragePercent = NoValue;
    double energyWh = NoValue;
    SessionFieldStats fields[SessionField::Count];
    bool eventsAvailable = false;
    std::int64_t eventsTotal = 0;
    std::int64_t eventsInfo = 0;
    std::int64_t eventsWarning = 0;
    std::int64_t eventsCritical = 0;
};

struct SessionDetail
{
    SessionRecord session;
    SessionStats stats;
};

struct SessionList
{
    std::vector<SessionRecord> sessions;
    bool truncated = false;
    std::size_t skipped = 0;
};

struct SessionCurrent
{
    bool active = false;
    SessionRecord session;
    bool writable = false;
    std::string source;
};

struct SessionProfileUse
{
    std::string profile;
    bool builtin = false;
    std::int64_t count = 0;
    std::int64_t lastStartUtc = 0;
};

struct SessionProfiles
{
    std::string defaultProfile = "custom";
    std::vector<std::string> builtin;
    std::vector<SessionProfileUse> used;
};
