#pragma once

#include <SFML/TextureUpload/TextureUploadTypes.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sf::TextureUpload
{

////////////////////////////////////////////////////////////
/// \brief Description of a texture upload: geometry, format, size and integrity tag.
///
/// The descriptor is the control plane of an upload. Every field is checked
/// against the actual pixel payload before the payload is accepted, so a
/// descriptor whose fields were tampered with (or corrupted in transit) is
/// rejected with a specific `RejectReason` instead of being uploaded.
////////////////////////////////////////////////////////////
struct TextureDescriptor
{
    std::uint32_t magic = DescriptorMagic;   ///< Must equal DescriptorMagic
    std::uint16_t version = DescriptorVersion; ///< Must equal DescriptorVersion
    PixelFormat format = PixelFormat::RGBA8; ///< Pixel layout of the payload
    std::uint32_t width = 0;                 ///< Width in pixels
    std::uint32_t height = 0;                ///< Height in pixels
    std::uint64_t payloadBytes = 0;          ///< Declared payload size in bytes
    std::uint32_t checksum = 0;               ///< CRC-32/ISO-HDLC of the payload
};

////////////////////////////////////////////////////////////
/// \brief Compute the CRC-32/ISO-HDLC checksum used by descriptors.
///
/// The polynomial is 0xEDB88320 (reflected), the initial value is 0xFFFFFFFF
/// and the final value is XORed with 0xFFFFFFFF. The checksum of the nine
/// bytes "123456789" is the well-known value 0xCBF43926.
////////////////////////////////////////////////////////////
[[nodiscard]] std::uint32_t crc32(const std::uint8_t* data, std::size_t size) noexcept;

/// Convenience overload for a byte vector.
[[nodiscard]] std::uint32_t crc32(const std::vector<std::uint8_t>& data) noexcept;

////////////////////////////////////////////////////////////
/// \brief Build a self-consistent descriptor for a raw pixel payload.
///
/// The caller must supply a payload whose size is exactly
/// `width * height * bytesPerPixel(format)`. The helper fills in
/// `payloadBytes` and the payload checksum.
////////////////////////////////////////////////////////////
[[nodiscard]] TextureDescriptor makeDescriptor(std::uint32_t width,
                                                std::uint32_t height,
                                                PixelFormat format,
                                                const std::vector<std::uint8_t>& payload);

////////////////////////////////////////////////////////////
/// \brief Validate every structural invariant of a descriptor.
///
/// Checks magic, version, format, dimension bounds and the agreement between
/// `payloadBytes`, the dimension/format-derived size and
/// `actualPayloadBytes`. The payload checksum is checked separately by
/// `validateUpload` because it needs the payload bytes.
////////////////////////////////////////////////////////////
[[nodiscard]] RejectReason validateDescriptor(const TextureDescriptor& descriptor,
                                              std::size_t actualPayloadBytes) noexcept;

////////////////////////////////////////////////////////////
/// \brief Validate a descriptor together with its pixel payload.
///
/// Equivalent to `validateDescriptor` followed by a checksum comparison.
/// Returns `RejectReason::None` only when the whole description is trustworthy.
////////////////////////////////////////////////////////////
[[nodiscard]] RejectReason validateUpload(const TextureDescriptor& descriptor,
                                          const std::vector<std::uint8_t>& payload) noexcept;

/// Returns the expected payload size for the given geometry and format.
[[nodiscard]] std::uint64_t expectedPayloadBytes(std::uint32_t width,
                                                 std::uint32_t height,
                                                 PixelFormat format) noexcept;

} // namespace sf::TextureUpload
