////////////////////////////////////////////////////////////
//
// SFML - Simple and Fast Multimedia Library
// Copyright (C) 2007-2026 Laurent Gomila (laurent@sfml-dev.org)
//
// This software is provided 'as-is', without any express or implied warranty.
// In no event will the authors be held liable for any damages arising from the use of this software.
//
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it freely,
// subject to the following restrictions:
//
// 1. The origin of this software must not be misrepresented;
//    you must not claim that you wrote the original software.
//    If you use this software in a product, an acknowledgment
//    in the product documentation would be appreciated but is not required.
//
// 2. Altered source versions must be plainly marked as such,
//    and must not be misrepresented as being the original software.
//
// 3. This notice may not be removed or altered from any source distribution.
//
////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////
// Headers
////////////////////////////////////////////////////////////
#include <SFML/Graphics/TextureUploadConverter.hpp>

#include <stb_image.h>

#define QOI_NO_STDIO
#define QOI_IMPLEMENTATION
#define qoi_decode sf_texture_upload_qoi_decode
#define qoi_encode sf_texture_upload_qoi_encode
#include <qoi.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <limits>
#include <memory>
#include <new>
#include <utility>
#include <string>
#include <string_view>


namespace sf
{
namespace
{
constexpr std::uint32_t DefaultMaxWidth      = 16384;
constexpr std::uint32_t DefaultMaxHeight     = 16384;
constexpr std::size_t   DefaultMaxInputBytes = 64ull * 1024 * 1024;
constexpr std::size_t   DefaultMaxRgba8Bytes = 128ull * 1024 * 1024;
constexpr std::size_t   DefaultMaxFloatBytes = 128ull * 1024 * 1024;

struct StbDeleter
{
    void operator()(void* pixels) const noexcept
    {
        stbi_image_free(pixels);
    }
};

using StbPointer = std::unique_ptr<void, StbDeleter>;

struct QoiDeleter
{
    void operator()(void* pixels) const noexcept
    {
        std::free(pixels);
    }
};

using QoiPointer = std::unique_ptr<void, QoiDeleter>;

TextureUploadLimits normalizeLimits(TextureUploadLimits limits) noexcept
{
    if (limits.maxWidth == 0)
        limits.maxWidth = DefaultMaxWidth;
    if (limits.maxHeight == 0)
        limits.maxHeight = DefaultMaxHeight;
    if (limits.maxInputBytes == 0)
        limits.maxInputBytes = DefaultMaxInputBytes;
    if (limits.maxRgba8Bytes == 0)
        limits.maxRgba8Bytes = DefaultMaxRgba8Bytes;
    if (limits.maxRgba32FloatBytes == 0)
        limits.maxRgba32FloatBytes = DefaultMaxFloatBytes;

    return limits;
}

std::uint32_t readBigEndian32(const std::uint8_t* bytes) noexcept
{
    return (static_cast<std::uint32_t>(bytes[0]) << 24) |
           (static_cast<std::uint32_t>(bytes[1]) << 16) |
           (static_cast<std::uint32_t>(bytes[2]) << 8) |
           static_cast<std::uint32_t>(bytes[3]);
}

bool multiplyChecked(std::uint64_t first, std::uint64_t second, std::size_t& result) noexcept
{
    if ((first > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) ||
        (second > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())))
    {
        return false;
    }

    if ((first != 0) && (second > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) / first))
        return false;

    result = static_cast<std::size_t>(first * second);
    return true;
}

