#pragma once

////////////////////////////////////////////////////////////
//
// Scene-isolated texture upload pipeline: shared types.
//
// The pipeline keeps every scene's textures in a private namespace, validates
// texture descriptors before any pixel data is committed and paces uploads
// through a bandwidth governor. This header is intentionally free of any
// SFML graphics/OpenGL dependency so the data-plane guarantees can be tested
// in a headless environment.
//
////////////////////////////////////////////////////////////

#include <cstdint>
#include <string>

namespace sf::TextureUpload
{

/// Identifier of a scene. Scenes are independent namespaces; a texture id is
/// only meaningful together with the scene it was uploaded into.
using SceneId = std::string;

/// Process-wide unique identifier of a stored texture. Ids are handed out by
/// an atomic counter so concurrent uploads can never collide.
using TextureId = std::uint64_t;

/// Magic value placed at the start of every texture descriptor ('T','X','D','1'
/// when read as the four bytes of the little-endian constant).
constexpr std::uint32_t DescriptorMagic = 0x54'58'44'31u;

/// Descriptor format version understood by this pipeline.
constexpr std::uint16_t DescriptorVersion = 1;

/// Largest accepted texture dimension, keeps dimension/size arithmetic bounded.
constexpr std::uint32_t MaxTextureDimension = 16'384u;

/// Raw pixel formats accepted by the upload pipeline.
enum class PixelFormat : std::uint8_t
{
    RGBA8 = 0, ///< 4 bytes per pixel: red, green, blue, alpha
    RGB8  = 1, ///< 3 bytes per pixel: red, green, blue
    Gray8 = 2  ///< 1 byte per pixel: luma
};

/// Returns the number of bytes occupied by one pixel of @p format.
[[nodiscard]] std::uint32_t bytesPerPixel(PixelFormat format) noexcept;

/// Returns whether @p value names a supported pixel format.
[[nodiscard]] bool isValidPixelFormat(std::uint8_t value) noexcept;

/// Outcome of an upload attempt.
enum class UploadStatus : std::uint8_t
{
    Accepted, ///< Descriptor valid, transfer paced, texture committed to the scene
    Rejected  ///< Descriptor/scene invalid or name conflict; nothing was committed
};

/// Machine-readable reason why an upload was rejected.
enum class RejectReason : std::uint8_t
{
    None = 0,
    UnknownScene,          ///< Target scene was never registered
    NameConflict,          ///< The scene already contains a texture with that name
    BadDescriptorMagic,    ///< Descriptor does not carry the expected magic value
    UnsupportedVersion,    ///< Descriptor version is not supported
    UnsupportedFormat,     ///< Pixel format is unknown
    InvalidDimensions,     ///< Width/height zero or beyond the supported limit
    PayloadSizeMismatch,   ///< Declared size disagrees with dimensions or real payload
    ChecksumMismatch,      ///< CRC-32 of the payload disagrees with the descriptor
    UploadTooLarge         ///< Payload exceeds the configured per-upload byte cap
};

/// Human-readable name of a reject reason, useful for logs and diagnostics.
[[nodiscard]] const char* rejectReasonToString(RejectReason reason) noexcept;

/// Human-readable name of an upload status.
[[nodiscard]] const char* uploadStatusToString(UploadStatus status) noexcept;

/// Immutable summary of a stored texture, safe to copy across threads.
struct TextureInfo
{
    TextureId id = 0;                    ///< Process-wide unique texture id
    std::string name;                    ///< Logical name inside its scene
    std::uint32_t width = 0;             ///< Texture width in pixels
    std::uint32_t height = 0;            ///< Texture height in pixels
    PixelFormat format = PixelFormat::RGBA8; ///< Pixel format
    std::uint64_t payloadBytes = 0;     ///< Exact pixel payload size in bytes
    std::uint32_t checksum = 0;          ///< CRC-32/ISO-HDLC of the payload
};

/// Result returned by every upload call.
struct UploadResult
{
    UploadStatus status = UploadStatus::Rejected; ///< Accepted or rejected
    RejectReason reason = RejectReason::None;      ///< Rejection cause (None when accepted)
    TextureId textureId = 0;                       ///< Assigned id when a texture was committed
    std::uint64_t bytesTransferred = 0;            ///< Bytes charged through the governor

    /// True when the texture was validated, paced and stored.
    [[nodiscard]] bool accepted() const noexcept
    {
        return status == UploadStatus::Accepted;
    }
};

} // namespace sf::TextureUpload
