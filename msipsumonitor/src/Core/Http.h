#pragma once

// Shared HTTP GET + JSON client, used by both
// PSU and ApiClient. Rules from docs/HTTP_API.md:
// connection and total timeouts, response size limit,
// no redirects, Content-Type check.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string>

typedef void CURL;

namespace Http
{
struct Result
{
    bool success = false;
    long status = 0;          // HTTP code, 0 = no response
    double elapsedMs = 0.0;   // time of the whole request
    nlohmann::json body;
    std::string error;
};

// libcurl initialisation once per process (thread safe).
[[nodiscard]] bool GlobalInit();

// Performs a GET and parses JSON. For HTTP != 200 it adds the "error"
// field of the psud response ({"error":"description"}) to the error, if any.
[[nodiscard]] Result GetJson(CURL* curl, const std::string& url,
                             long timeoutMs, std::size_t responseLimit);
// POST with a JSON body (only /api/v1/sessions/start|stop). Sends
// X-PSU-Client: msipsumonitor and Content-Type: application/json.
[[nodiscard]] Result PostJson(CURL* curl, const std::string& url,
                              const std::string& payload, long timeoutMs,
                              std::size_t responseLimit);
} // namespace Http