TextureUploadConversionStatus decodeQoi(const std::uint8_t* data,
                                       std::size_t size,
                                       const TextureUploadLimits& limits,
                                       TextureUploadImage& output)
{
    constexpr std::array<std::uint8_t, 8> EndMarker = {0, 0, 0, 0, 0, 0, 0, 1};

    if (size < 14)
        return TextureUploadConversionStatus::TruncatedData;

    if (std::memcmp(data, "qoif", 4) != 0)
        return TextureUploadConversionStatus::UnsupportedFormat;

    if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return TextureUploadConversionStatus::InputTooLarge;

    const std::uint32_t width      = readBigEndian32(data + 4);
    const std::uint32_t height     = readBigEndian32(data + 8);
    const std::uint8_t  channels   = data[12];
    const std::uint8_t  colorspace = data[13];

    if ((width == 0) || (height == 0) || (channels < 3) || (channels > 4) || (colorspace > 1))
        return TextureUploadConversionStatus::CorruptHeader;

    if ((width > limits.maxWidth) || (height > limits.maxHeight))
        return TextureUploadConversionStatus::DimensionTooLarge;

    std::size_t pixelCount = 0;
    std::size_t byteCount  = 0;
    if (!multiplyChecked(width, height, pixelCount) || !multiplyChecked(pixelCount, 4, byteCount))
        return TextureUploadConversionStatus::BufferLimitExceeded;

    if (byteCount > limits.maxRgba8Bytes)
        return TextureUploadConversionStatus::BufferLimitExceeded;

    if (size < EndMarker.size() ||
        std::memcmp(data + size - EndMarker.size(), EndMarker.data(), EndMarker.size()) != 0)
    {
        return TextureUploadConversionStatus::TruncatedData;
    }

    qoi_desc description{};
    void* decodedPixels = sf_texture_upload_qoi_decode(data, static_cast<int>(size), &description, 4);
    if (decodedPixels == nullptr)
        return TextureUploadConversionStatus::DecodeFailed;

    const QoiPointer owner(decodedPixels);

    if ((description.width != width) || (description.height != height))
        return TextureUploadConversionStatus::DecodeFailed;

    output.size         = Vector2u{width, height};
    output.pixelFormat   = TextureUploadPixelFormat::Rgba8Unorm;
    output.sourceFormat = TextureUploadFormat::Qoi;
    output.rowPitch     = static_cast<std::size_t>(width) * 4;
    output.pixels.assign(static_cast<const std::uint8_t*>(decodedPixels),
                         static_cast<const std::uint8_t*>(decodedPixels) + byteCount);

    return TextureUploadConversionStatus::Success;
}

