#include "Core/PngWriter.h"

#include "Core/Export.h"

#include <array>
#include <cstring>

namespace Png
{
namespace
{
const std::array<std::uint32_t, 256>& CrcTable() noexcept
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t index = 0; index < 256U; ++index)
        {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit)
                value = (value & 1U) != 0U ? 0xEDB88320U ^ (value >> 1U) : value >> 1U;
            values[index] = value;
        }
        return values;
    }();
    return table;
}

void Put32(std::vector<std::uint8_t>& output, std::uint32_t value)
{
    output.push_back(static_cast<std::uint8_t>(value >> 24U));
    output.push_back(static_cast<std::uint8_t>(value >> 16U));
    output.push_back(static_cast<std::uint8_t>(value >> 8U));
    output.push_back(static_cast<std::uint8_t>(value));
}

void Chunk(std::vector<std::uint8_t>& output, const char* type, const std::vector<std::uint8_t>& data)
{
    Put32(output, static_cast<std::uint32_t>(data.size()));
    const std::size_t typeStart = output.size();
    output.insert(output.end(), type, type + 4);
    output.insert(output.end(), data.begin(), data.end());
    Put32(output, Crc32(output.data() + typeStart, data.size() + 4U));
}
} // namespace

std::uint32_t Crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc) noexcept
{
    const auto& table = CrcTable();
    crc = ~crc;
    for (std::size_t index = 0; index < size; ++index)
        crc = table[(crc ^ data[index]) & 0xFFU] ^ (crc >> 8U);
    return ~crc;
}

std::uint32_t Adler32(const std::uint8_t* data, std::size_t size) noexcept
{
    std::uint32_t a = 1U;
    std::uint32_t b = 0U;
    for (std::size_t index = 0; index < size; ++index)
    {
        a = (a + data[index]) % 65521U;
        b = (b + a) % 65521U;
    }
    return (b << 16U) | a;
}

std::vector<std::uint8_t> Encode(int width, int height, const std::uint8_t* rgba, bool flipVertical)
{
    std::vector<std::uint8_t> png;
    if (width <= 0 || height <= 0 || rgba == nullptr)
        return png;
    const std::size_t stride = static_cast<std::size_t>(width) * 4U;

    // Raw rows: filter byte 0 + RGBA.
    std::vector<std::uint8_t> raw;
    raw.reserve((stride + 1U) * static_cast<std::size_t>(height));
    for (int row = 0; row < height; ++row)
    {
        const int source = flipVertical ? height - 1 - row : row;
        raw.push_back(0U);
        const std::uint8_t* line = rgba + static_cast<std::size_t>(source) * stride;
        raw.insert(raw.end(), line, line + stride);
    }

    // zlib: header 78 01, stored blocks of <= 65535 bytes, Adler-32.
    std::vector<std::uint8_t> zlib{0x78U, 0x01U};
    std::size_t offset = 0;
    do
    {
        const std::size_t length = raw.size() - offset < 65535U ? raw.size() - offset : 65535U;
        const bool last = offset + length == raw.size();
        zlib.push_back(last ? 1U : 0U);
        zlib.push_back(static_cast<std::uint8_t>(length & 0xFFU));
        zlib.push_back(static_cast<std::uint8_t>(length >> 8U));
        zlib.push_back(static_cast<std::uint8_t>(~length & 0xFFU));
        zlib.push_back(static_cast<std::uint8_t>((~length >> 8U) & 0xFFU));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + length));
        offset += length;
    } while (offset < raw.size());
    Put32(zlib, Adler32(raw.data(), raw.size()));

    static const std::uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    png.assign(signature, signature + 8);
    std::vector<std::uint8_t> header;
    Put32(header, static_cast<std::uint32_t>(width));
    Put32(header, static_cast<std::uint32_t>(height));
    header.insert(header.end(), {8U, 6U, 0U, 0U, 0U});   // 8 bit, RGBA
    Chunk(png, "IHDR", header);
    Chunk(png, "IDAT", zlib);
    Chunk(png, "IEND", {});
    return png;
}

bool Write(const std::string& path, int width, int height, const std::uint8_t* rgba,
           bool flipVertical, std::string& error)
{
    const std::vector<std::uint8_t> png = Encode(width, height, rgba, flipVertical);
    if (png.empty())
    {
        error = "empty image";
        return false;
    }
    return Export::WriteTextFile(path, std::string(png.begin(), png.end()), error);
}
} // namespace Png
