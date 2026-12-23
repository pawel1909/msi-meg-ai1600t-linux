#pragma once

// Parsers of /health, /version, /events, /events/summary, /diagnostics
// responses and helpers for reading numbers from analytics responses.
// Same rule as in Parsers.h: bad header structure -> std::runtime_error;
// missing optional fields -> default values; a bad list record is
// skipped and counted.

#include "Core/ApiTypes.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ApiParsers
{
using Json = nlohmann::json;

[[nodiscard]] HealthInfo ParseHealth(const Json& body);
[[nodiscard]] VersionInfo ParseVersion(const Json& body);
[[nodiscard]] EventRecord ParseEvent(const Json& object);
[[nodiscard]] EventList ParseEvents(const Json& body);
[[nodiscard]] EventSummary ParseEventSummary(const Json& body);
[[nodiscard]] DiagnosticsReport ParseDiagnostics(const Json& body);

// Measurement sessions.
[[nodiscard]] SessionRecord ParseSession(const Json& object);
[[nodiscard]] SessionStats ParseSessionStats(const Json& object);
[[nodiscard]] SessionDetail ParseSessionDetail(const Json& body);   // {"session","stats"}
[[nodiscard]] SessionList ParseSessions(const Json& body);
[[nodiscard]] SessionCurrent ParseSessionCurrent(const Json& body);
[[nodiscard]] SessionProfiles ParseSessionProfiles(const Json& body);
[[nodiscard]] std::vector<SessionDetail> ParseSessionCompare(const Json& body);
// Body of POST /sessions/start (empty fields omitted); nlohmann escapes characters.
[[nodiscard]] std::string SessionStartPayload(const std::string& profile, const std::string& name,
                                              const std::string& note);
[[nodiscard]] std::string SessionStopPayload(std::int64_t id, const std::string& note);

// A number from an object; null, missing or wrong type -> NaN.
[[nodiscard]] double Number(const Json& object, std::string_view key) noexcept;
// A number from a nested object object[outer][inner].
[[nodiscard]] double Number(const Json& object, std::string_view outer,
                            std::string_view inner) noexcept;
[[nodiscard]] std::int64_t Integer(const Json& object, std::string_view key,
                                   std::int64_t fallback = 0) noexcept;
[[nodiscard]] std::string String(const Json& object, std::string_view key,
                                 std::size_t maximumLength = 4096);
[[nodiscard]] bool Boolean(const Json& object, std::string_view key,
                           bool fallback = false) noexcept;
} // namespace ApiParsers