TextureUploadConversionStatus decodeHdr(const std::uint8_t* data,
                                       std::size_t size,
                                       const TextureUploadLimits& limits,
                                       TextureUploadImage& output)
{
    if ((size < 20) || (size > static_cast<std::size_t>(std::numeric_limits<int>::max())))
        return TextureUploadConversionStatus::InputTooLarge;

    std::size_t position = 0;
    auto readHeaderLine = [&](std::string_view& line) noexcept -> bool
    {
        if (position >= size)
            return false;

        const std::size_t start = position;
        while ((position < size) && (data[position] != '\n'))
            ++position;

        if (position >= size)
            return false;

        line = std::string_view(reinterpret_cast<const char*>(data + start), position - start);
        ++position;
        if (!line.empty() && (line.back() == '\r'))
            line.remove_suffix(1);

        return true;
    };

    std::string_view firstLine;
    if (!readHeaderLine(firstLine) || ((firstLine != "#?RADIANCE") && (firstLine != "#?RGBE")))
        return TextureUploadConversionStatus::UnsupportedFormat;

    bool hasRgbeFormat = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    while (true)
    {
        std::string_view line;
        if (!readHeaderLine(line))
            return TextureUploadConversionStatus::TruncatedData;

        if (line.empty())
            break;

        if (line == "FORMAT=32-bit_rle_rgbe")
            hasRgbeFormat = true;
    }

    std::string_view resolutionLine;
    if (!readHeaderLine(resolutionLine))
        return TextureUploadConversionStatus::TruncatedData;

    unsigned int parsedWidth = 0;
    unsigned int parsedHeight = 0;
    const std::string resolutionText(resolutionLine);
    if (std::sscanf(resolutionText.c_str(), "-Y %u +X %u", &parsedHeight, &parsedWidth) == 2)
    {
        height = parsedHeight;
        width = parsedWidth;
    }
    else if (std::sscanf(resolutionText.c_str(), "+X %u -Y %u", &parsedWidth, &parsedHeight) == 2)
    {
        width = parsedWidth;
        height = parsedHeight;
    }

    if (!hasRgbeFormat || (width == 0) || (height == 0))
        return TextureUploadConversionStatus::CorruptHeader;

    if ((width > limits.maxWidth) || (height > limits.maxHeight))
        return TextureUploadConversionStatus::DimensionTooLarge;

    std::size_t pixelCount = 0;
    std::size_t byteCount = 0;
    if (!multiplyChecked(width, height, pixelCount) ||
        !multiplyChecked(pixelCount, 4 * sizeof(float), byteCount))
    {
        return TextureUploadConversionStatus::BufferLimitExceeded;
    }

    if (byteCount > limits.maxRgba32FloatBytes)
        return TextureUploadConversionStatus::BufferLimitExceeded;

    std::vector<float>        decodedPixels(pixelCount * 4);
    std::vector<std::uint8_t> scanline(static_cast<std::size_t>(width) * 4);

    for (std::uint32_t y = 0; y < height; ++y)
    {
        if (position + 2 > size)
            return TextureUploadConversionStatus::TruncatedData;

        const std::uint8_t firstByte = data[position];
        const std::uint8_t secondByte = data[position + 1];

        if ((firstByte == 2) && (secondByte == 2))
        {
            if (position + 4 > size)
                return TextureUploadConversionStatus::TruncatedData;

            const std::uint32_t scanlineLength =
                (static_cast<std::uint32_t>(data[position + 2]) << 8) | data[position + 3];
            position += 4;

            if (scanlineLength != width)
                return TextureUploadConversionStatus::CorruptHeader;

            for (std::size_t channel = 0; channel < 4; ++channel)
            {
                std::size_t x = 0;
                while (x < width)
                {
                    if (position >= size)
                        return TextureUploadConversionStatus::TruncatedData;

                    const std::uint8_t countByte = data[position++];
                    if (countByte > 128)
                    {
                        const std::size_t runLength = static_cast<std::size_t>(countByte - 128);
                        if ((runLength == 0) || (runLength > width - x) || (position >= size))
                            return TextureUploadConversionStatus::TruncatedData;

                        const std::uint8_t value = data[position++];
                        for (std::size_t run = 0; run < runLength; ++run)
                            scanline[(x + run) * 4 + channel] = value;
                        x += runLength;
                    }
                    else
                    {
                        const std::size_t dumpLength = static_cast<std::size_t>(countByte);
                        if ((dumpLength == 0) || (dumpLength > width - x) || (position + dumpLength > size))
                            return TextureUploadConversionStatus::TruncatedData;

                        for (std::size_t dump = 0; dump < dumpLength; ++dump)
                            scanline[(x + dump) * 4 + channel] = data[position++];
                        x += dumpLength;
                    }
                }
            }
        }
        else
        {
            if (position + 4 > size)
                return TextureUploadConversionStatus::TruncatedData;

            for (std::size_t channel = 0; channel < 4; ++channel)
                scanline[channel] = data[position + channel];
            position += 4;

            for (std::uint32_t x = 1; x < width; ++x)
            {
                if (position + 4 > size)
                    return TextureUploadConversionStatus::TruncatedData;

                for (std::size_t channel = 0; channel < 4; ++channel)
                    scanline[static_cast<std::size_t>(x) * 4 + channel] = data[position + channel];
                position += 4;
            }
        }

        for (std::uint32_t x = 0; x < width; ++x)
        {
            const std::size_t scanlineOffset = static_cast<std::size_t>(x) * 4;
            const std::uint8_t exponent = scanline[scanlineOffset + 3];
            const float scale = (exponent == 0) ? 0.0f : std::ldexpf(1.0f, static_cast<int>(exponent) - 136);
            float* destination = decodedPixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
            destination[0] = static_cast<float>(scanline[scanlineOffset + 0]) * scale;
            destination[1] = static_cast<float>(scanline[scanlineOffset + 1]) * scale;
            destination[2] = static_cast<float>(scanline[scanlineOffset + 2]) * scale;
            destination[3] = 1.0f;
        }
    }

    output.size         = Vector2u{width, height};
    output.pixelFormat   = TextureUploadPixelFormat::Rgba32Float;
    output.sourceFormat = TextureUploadFormat::Hdr;
    output.rowPitch     = static_cast<std::size_t>(width) * 4 * sizeof(float);
    output.pixels.resize(byteCount);
    std::memcpy(output.pixels.data(), decodedPixels.data(), byteCount);

    return TextureUploadConversionStatus::Success;
}

