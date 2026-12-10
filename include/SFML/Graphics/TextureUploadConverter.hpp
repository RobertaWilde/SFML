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

#pragma once

////////////////////////////////////////////////////////////
// Headers
////////////////////////////////////////////////////////////
#include <SFML/Graphics/Export.hpp>

#include <SFML/System/Vector2.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>


namespace sf
{
////////////////////////////////////////////////////////////
/// \brief Source container format identified from the encoded bytes
///
////////////////////////////////////////////////////////////
enum class TextureUploadFormat : std::uint8_t
{
    Unknown,  //!< The format could not be identified
    Bmp,      //!< Bitmap
    Gif,      //!< Graphics Interchange Format
    Hdr,      //!< Radiance RGBE high-dynamic-range image
    Jpeg,     //!< Joint Photographic Experts Group
    Pic,      //!< Softimage PIC
    Png,      //!< Portable Network Graphics
    Pnm,      //!< Portable anymap
    Psd,      //!< Adobe Photoshop document
    Qoi,      //!< Quite OK Image
    Tga       //!< Truevision Targa
};

////////////////////////////////////////////////////////////
/// \brief Canonical pixel layout produced for the rendering layer
///
////////////////////////////////////////////////////////////
enum class TextureUploadPixelFormat : std::uint8_t
{
    Rgba8Unorm,  //!< Four unsigned 8-bit channels in R, G, B, A order
    Rgba32Float  //!< Four IEEE-754 binary32 channels in R, G, B, A order
};

////////////////////////////////////////////////////////////
/// \brief Pixel buffer and metadata ready for a texture upload
///
/// `Rgba8Unorm` is used for ordinary LDR images, including images with an
/// alpha channel. `Rgba32Float` preserves HDR values instead of clamping them
/// to eight bits. The pixel rows are tightly packed and start at `pixels`.
///
////////////////////////////////////////////////////////////
struct SFML_GRAPHICS_API TextureUploadImage
{
    Vector2u                     size{0, 0};                            //!< Image dimensions in pixels
    TextureUploadPixelFormat     pixelFormat{TextureUploadPixelFormat::Rgba8Unorm}; //!< Pixel encoding
    TextureUploadFormat          sourceFormat{TextureUploadFormat::Unknown};       //!< Detected source format
    std::size_t                  rowPitch{0};                           //!< Bytes between consecutive rows
    std::vector<std::uint8_t>    pixels;                                //!< Tightly packed pixel data

    ////////////////////////////////////////////////////////////
    /// \brief Number of bytes occupied by one pixel
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] constexpr std::size_t bytesPerPixel() const noexcept
    {
        return pixelFormat == TextureUploadPixelFormat::Rgba32Float ? 4 * sizeof(float) : 4;
    }
};

////////////////////////////////////////////////////////////
/// \brief Hard resource limits enforced before decoder allocation
///
/// The limits are checked against header-declared dimensions and the canonical
/// output size. A malformed header cannot request an unbounded allocation.
///
////////////////////////////////////////////////////////////
struct SFML_GRAPHICS_API TextureUploadLimits
{
    std::uint32_t maxWidth{16384};                          //!< Maximum accepted width in pixels
    std::uint32_t maxHeight{16384};                         //!< Maximum accepted height in pixels
    std::size_t   maxInputBytes{64ull * 1024 * 1024};      //!< Maximum encoded input size in bytes
    std::size_t   maxRgba8Bytes{128ull * 1024 * 1024};     //!< Maximum canonical RGBA8 payload in bytes
    std::size_t   maxRgba32FloatBytes{128ull * 1024 * 1024}; //!< Maximum canonical RGBA32F payload in bytes
};

////////////////////////////////////////////////////////////
/// \brief Observable result of a conversion attempt
///
////////////////////////////////////////////////////////////
enum class TextureUploadConversionStatus : std::uint8_t
{
    Success,               //!< Conversion succeeded and `image` is valid
    InvalidArgument,       //!< A null pointer, zero size, or invalid output was supplied
    InputTooLarge,         //!< The encoded input exceeds `TextureUploadLimits::maxInputBytes`
    DimensionTooLarge,     //!< A header dimension exceeds the configured dimension limit
    BufferLimitExceeded,   //!< The canonical output exceeds its byte limit
    UnsupportedFormat,     //!< The bytes do not match a supported texture format
    CorruptHeader,         //!< A recognized header is internally inconsistent
    TruncatedData,         //!< The encoded stream ends before all declared pixels are available
    DecodeFailed,          //!< The underlying decoder rejected the encoded data
    AllocationFailed       //!< The process could not allocate the bounded output buffer
};

