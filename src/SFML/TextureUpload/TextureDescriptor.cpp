#include <SFML/TextureUpload/TextureDescriptor.hpp>

#include <array>

namespace sf::TextureUpload
{

std::uint32_t bytesPerPixel(PixelFormat format) noexcept
{
    switch (format)
    {
    case PixelFormat::RGBA8:
        return 4;
    case PixelFormat::RGB8:
        return 3;
    case PixelFormat::Gray8:
        return 1;
    }
    return 0;
}

bool isValidPixelFormat(std::uint8_t value) noexcept
{
    return value == static_cast<std::uint8_t>(PixelFormat::RGBA8) ||
           value == static_cast<std::uint8_t>(PixelFormat::RGB8) ||
           value == static_cast<std::uint8_t>(PixelFormat::Gray8);
}

const char* rejectReasonToString(RejectReason reason) noexcept
{
    switch (reason)
    {
    case RejectReason::None:
        return "none";
    case RejectReason::UnknownScene:
        return "unknown scene";
    case RejectReason::NameConflict:
        return "texture name already exists in scene";
    case RejectReason::BadDescriptorMagic:
        return "bad descriptor magic";
    case RejectReason::UnsupportedVersion:
        return "unsupported descriptor version";
    case RejectReason::UnsupportedFormat:
        return "unsupported pixel format";
    case RejectReason::InvalidDimensions:
        return "invalid texture dimensions";
    case RejectReason::PayloadSizeMismatch:
        return "payload size does not match descriptor";
    case RejectReason::ChecksumMismatch:
        return "descriptor checksum does not match payload";
    case RejectReason::UploadTooLarge:
        return "payload exceeds configured upload limit";
    }
    return "unknown rejection reason";
}

const char* uploadStatusToString(UploadStatus status) noexcept
{
    return status == UploadStatus::Accepted ? "accepted" : "rejected";
}

namespace
{

/// Builds the reflected CRC-32 lookup table (polynomial 0xEDB88320).
const std::array<std::uint32_t, 256>& crcTable() noexcept
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> result{};
        for (std::uint32_t index = 0; index < result.size(); ++index)
        {
            std::uint32_t value = index;
            for (int bit = 0; bit < 8; ++bit)
            {
                value = (value & 1u) ? (0xEDB88320u ^ (value >> 1)) : (value >> 1);
            }
            result[index] = value;
        }
        return result;
    }();
    return table;
}

} // namespace

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) noexcept
{
    const auto& table = crcTable();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t index = 0; index < size; ++index)
    {
        crc = table[(crc ^ static_cast<std::uint32_t>(data[index])) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::uint32_t crc32(const std::vector<std::uint8_t>& data) noexcept
{
    return crc32(data.empty() ? nullptr : data.data(), data.size());
}

std::uint64_t expectedPayloadBytes(std::uint32_t width, std::uint32_t height, PixelFormat format) noexcept
{
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * bytesPerPixel(format);
}

TextureDescriptor makeDescriptor(std::uint32_t width,
                                std::uint32_t height,
                                PixelFormat format,
                                const std::vector<std::uint8_t>& payload)
{
    TextureDescriptor descriptor;
    descriptor.magic        = DescriptorMagic;
    descriptor.version      = DescriptorVersion;
    descriptor.format       = format;
    descriptor.width        = width;
    descriptor.height       = height;
    descriptor.payloadBytes = expectedPayloadBytes(width, height, format);
    descriptor.checksum     = crc32(payload);
    return descriptor;
}

RejectReason validateDescriptor(const TextureDescriptor& descriptor, std::size_t actualPayloadBytes) noexcept
{
    if (descriptor.magic != DescriptorMagic)
    {
        return RejectReason::BadDescriptorMagic;
    }
    if (descriptor.version != DescriptorVersion)
    {
        return RejectReason::UnsupportedVersion;
    }
    if (!isValidPixelFormat(static_cast<std::uint8_t>(descriptor.format)))
    {
        return RejectReason::UnsupportedFormat;
    }
    if ((descriptor.width == 0) || (descriptor.height == 0) ||
        (descriptor.width > MaxTextureDimension) || (descriptor.height > MaxTextureDimension))
    {
        return RejectReason::InvalidDimensions;
    }

    const std::uint64_t geometryBytes =
        expectedPayloadBytes(descriptor.width, descriptor.height, descriptor.format);
    if (descriptor.payloadBytes != geometryBytes)
    {
        return RejectReason::PayloadSizeMismatch;
    }
    if (descriptor.payloadBytes != static_cast<std::uint64_t>(actualPayloadBytes))
    {
        return RejectReason::PayloadSizeMismatch;
    }

    return RejectReason::None;
}

RejectReason validateUpload(const TextureDescriptor& descriptor,
                            const std::vector<std::uint8_t>& payload) noexcept
{
    const RejectReason structural = validateDescriptor(descriptor, payload.size());
    if (structural != RejectReason::None)
    {
        return structural;
    }
    if (descriptor.checksum != crc32(payload))
    {
        return RejectReason::ChecksumMismatch;
    }
    return RejectReason::None;
}

} // namespace sf::TextureUpload
