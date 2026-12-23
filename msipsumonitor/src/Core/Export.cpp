#include "Core/Export.h"

#include "Core/Format.h"

#include <nlohmann/json.hpp>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace Export
{
std::string CsvField(std::string_view text)
{
    // Protection against spreadsheet formulas (=, +, -, @) and correct quoting.
    bool quote = text.find_first_of(",\"\r\n;") != std::string_view::npos;
    std::string output;
    if (!text.empty() && (text.front() == '=' || text.front() == '+' ||
                          text.front() == '-' || text.front() == '@'))
    {
        output += '\'';
        quote = true;
    }
    for (char character : text)
    {
        if (character == '"')
            output += '"';
        output += character;
    }
    return quote ? '"' + output + '"' : output;
}

std::string HtmlEscape(std::string_view text)
{
    std::string output;
    output.reserve(text.size());
    for (char character : text)
    {
        switch (character)
        {
        case '&': output += "&amp;"; break;
        case '<': output += "&lt;"; break;
        case '>': output += "&gt;"; break;
        case '"': output += "&quot;"; break;
        case '\'': output += "&#39;"; break;
        default: output += character; break;
        }
    }
    return output;
}

std::string CsvNumber(double value, int decimals)
{
    if (!std::isfinite(value))
        return {};
    char buffer[64];
    std::snprintf(buffer, sizeof buffer, "%.*f", decimals, value);
    std::string text(buffer);
    if (text.find('.') != std::string::npos)
    {
        while (!text.empty() && text.back() == '0')
            text.pop_back();
        if (!text.empty() && text.back() == '.')
            text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

bool WriteTextFile(const std::string& path, const std::string& content, std::string& error)
{
    const std::string temporary = path + ".tmp";
    const int descriptor = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (descriptor < 0)
    {
        error = temporary + ": " + std::strerror(errno);
        return false;
    }
    std::size_t written = 0;
    while (written < content.size())
    {
        const ssize_t result = ::write(descriptor, content.data() + written, content.size() - written);
        if (result < 0)
        {
            if (errno == EINTR)
                continue;
            error = temporary + ": " + std::strerror(errno);
            ::close(descriptor);
            ::unlink(temporary.c_str());
            return false;
        }
        written += static_cast<std::size_t>(result);
    }
    if (::fsync(descriptor) != 0 || ::close(descriptor) != 0)
    {
        error = temporary + ": " + std::strerror(errno);
        ::unlink(temporary.c_str());
        return false;
    }
    if (::rename(temporary.c_str(), path.c_str()) != 0)
    {
        error = path + ": " + std::strerror(errno);
        ::unlink(temporary.c_str());
        return false;
    }
    return true;
}

std::string DefaultExportPath(std::string_view name, std::string_view extension, std::int64_t nowUtc)
{
    const char* home = std::getenv("HOME");
    std::string directory = home != nullptr && home[0] == '/' ? home : "/tmp";
    return directory + "/msipsumonitor-" + std::string(name) + '-' +
           Format::FileStamp(nowUtc) + '.' + std::string(extension);
}

std::string DiagnosticsJson(const std::vector<GuiCheck>& guiChecks,
                            const std::string& diagnosticsBody,
                            const std::string& guiVersion, std::int64_t generatedUtc)
{
    nlohmann::json output;
    output["generator"] = "msipsumonitor " + guiVersion;
    output["generated_utc"] = generatedUtc;
    nlohmann::json checks = nlohmann::json::array();
    for (const GuiCheck& check : guiChecks)
        checks.push_back({{"id", check.id}, {"level", check.level}, {"detail", check.detail}});
    output["gui_checks"] = std::move(checks);
    const nlohmann::json daemon = nlohmann::json::parse(diagnosticsBody, nullptr, false);
    output["daemon_diagnostics"] = daemon.is_discarded() ? nlohmann::json() : daemon;
    return output.dump(2) + '\n';
}

std::string DiagnosticsHtml(const std::vector<GuiCheck>& guiChecks, const DiagnosticsReport& report,
                            bool reportAvailable, const std::string& guiVersion,
                            std::int64_t generatedUtc)
{
    std::string html =
        "<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<title>MsiPsuMonitor diagnostics</title><style>"
        "body{font-family:sans-serif;margin:2em}table{border-collapse:collapse}"
        "td,th{border:1px solid #999;padding:4px 8px;text-align:left;vertical-align:top}"
        ".OK{color:#176b2c}.INFO{color:#1f4e9c}.WARNING{color:#8a5a00}"
        ".ERROR,.CRITICAL{color:#a01010;font-weight:bold}</style></head><body>\n";
    html += "<h1>MsiPsuMonitor diagnostics</h1>\n<p>Generated: " +
            HtmlEscape(Format::LocalTime(generatedUtc)) + " by msipsumonitor " +
            HtmlEscape(guiVersion) + "</p>\n<h2>GUI checks</h2>\n<table><tr><th>Level</th><th>Check</th><th>Detail</th></tr>\n";
    const auto levelCell = [](const std::string& level) {
        const std::string safe = HtmlEscape(level);
        return "<td class=\"" + safe + "\">" + safe + "</td>";
    };
    for (const GuiCheck& check : guiChecks)
        html += "<tr>" + levelCell(check.level) + "<td>" + HtmlEscape(check.id) + "</td><td>" +
                HtmlEscape(check.detail) + "</td></tr>\n";
    html += "</table>\n<h2>psud diagnostics</h2>\n";
    if (!reportAvailable)
    {
        html += "<p>Not available.</p>\n";
    }
    else
    {
        html += "<p>Overall: <span class=\"" + HtmlEscape(report.overall) + "\">" +
                HtmlEscape(report.overall) + "</span>; health: " + HtmlEscape(report.health) +
                "; source: " + HtmlEscape(report.source) + "; psud " + HtmlEscape(report.daemon) +
                "; generated " + HtmlEscape(Format::LocalTime(report.generatedUtc)) + "</p>\n";
        html += "<table><tr><th>Level</th><th>Check</th><th>Title</th><th>Detail</th></tr>\n";
        for (const DiagnosticCheck& check : report.checks)
            html += "<tr>" + levelCell(check.level) + "<td>" + HtmlEscape(check.id) + "</td><td>" +
                    HtmlEscape(check.title) + "</td><td>" + HtmlEscape(check.detail) + "</td></tr>\n";
        html += "</table>\n";
    }
    html += "</body></html>\n";
    return html;
}
} // namespace Export