////////////////////////////////////////////////////////////
/// \brief Conversion result with both a status and the produced image
///
////////////////////////////////////////////////////////////
struct SFML_GRAPHICS_API TextureUploadConversionResult
{
    TextureUploadConversionStatus status{TextureUploadConversionStatus::UnsupportedFormat}; //!< Conversion outcome
    TextureUploadImage            image; //!< Valid when `status` is `Success`

    ////////////////////////////////////////////////////////////
    /// \brief Check whether conversion succeeded
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return status == TextureUploadConversionStatus::Success;
    }
};

////////////////////////////////////////////////////////////
/// \brief Convert arbitrary uploaded image bytes into a render-ready texture buffer
///
/// The converter has no mutable per-call state. A single instance may be shared
/// by multiple upload threads; every call uses its own decoder context and
/// output buffer.
///
/// Supported input families include PNG, JPEG, BMP, TGA, GIF, PSD, PIC, PNM,
/// QOI and Radiance HDR. LDR images are normalized to straight RGBA8. HDR
/// images are normalized to RGBA32F without tone mapping or clamping.
/// Dimensions are preserved; the component never pads to a power of two.
///
////////////////////////////////////////////////////////////
class SFML_GRAPHICS_API TextureUploadConverter
{
public:
    ////////////////////////////////////////////////////////////
    /// \brief Construct a converter with the default hard limits
    ///
    ////////////////////////////////////////////////////////////
    TextureUploadConverter() noexcept = default;

    ////////////////////////////////////////////////////////////
    /// \brief Construct a converter with custom hard limits
    ///
    /// Zero or otherwise unusable limit fields are normalized to the defaults.
    ///
    /// \param limits Maximum dimensions and buffer sizes
    ///
    ////////////////////////////////////////////////////////////
    explicit TextureUploadConverter(TextureUploadLimits limits) noexcept;

    ////////////////////////////////////////////////////////////
    /// \brief Return the effective resource limits
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] const TextureUploadLimits& getLimits() const noexcept;

    ////////////////////////////////////////////////////////////
    /// \brief Convert encoded image data and return a detailed result
    ///
    /// \param data Pointer to the complete encoded image
    /// \param size Number of bytes in `data`
    ///
    /// \return Conversion status and, on success, the render-ready image
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] TextureUploadConversionResult convert(const void* data, std::size_t size) const;

    ////////////////////////////////////////////////////////////
    /// \brief Convert encoded image data and return the image as an optional
    ///
    /// \param data Pointer to the complete encoded image
    /// \param size Number of bytes in `data`
    ///
    /// \return The converted image, or `std::nullopt` when rejection occurs
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] std::optional<TextureUploadImage> convertImage(const void* data, std::size_t size) const;

    ////////////////////////////////////////////////////////////
    /// \brief Convert encoded image data into a caller-provided output object
    ///
    /// On failure, `output` is cleared. On success, it is replaced with the
    /// converted image.
    ///
    /// \param data   Pointer to the complete encoded image
    /// \param size   Number of bytes in `data`
    /// \param output Destination image descriptor
    ///
    /// \return `true` if conversion succeeded
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] bool convert(const void* data, std::size_t size, TextureUploadImage& output) const;

    ////////////////////////////////////////////////////////////
    /// \brief Identify an image format from its leading bytes
    ///
    /// This function only inspects a small prefix and never allocates or
    /// decodes. TGA has no reliable magic number and may remain `Unknown`.
    ///
    /// \param data Pointer to encoded image bytes
    /// \param size Number of available bytes
    ///
    /// \return The detected format, or `TextureUploadFormat::Unknown`
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] static TextureUploadFormat identifyFormat(const void* data, std::size_t size) noexcept;

    ////////////////////////////////////////////////////////////
    /// \brief Read the declared dimensions from a recognized header
    ///
    /// This is a bounded header probe. It does not validate the compressed
    /// payload or allocate pixel storage.
    ///
    /// \param format Format returned by `identifyFormat` or another known format
    /// \param data   Pointer to encoded image bytes
    /// \param size   Number of available bytes
    ///
    /// \return Declared width and height, or `std::nullopt` if unavailable
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] static std::optional<Vector2u> readHeaderSize(TextureUploadFormat format,
                                                                 const void* data,
                                                                 std::size_t size) noexcept;

private:
    TextureUploadLimits m_limits{}; //!< Effective hard limits
};

} // namespace sf
