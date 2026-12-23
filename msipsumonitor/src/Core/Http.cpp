#include "Core/Http.h"

#include "Localization/Loc.h"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <string_view>

namespace Http
{
namespace
{
constexpr long ConnectTimeoutMs = 300L;

class CurlRuntime
{
public:
    CurlRuntime() noexcept
        : ready_(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK)
    {
    }

    ~CurlRuntime()
    {
        if (ready_)
            curl_global_cleanup();
    }

    CurlRuntime(const CurlRuntime&) = delete;
    CurlRuntime& operator=(const CurlRuntime&) = delete;

    [[nodiscard]] bool IsReady() const noexcept { return ready_; }

private:
    bool ready_;
};

struct ResponseBuffer
{
    std::string data;
    std::size_t limit = 0;
};

std::size_t WriteResponse(char* data, std::size_t elementSize,
                          std::size_t elementCount, void* userData)
{
    ResponseBuffer* const output = static_cast<ResponseBuffer*>(userData);
    if (elementSize != 0U &&
        elementCount > std::numeric_limits<std::size_t>::max() / elementSize)
        return 0U;

    const std::size_t bytes = elementSize * elementCount;
    if (output->data.size() > output->limit ||
        bytes > output->limit - output->data.size())
        return 0U;

    output->data.append(data, bytes);
    return bytes;
}
} // namespace

bool GlobalInit()
{
    static CurlRuntime runtime;
    return runtime.IsReady();
}

namespace
{
Result Perform(CURL* curl, const std::string& url, const std::string* payload,
               long timeoutMs, std::size_t responseLimit)
{
    Result result;
    ResponseBuffer response;
    response.limit = responseLimit;
    response.data.reserve(std::min<std::size_t>(responseLimit, 64U * 1024U));

    char curlError[CURL_ERROR_SIZE] = {};
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    // POST only for session writes (docs/SESSIONS.md). psud requires the
    // X-PSU-Client header and Content-Type application/json (CSRF protection).
    curl_slist* headers = nullptr;
    if (payload == nullptr)
    {
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    }
    else
    {
        headers = curl_slist_append(headers, "X-PSU-Client: msipsumonitor");
        headers = curl_slist_append(headers, "Content-Type: application/json");
        headers = curl_slist_append(headers, "Expect:");
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload->c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload->size()));
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    }
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, ConnectTimeoutMs);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeoutMs);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "psu-imgui/2.0");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteResponse);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, curlError);

    const auto start = std::chrono::steady_clock::now();
    const CURLcode code = curl_easy_perform(curl);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, nullptr);
    curl_slist_free_all(headers);
    result.elapsedMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
    if (code != CURLE_OK)
    {
        result.error = curlError[0] != '\0' ? curlError : curl_easy_strerror(code);
        return result;
    }

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &result.status);
    if (result.status != 200L)
    {
        result.error = std::string(TR(Errors::TextId::PSU_HTTPStatus)) +
                       std::to_string(result.status);
        // psud error body: {"error":"description"} (short, safe to display).
        const nlohmann::json body = nlohmann::json::parse(response.data, nullptr, false);
        if (body.is_object())
        {
            const auto iterator = body.find("error");
            if (iterator != body.end() && iterator->is_string())
                result.error += ": " + iterator->get<std::string>().substr(0, 300);
        }
        return result;
    }

    char* contentType = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &contentType);
    if (contentType == nullptr ||
        std::string_view(contentType).find("application/json") == std::string_view::npos)
    {
        result.error = TR(Errors::TextId::PSU_NotJSON);
        return result;
    }

    try
    {
        result.body = nlohmann::json::parse(response.data);
        result.success = true;
    }
    catch (const nlohmann::json::exception& exception)
    {
        result.error = std::string(TR(Errors::TextId::PSU_InvalidJSON)) + exception.what();
    }
    return result;
}
} // namespace

Result GetJson(CURL* curl, const std::string& url, long timeoutMs,
               std::size_t responseLimit)
{
    return Perform(curl, url, nullptr, timeoutMs, responseLimit);
}

Result PostJson(CURL* curl, const std::string& url, const std::string& payload,
                long timeoutMs, std::size_t responseLimit)
{
    return Perform(curl, url, &payload, timeoutMs, responseLimit);
}
} // namespace Http