TextureUploadConversionStatus decodeStb(const std::uint8_t* data,
                                        std::size_t size,
                                        TextureUploadFormat identifiedFormat,
                                        const TextureUploadLimits& limits,
                                        TextureUploadImage& output)
{
    if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        return TextureUploadConversionStatus::InputTooLarge;

    int declaredWidth   = 0;
    int declaredHeight  = 0;
    int channelsInFile  = 0;
    const int inputLength = static_cast<int>(size);

    if (stbi_info_from_memory(data, inputLength, &declaredWidth, &declaredHeight, &channelsInFile) != 1)
    {
        return identifiedFormat == TextureUploadFormat::Unknown
                   ? TextureUploadConversionStatus::UnsupportedFormat
                   : TextureUploadConversionStatus::CorruptHeader;
    }

    if ((declaredWidth <= 0) || (declaredHeight <= 0))
        return TextureUploadConversionStatus::CorruptHeader;

    const auto width  = static_cast<std::uint32_t>(declaredWidth);
    const auto height = static_cast<std::uint32_t>(declaredHeight);

    if ((width > limits.maxWidth) || (height > limits.maxHeight))
        return TextureUploadConversionStatus::DimensionTooLarge;

    constexpr std::size_t BytesPerPixel = 4;

    std::size_t pixelCount = 0;
    std::size_t byteCount  = 0;
    if (!multiplyChecked(width, height, pixelCount) || !multiplyChecked(pixelCount, BytesPerPixel, byteCount))
        return TextureUploadConversionStatus::BufferLimitExceeded;

    if (byteCount > limits.maxRgba8Bytes)
        return TextureUploadConversionStatus::BufferLimitExceeded;

    int decodedWidth   = 0;
    int decodedHeight  = 0;
    int decodedChannels = 0;

    stbi_uc* decodedPixels = stbi_load_from_memory(data,
                                                   inputLength,
                                                   &decodedWidth,
                                                   &decodedHeight,
                                                   &decodedChannels,
                                                   4);
    if (decodedPixels == nullptr)
        return TextureUploadConversionStatus::DecodeFailed;

    const StbPointer owner(decodedPixels);

    if ((decodedWidth != declaredWidth) || (decodedHeight != declaredHeight))
        return TextureUploadConversionStatus::DecodeFailed;

    output.size         = Vector2u{width, height};
    output.pixelFormat   = TextureUploadPixelFormat::Rgba8Unorm;
    output.sourceFormat = identifiedFormat;
    output.rowPitch     = static_cast<std::size_t>(width) * BytesPerPixel;
    output.pixels.assign(decodedPixels, decodedPixels + byteCount);

    return TextureUploadConversionStatus::Success;
}

TextureUploadConversionStatus convertWithLimits(const TextureUploadLimits& limits,
                                                const void* data,
                                                std::size_t size,
                                                TextureUploadImage& output)
{
    if ((data == nullptr) || (size == 0))
        return TextureUploadConversionStatus::InvalidArgument;

    const auto* bytes = static_cast<const std::uint8_t*>(data);

    if (size > limits.maxInputBytes)
        return TextureUploadConversionStatus::InputTooLarge;

    const TextureUploadFormat format = TextureUploadConverter::identifyFormat(data, size);

    if (format == TextureUploadFormat::Qoi)
        return decodeQoi(bytes, size, limits, output);

    if (format == TextureUploadFormat::Hdr)
        return decodeHdr(bytes, size, limits, output);

    return decodeStb(bytes, size, format, limits, output);
}
} // namespace

////////////////////////////////////////////////////////////
TextureUploadConverter::TextureUploadConverter(TextureUploadLimits limits) noexcept :
    m_limits(normalizeLimits(limits))
{
}

////////////////////////////////////////////////////////////
const TextureUploadLimits& TextureUploadConverter::getLimits() const noexcept
{
    return m_limits;
}

////////////////////////////////////////////////////////////
TextureUploadConversionResult TextureUploadConverter::convert(const void* data, std::size_t size) const
{
    TextureUploadImage image;
    TextureUploadConversionStatus status;

    try
    {
        status = convertWithLimits(m_limits, data, size, image);
    }
    catch (const std::bad_alloc&)
    {
        return {TextureUploadConversionStatus::AllocationFailed, {}};
    }
    catch (...)
    {
        return {TextureUploadConversionStatus::DecodeFailed, {}};
    }

    if (status != TextureUploadConversionStatus::Success)
        return {status, {}};

    return {TextureUploadConversionStatus::Success, std::move(image)};
}

