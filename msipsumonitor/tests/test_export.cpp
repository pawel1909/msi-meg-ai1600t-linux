// Export - CSV/HTML escaping, diagnostic report, PNG.
#include "Core/Export.h"
#include "Core/PngWriter.h"
#include "test_check.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace
{
std::uint32_t Read32(const std::vector<std::uint8_t>& data, std::size_t offset)
{
    return (static_cast<std::uint32_t>(data[offset]) << 24U) | (static_cast<std::uint32_t>(data[offset + 1]) << 16U) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 8U) | data[offset + 3];
}
} // namespace

int main()
{
    CHECK(Export::CsvField("abc") == "abc");
    CHECK(Export::CsvField("a,b") == "\"a,b\"");
    CHECK(Export::CsvField("say \"hi\"") == "\"say \"\"hi\"\"\"");
    CHECK(Export::CsvField("=SUM(A1)") == "\"'=SUM(A1)\"");       // no spreadsheet formulas
    CHECK(Export::CsvNumber(1.5) == "1.5");
    CHECK(Export::CsvNumber(2.0) == "2");
    CHECK(Export::CsvNumber(std::numeric_limits<double>::quiet_NaN()).empty());
    CHECK(Export::HtmlEscape("<b a='1'>&\"</b>") == "&lt;b a=&#39;1&#39;&gt;&amp;&quot;&lt;/b&gt;");

    const std::vector<Export::GuiCheck> checks{{"gui.api_reachable", "OK", "<script>alert(1)</script>"}};
    DiagnosticsReport report;
    report.overall = "WARNING";
    report.checks.push_back({"disk.free", "WARNING", "Free disk", "812 MiB & <low>"});
    const std::string html = Export::DiagnosticsHtml(checks, report, true, "2.0.0-dev", 1797186400);
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("&lt;script&gt;") != std::string::npos);
    CHECK(html.find("812 MiB &amp; &lt;low&gt;") != std::string::npos);
    CHECK(html.rfind("<!DOCTYPE html>", 0) == 0);

    const std::string json = Export::DiagnosticsJson(checks, R"({"overall":"OK"})", "2.0.0-dev", 5);
    const nlohmann::json parsed = nlohmann::json::parse(json);
    CHECK(parsed["gui_checks"][0]["id"] == "gui.api_reachable");
    CHECK(parsed["daemon_diagnostics"]["overall"] == "OK");
    CHECK(nlohmann::json::parse(Export::DiagnosticsJson(checks, "", "x", 5))["daemon_diagnostics"].is_null());

    // PNG: known checksums and a correct block structure.
    const std::uint8_t text[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(Png::Crc32(text, 9) == 0xCBF43926U);
    const std::uint8_t wiki[] = {'W', 'i', 'k', 'i', 'p', 'e', 'd', 'i', 'a'};
    CHECK(Png::Adler32(wiki, 9) == 0x11E60398U);

    const int width = 300;
    const int height = 250;                    // > 65535 B of raw data -> several blocks
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width * height * 4), 0x7FU);
    const std::vector<std::uint8_t> png = Png::Encode(width, height, rgba.data(), true);
    CHECK(png.size() > 8U && png[0] == 0x89U && png[1] == 'P');
    CHECK(Read32(png, 8) == 13U && std::string(png.begin() + 12, png.begin() + 16) == "IHDR");
    CHECK(Read32(png, 16) == static_cast<std::uint32_t>(width));
    CHECK(Read32(png, 20) == static_cast<std::uint32_t>(height));
    CHECK(png[24] == 8U && png[25] == 6U);
    CHECK(Read32(png, 29) == Png::Crc32(png.data() + 12, 17));
    // Ostatni blok IEND z poprawnym CRC.
    CHECK(std::string(png.end() - 8, png.end() - 4) == "IEND");
    CHECK(Read32(png, png.size() - 4) == Png::Crc32(png.data() + png.size() - 8, 4));
    CHECK(Png::Encode(0, 1, rgba.data(), false).empty());

    char directory[] = "/tmp/msipsu-export-XXXXXX";
    CHECK(mkdtemp(directory) != nullptr);
    std::string error;
    const std::string path = std::string(directory) + "/chart.png";
    CHECK(Png::Write(path, width, height, rgba.data(), false, error));
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    CHECK(static_cast<std::size_t>(file.tellg()) == Png::Encode(width, height, rgba.data(), false).size());
    CHECK(!Export::WriteTextFile("/nonexistent-dir/x.csv", "a", error) && !error.empty());
    setenv("HOME", directory, 1);
    CHECK(Export::DefaultExportPath("diagnostics", "json", 0).rfind(std::string(directory) + "/msipsumonitor-diagnostics-", 0) == 0);
    const std::string command = std::string("rm -rf ") + directory;
    CHECK(std::system(command.c_str()) == 0);
    return 0;
}
