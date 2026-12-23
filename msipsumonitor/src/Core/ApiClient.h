#pragma once

// Asynchronous client for the "slow" view requests (analytics, events,
// diagnostics, psud settings). It has its own thread and libcurl handle,
// so it never blocks reading /telemetry/latest (PSU, a separate
// thread) or the render loop. Requests are identified by a key:
// a new request for the same key replaces a waiting one (e.g. a quick range
// change), and a result gets a new revision. A view copies the result only
// when the revision changes.

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

struct ApiResponse
{
    enum class State
    {
        Idle,       // not requested yet
        Loading,    // request queued or running (body = previous result)
        Ok,
        Error
    };

    State state = State::Idle;
    std::string path;           // path and query parameters
    nlohmann::json body;        // only when Ok
    std::string error;
    long httpStatus = 0;
    double elapsedMs = 0.0;
    std::int64_t fetchedUtc = 0;
    std::uint64_t revision = 0;
};

class ApiClient
{
public:
    // wake: called from the worker thread after every result (e.g.
    // glfwPostEmptyEvent), so that the render loop draws a frame.
    explicit ApiClient(std::string baseUrl, std::function<void()> wake = {});
    ~ApiClient();

    ApiClient(const ApiClient&) = delete;
    ApiClient& operator=(const ApiClient&) = delete;

    void Start();
    void Stop() noexcept;

    // Adds a GET request baseUrl + path (path starts with "/api/").
    void Request(const std::string& key, std::string path,
                 long timeoutMs = 10000L,
                 std::size_t responseLimit = 8U * 1024U * 1024U);

    // POST baseUrl + path with a JSON body (session writes). The result is under
    // the key as for Request; a POST request is never merged with another.
    void Post(const std::string& key, std::string path, std::string payload,
              long timeoutMs = 10000L);

    // Copies the state of a key when its revision differs from knownRevision.
    [[nodiscard]] bool CopyIfChanged(const std::string& key,
                                     std::uint64_t& knownRevision,
                                     ApiResponse& destination) const;
    [[nodiscard]] ApiResponse Get(const std::string& key) const;
    [[nodiscard]] const std::string& BaseUrl() const noexcept { return baseUrl_; }

private:
    struct Pending
    {
        std::string key;
        std::string path;
        long timeoutMs;
        std::size_t limit;
        bool post = false;
        std::string payload;
    };

    void WorkerLoop(std::stop_token stopToken);

    std::string baseUrl_;
    std::function<void()> wake_;
    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
    std::deque<Pending> queue_;
    std::map<std::string, ApiResponse> results_;
    std::uint64_t nextRevision_ = 1;
    std::jthread worker_;
};
