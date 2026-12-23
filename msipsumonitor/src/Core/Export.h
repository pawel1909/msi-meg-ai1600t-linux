#pragma once

// Export of views to files (CSV, JSON, HTML) and escaping
// helpers. Independent of ImGui.

#include "Core/ApiTypes.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Export
{
[[nodiscard]] std::string CsvField(std::string_view text);
[[nodiscard]] std::string HtmlEscape(std::string_view text);
// Number for CSV: decimal point, empty text for NaN.
[[nodiscard]] std::string CsvNumber(double value, int decimals = 6);

// Atomic write: <path>.tmp + fsync + rename. Error -> strerror description.
[[nodiscard]] bool WriteTextFile(const std::string& path, const std::string& content,
                                 std::string& error);

// $HOME/msipsumonitor-<name>-<RRRRMMDD-GGMMSS>.<extension>
[[nodiscard]] std::string DefaultExportPath(std::string_view name,
                                            std::string_view extension,
                                            std::int64_t nowUtc);

struct GuiCheck
{
    std::string id;
    std::string level;    // OK, INFO, WARNING, ERROR, CRITICAL
    std::string detail;
};

// Diagnostic report: GUI checks + the /api/v1/diagnostics result.
[[nodiscard]] std::string DiagnosticsJson(const std::vector<GuiCheck>& guiChecks,
                                          const std::string& diagnosticsBody,
                                          const std::string& guiVersion,
                                          std::int64_t generatedUtc);
[[nodiscard]] std::string DiagnosticsHtml(const std::vector<GuiCheck>& guiChecks,
                                          const DiagnosticsReport& report,
                                          bool reportAvailable,
                                          const std::string& guiVersion,
                                          std::int64_t generatedUtc);
} // namespace Export