////////////////////////////////////////////////////////////
std::optional<TextureUploadImage> TextureUploadConverter::convertImage(const void* data, std::size_t size) const
{
    TextureUploadConversionResult result = convert(data, size);
    if (!result)
        return std::nullopt;

    return std::move(result.image);
}

////////////////////////////////////////////////////////////
bool TextureUploadConverter::convert(const void* data, std::size_t size, TextureUploadImage& output) const
{
    TextureUploadConversionResult result = convert(data, size);
    if (!result)
    {
        output = TextureUploadImage{};
        return false;
    }

    output = std::move(result.image);
    return true;
}

////////////////////////////////////////////////////////////
TextureUploadFormat TextureUploadConverter::identifyFormat(const void* data, std::size_t size) noexcept
{
    if ((data == nullptr) || (size < 2))
        return TextureUploadFormat::Unknown;

    const auto* bytes = static_cast<const std::uint8_t*>(data);

    if ((size >= 4) && (std::memcmp(bytes, "qoif", 4) == 0))
        return TextureUploadFormat::Qoi;

    if ((size >= 8) && (std::memcmp(bytes, "\x89PNG\r\n\x1a\n", 8) == 0))
        return TextureUploadFormat::Png;

    if ((size >= 3) && (bytes[0] == 0xff) && (bytes[1] == 0xd8) && (bytes[2] == 0xff))
        return TextureUploadFormat::Jpeg;

    if ((size >= 2) && (bytes[0] == 'B') && (bytes[1] == 'M'))
        return TextureUploadFormat::Bmp;

    if ((size >= 6) && ((std::memcmp(bytes, "GIF87a", 6) == 0) || (std::memcmp(bytes, "GIF89a", 6) == 0)))
        return TextureUploadFormat::Gif;

    if ((size >= 4) && (std::memcmp(bytes, "8BPS", 4) == 0))
        return TextureUploadFormat::Psd;

    if ((size >= 6) && (std::memcmp(bytes, "#?RGBE", 6) == 0))
        return TextureUploadFormat::Hdr;

    if ((size >= 10) && (std::memcmp(bytes, "#?RADIANCE", 10) == 0))
        return TextureUploadFormat::Hdr;

    if ((size >= 2) && (bytes[0] == 'P') && (bytes[1] >= '1') && (bytes[1] <= '6'))
        return TextureUploadFormat::Pnm;

    if ((size >= 92) && (bytes[0] == 0x53) && (bytes[1] == 0x80) && (bytes[2] == 0xf6) && (bytes[3] == 0x34) &&
        (std::memcmp(bytes + 88, "PICT", 4) == 0))
    {
        return TextureUploadFormat::Pic;
    }

    return TextureUploadFormat::Unknown;
}

////////////////////////////////////////////////////////////
std::optional<Vector2u> TextureUploadConverter::readHeaderSize(TextureUploadFormat format,
                                                              const void* data,
                                                              std::size_t size) noexcept
{
    if ((data == nullptr) || (size < 14) ||
        (size > static_cast<std::size_t>(std::numeric_limits<int>::max())))
    {
        return std::nullopt;
    }

    const auto* bytes = static_cast<const std::uint8_t*>(data);

    if (format == TextureUploadFormat::Qoi)
    {
        if (std::memcmp(bytes, "qoif", 4) != 0)
            return std::nullopt;

        const std::uint32_t width  = readBigEndian32(bytes + 4);
        const std::uint32_t height = readBigEndian32(bytes + 8);
        if ((width == 0) || (height == 0))
            return std::nullopt;

        return Vector2u{width, height};
    }

    int width          = 0;
    int height         = 0;
    int channelsInFile = 0;

    if (stbi_info_from_memory(bytes, static_cast<int>(size), &width, &height, &channelsInFile) != 1)
        return std::nullopt;

    if ((width <= 0) || (height <= 0))
        return std::nullopt;

    return Vector2u{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)};
}

} // namespace sf
