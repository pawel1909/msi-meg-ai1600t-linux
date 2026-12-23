#pragma once

// PNG writing without an additional library.
// Deflate with uncompressed (stored) blocks,
// CRC-32 and Adler-32 computed locally. Files are larger than with zlib but
// valid for every image viewer.

#include <cstdint>
#include <string>
#include <vector>

namespace Png
{
[[nodiscard]] std::uint32_t Crc32(const std::uint8_t* data, std::size_t size,
                                  std::uint32_t crc = 0U) noexcept;
[[nodiscard]] std::uint32_t Adler32(const std::uint8_t* data, std::size_t size) noexcept;

// rgba: width*height*4 bytes. flipVertical: data from glReadPixels (bottom-up).
[[nodiscard]] std::vector<std::uint8_t> Encode(int width, int height,
                                               const std::uint8_t* rgba,
                                               bool flipVertical);
[[nodiscard]] bool Write(const std::string& path, int width, int height,
                         const std::uint8_t* rgba, bool flipVertical,
                         std::string& error);
} // namespace Png
