#include "Core/ApiClient.h"

#include "Core/Http.h"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <utility>

ApiClient::ApiClient(std::string baseUrl, std::function<void()> wake)
    : baseUrl_(std::move(baseUrl)), wake_(std::move(wake))
{
    while (!baseUrl_.empty() && baseUrl_.back() == '/')
        baseUrl_.pop_back();
}

ApiClient::~ApiClient()
{
    Stop();
}

void ApiClient::Start()
{
    if (worker_.joinable())
        return;
    worker_ = std::jthread([this](std::stop_token stopToken) { WorkerLoop(stopToken); });
}

void ApiClient::Stop() noexcept
{
    if (!worker_.joinable())
        return;
    worker_.request_stop();
    condition_.notify_all();
    worker_.join();
}

void ApiClient::Request(const std::string& key, std::string path,
                        long timeoutMs, std::size_t responseLimit)
{
    {
        std::scoped_lock lock(mutex_);
        const auto queued = std::find_if(queue_.begin(), queue_.end(),
                                         [&key](const Pending& pending) { return pending.key == key; });
        if (queued != queue_.end())
        {
            queued->path = path;
            queued->timeoutMs = timeoutMs;
            queued->limit = responseLimit;
            queued->post = false;
            queued->payload.clear();
        }
        else
        {
            queue_.push_back(Pending{key, path, timeoutMs, responseLimit, false, {}});
        }
        ApiResponse& result = results_[key];
        result.state = ApiResponse::State::Loading;
        result.path = std::move(path);
        result.revision = nextRevision_++;
    }
    condition_.notify_one();
}

void ApiClient::Post(const std::string& key, std::string path, std::string payload,
                     long timeoutMs)
{
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back(Pending{key, path, timeoutMs, 1024U * 1024U, true, std::move(payload)});
        ApiResponse& result = results_[key];
        result.state = ApiResponse::State::Loading;
        result.path = std::move(path);
        result.revision = nextRevision_++;
    }
    condition_.notify_one();
}

bool ApiClient::CopyIfChanged(const std::string& key, std::uint64_t& knownRevision,
                              ApiResponse& destination) const
{
    std::scoped_lock lock(mutex_);
    const auto iterator = results_.find(key);
    if (iterator == results_.end() || iterator->second.revision == knownRevision)
        return false;
    destination = iterator->second;
    knownRevision = iterator->second.revision;
    return true;
}

ApiResponse ApiClient::Get(const std::string& key) const
{
    std::scoped_lock lock(mutex_);
    const auto iterator = results_.find(key);
    return iterator == results_.end() ? ApiResponse{} : iterator->second;
}

void ApiClient::WorkerLoop(std::stop_token stopToken)
{
    CURL* const curl = Http::GlobalInit() ? curl_easy_init() : nullptr;
    while (!stopToken.stop_requested())
    {
        Pending pending;
        {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, stopToken, [this] { return !queue_.empty(); });
            if (stopToken.stop_requested())
                break;
            pending = std::move(queue_.front());
            queue_.pop_front();
        }

        Http::Result result;
        if (curl == nullptr)
            result.error = "libcurl initialisation failed";
        else
            result = pending.post
                         ? Http::PostJson(curl, baseUrl_ + pending.path, pending.payload, pending.timeoutMs,
                                          pending.limit)
                         : Http::GetJson(curl, baseUrl_ + pending.path, pending.timeoutMs, pending.limit);

        const std::int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        {
            std::scoped_lock lock(mutex_);
            ApiResponse& response = results_[pending.key];
            // The result of an outdated request (a newer one for the key is queued)
            // does not overwrite the Loading state of the new request.
            const bool superseded =
                response.path != pending.path ||
                std::any_of(queue_.begin(), queue_.end(),
                            [&pending](const Pending& queued) { return queued.key == pending.key; });
            if (!superseded)
            {
                response.state = result.success ? ApiResponse::State::Ok : ApiResponse::State::Error;
                response.body = result.success ? std::move(result.body) : nlohmann::json();
                response.error = std::move(result.error);
                response.httpStatus = result.status;
                response.elapsedMs = result.elapsedMs;
                response.fetchedUtc = nowUtc;
                response.revision = nextRevision_++;
            }
        }
        if (wake_)
            wake_();
    }
    if (curl != nullptr)
        curl_easy_cleanup(curl);
}
