#include <SFML/Graphics/Image.hpp>
#include <SFML/Graphics/TextureUploadConverter.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <SystemUtil.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
using sf::TextureUploadConverter;
using sf::TextureUploadFormat;
using sf::TextureUploadImage;
using sf::TextureUploadLimits;
using sf::TextureUploadPixelFormat;
using sf::TextureUploadConversionStatus;

std::vector<std::uint8_t> toBytes(const std::vector<std::byte>& memory)
{
    return {reinterpret_cast<const std::uint8_t*>(memory.data()),
            reinterpret_cast<const std::uint8_t*>(memory.data()) + memory.size()};
}

std::vector<std::uint8_t> loadFixtureBytes(const char* filename)
{
    return toBytes(loadIntoMemory(filename));
}

std::vector<std::uint8_t> encodeImage(const sf::Image& image, std::string_view format)
{
    const std::optional<std::vector<std::uint8_t>> encoded = image.saveToMemory(format);
    REQUIRE(encoded.has_value());
    return *encoded;
}

std::vector<std::uint8_t> imagePixels(const sf::Image& image)
{
    const sf::Vector2u size = image.getSize();
    std::vector<std::uint8_t> pixels;
    pixels.reserve(static_cast<std::size_t>(size.x) * size.y * 4);

    for (std::uint32_t y = 0; y < size.y; ++y)
    {
        for (std::uint32_t x = 0; x < size.x; ++x)
        {
            const sf::Color color = image.getPixel({x, y});
            pixels.push_back(color.r);
            pixels.push_back(color.g);
            pixels.push_back(color.b);
            pixels.push_back(color.a);
        }
    }

    return pixels;
}

sf::Image makePattern(sf::Vector2u size, bool useAlpha)
{
    sf::Image image(size, sf::Color::Black);

    for (std::uint32_t y = 0; y < size.y; ++y)
    {
        for (std::uint32_t x = 0; x < size.x; ++x)
        {
            const auto red   = static_cast<std::uint8_t>((x * 37u + y * 71u + 11u) & 0xffu);
            const auto green = static_cast<std::uint8_t>((x * 43u + y * 17u + 53u) & 0xffu);
            const auto blue  = static_cast<std::uint8_t>((x * 7u + y * 59u + 97u) & 0xffu);
            const auto alpha = useAlpha ? static_cast<std::uint8_t>((x * 255u) / std::max(1u, size.x - 1u)) : 255u;
            image.setPixel({x, y}, sf::Color(red, green, blue, alpha));
        }
    }

    return image;
}

void checkRgba8Pixels(const TextureUploadImage& image, const std::vector<std::uint8_t>& expected)
{
    REQUIRE(image.pixelFormat == TextureUploadPixelFormat::Rgba8Unorm);
    REQUIRE(image.pixels.size() == expected.size());

    for (std::size_t i = 0; i < expected.size(); ++i)
        CHECK(image.pixels[i] == expected[i]);
}

void checkMatchesReferenceImage(const std::vector<std::uint8_t>& encoded,
                                const TextureUploadConverter& converter)
{
    sf::Image reference;
    REQUIRE(reference.loadFromMemory(encoded.data(), encoded.size()));

    const auto result = converter.convert(encoded.data(), encoded.size());
    REQUIRE(result.status == TextureUploadConversionStatus::Success);

    const TextureUploadImage& image = result.image;
    CHECK(image.size == reference.getSize());
    CHECK(image.pixelFormat == TextureUploadPixelFormat::Rgba8Unorm);
    CHECK(image.rowPitch == static_cast<std::size_t>(reference.getSize().x) * 4);
    REQUIRE(image.pixels.size() == static_cast<std::size_t>(reference.getSize().x) *
                                       static_cast<std::size_t>(reference.getSize().y) * 4);

    const std::uint8_t* expected = reference.getPixelsPtr();
    for (std::size_t i = 0; i < image.pixels.size(); ++i)
        CHECK(image.pixels[i] == expected[i]);
}

std::vector<std::uint8_t> makeHdrImage()
{
    constexpr std::uint32_t Width  = 7;
    constexpr std::uint32_t Height = 5;

    std::vector<std::uint8_t> hdr;
    const char* header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 5 +X 7\n";
    hdr.insert(hdr.end(), header, header + std::strlen(header));

    for (std::uint32_t y = 0; y < Height; ++y)
    {
        for (std::uint32_t x = 0; x < Width; ++x)
        {
            const int exponent = 136 + static_cast<int>((x + y) % 3);
            hdr.push_back(static_cast<std::uint8_t>(20 + x * 10 + y * 5));
            hdr.push_back(static_cast<std::uint8_t>(40 + x * 6 + y * 9));
            hdr.push_back(static_cast<std::uint8_t>(60 + x * 4 + y * 3));
            hdr.push_back(static_cast<std::uint8_t>(exponent));
        }
    }

    return hdr;
}

std::vector<std::uint8_t> makeRleHdrImage()
{
    constexpr std::array<std::uint8_t, 4> ChannelValues{20, 40, 60, 136};
    std::vector<std::uint8_t> hdr;
    const char* header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 8\n";
    hdr.insert(hdr.end(), header, header + std::strlen(header));

    hdr.push_back(2);
    hdr.push_back(2);
    hdr.push_back(0);
    hdr.push_back(8);

    for (const std::uint8_t value : ChannelValues)
    {
        hdr.push_back(static_cast<std::uint8_t>(128 + 8));
        hdr.push_back(value);
    }

    return hdr;
}

std::vector<std::uint8_t> makeFakeQoiHeader(std::uint32_t width, std::uint32_t height)
{
    std::vector<std::uint8_t> qoi(22, 0);
    std::memcpy(qoi.data(), "qoif", 4);
    qoi[4] = static_cast<std::uint8_t>((width >> 24) & 0xff);
    qoi[5] = static_cast<std::uint8_t>((width >> 16) & 0xff);
    qoi[6] = static_cast<std::uint8_t>((width >> 8) & 0xff);
    qoi[7] = static_cast<std::uint8_t>(width & 0xff);
    qoi[8] = static_cast<std::uint8_t>((height >> 24) & 0xff);
    qoi[9] = static_cast<std::uint8_t>((height >> 16) & 0xff);
    qoi[10] = static_cast<std::uint8_t>((height >> 8) & 0xff);
    qoi[11] = static_cast<std::uint8_t>(height & 0xff);
    qoi[12] = 4;
    qoi[13] = 0;
    std::fill(qoi.begin() + 14, qoi.begin() + 21, std::uint8_t{0});
    qoi[21] = 1;
    return qoi;
}

sf::Image makeGradient(sf::Vector2u size)
{
    sf::Image image(size, sf::Color::Black);

    for (std::uint32_t y = 0; y < size.y; ++y)
    {
        for (std::uint32_t x = 0; x < size.x; ++x)
        {
            const auto red = static_cast<std::uint8_t>((x * 255u) / std::max(1u, size.x - 1u));
            const auto green = static_cast<std::uint8_t>((y * 255u) / std::max(1u, size.y - 1u));
            const auto blue = static_cast<std::uint8_t>(
                ((x + y) * 255u) / std::max(1u, size.x + size.y - 2u));
            image.setPixel({x, y}, sf::Color(red, green, blue, 255));
        }
    }

    return image;
}

bool verifySolidImage(const TextureUploadImage& image, std::uint32_t width, std::uint32_t height,
                      std::uint8_t red, std::uint8_t green, std::uint8_t blue, std::uint8_t alpha)
{
    if ((image.size != sf::Vector2u{width, height}) ||
        (image.pixelFormat != TextureUploadPixelFormat::Rgba8Unorm) ||
        (image.pixels.size() != static_cast<std::size_t>(width) * height * 4))
    {
        return false;
    }

    for (std::size_t i = 0; i < image.pixels.size(); i += 4)
    {
        if ((image.pixels[i] != red) || (image.pixels[i + 1] != green) ||
            (image.pixels[i + 2] != blue) || (image.pixels[i + 3] != alpha))
        {
            return false;
        }
    }

    return true;
}
} // namespace

TEST_CASE("[Graphics] sf::TextureUploadConverter")
{
    TextureUploadConverter converter;

    SECTION("Identifies common magic headers")
    {
        const sf::Image image = makePattern({9, 5}, true);
        const auto png = encodeImage(image, "png");
        const auto bmp = encodeImage(image, "bmp");
        const auto tga = encodeImage(image, "tga");

        CHECK(TextureUploadConverter::identifyFormat(png.data(), png.size()) == TextureUploadFormat::Png);
        CHECK(TextureUploadConverter::identifyFormat(bmp.data(), bmp.size()) == TextureUploadFormat::Bmp);
        CHECK(TextureUploadConverter::identifyFormat(tga.data(), tga.size()) == TextureUploadFormat::Unknown);
        CHECK(TextureUploadConverter::identifyFormat(nullptr, 0) == TextureUploadFormat::Unknown);

        const auto qoi = loadFixtureBytes("sfml-logo-big.qoi");
        CHECK(TextureUploadConverter::identifyFormat(qoi.data(), qoi.size()) == TextureUploadFormat::Qoi);

        const auto hdr = makeHdrImage();
        CHECK(TextureUploadConverter::identifyFormat(hdr.data(), hdr.size()) == TextureUploadFormat::Hdr);
    }

    SECTION("Preserves NPOT dimensions, alpha and colors across lossless formats")
    {
        constexpr sf::Vector2u PatternSize{13, 7};
        const sf::Image        pattern = makePattern(PatternSize, true);
        const auto             expected = imagePixels(pattern);

        const auto png = encodeImage(pattern, "png");
        const auto tga = encodeImage(pattern, "tga");
        const auto bmp = encodeImage(pattern, "bmp");

        const auto pngResult = converter.convert(png.data(), png.size());
        REQUIRE(pngResult);
        CHECK(pngResult.image.sourceFormat == TextureUploadFormat::Png);
        CHECK(pngResult.image.size == PatternSize);
        CHECK(pngResult.image.rowPitch == PatternSize.x * 4);
        checkRgba8Pixels(pngResult.image, expected);

        const auto tgaResult = converter.convert(tga.data(), tga.size());
        REQUIRE(tgaResult);
        CHECK(tgaResult.image.size == PatternSize);
        checkRgba8Pixels(tgaResult.image, pngResult.image.pixels);

        const auto bmpResult = converter.convert(bmp.data(), bmp.size());
        REQUIRE(bmpResult);
        CHECK(bmpResult.image.size == PatternSize);
        checkRgba8Pixels(bmpResult.image, pngResult.image.pixels);

        constexpr std::array<std::uint8_t, 5> AlphaValues{0, 64, 128, 192, 255};
        sf::Image alphaImage(sf::Vector2u{AlphaValues.size(), 1}, sf::Color::Black);
        for (std::size_t x = 0; x < AlphaValues.size(); ++x)
            alphaImage.setPixel({static_cast<std::uint32_t>(x), 0}, sf::Color(10, 20, 30, AlphaValues[x]));

        const auto alphaPng = encodeImage(alphaImage, "png");
        const auto alphaResult = converter.convert(alphaPng.data(), alphaPng.size());
        REQUIRE(alphaResult);
        REQUIRE(alphaResult.image.pixels.size() == AlphaValues.size() * 4);
        for (std::size_t x = 0; x < AlphaValues.size(); ++x)
            CHECK(alphaResult.image.pixels[x * 4 + 3] == AlphaValues[x]);
    }

    SECTION("Converts every shipped common format identically to sf::Image")
    {
        for (const char* filename :
             {"sfml-logo-big.png", "sfml-logo-big.bmp", "sfml-logo-big.jpg", "sfml-logo-big.gif",
              "sfml-logo-big.psd", "sfml-logo-big.qoi"})
        {
            DYNAMIC_SECTION(filename)
            {
                const auto encoded = loadFixtureBytes(filename);
                checkMatchesReferenceImage(encoded, converter);
            }
        }
    }

    SECTION("Keeps JPEG colors within encoding tolerance")
    {
        const sf::Image opaque = makeGradient({17, 11});
        const auto      expected = imagePixels(opaque);
        const auto      jpeg = encodeImage(opaque, "jpg");

        const auto result = converter.convert(jpeg.data(), jpeg.size());
        REQUIRE(result);
        CHECK(result.image.size == sf::Vector2u{17, 11});
        REQUIRE(result.image.pixels.size() == expected.size());

        for (std::size_t i = 0; i < expected.size(); i += 4)
        {
            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                const int difference = std::abs(static_cast<int>(result.image.pixels[i + channel]) -
                                                 static_cast<int>(expected[i + channel]));
                CHECK(difference <= 16);
            }
            CHECK(result.image.pixels[i + 3] == 255);
        }
    }

    SECTION("Preserves HDR float values without LDR clamping")
    {
        const auto hdr = makeHdrImage();
        const auto result = converter.convert(hdr.data(), hdr.size());
        REQUIRE(result);

        const TextureUploadImage& image = result.image;
        CHECK(image.pixelFormat == TextureUploadPixelFormat::Rgba32Float);
        CHECK(image.sourceFormat == TextureUploadFormat::Hdr);
        CHECK(image.size == sf::Vector2u{7, 5});
        CHECK(image.rowPitch == 7 * 16);
        REQUIRE(image.pixels.size() == 7 * 5 * 16);

        std::vector<float> floats(static_cast<std::size_t>(7) * 5 * 4);
        std::memcpy(floats.data(), image.pixels.data(), image.pixels.size());
        std::size_t pixelIndex = 0;
        bool foundHighDynamicRangeValue = false;

        for (std::uint32_t y = 0; y < 5; ++y)
        {
            for (std::uint32_t x = 0; x < 7; ++x, ++pixelIndex)
            {
                const int exponent = 136 + static_cast<int>((x + y) % 3);
                const float scale = std::ldexp(1.0f, exponent - 136);
                const float expectedRed = scale * static_cast<float>(20 + x * 10 + y * 5);
                const float expectedGreen = scale * static_cast<float>(40 + x * 6 + y * 9);
                const float expectedBlue = scale * static_cast<float>(60 + x * 4 + y * 3);

                CHECK(floats[pixelIndex * 4 + 0] == Catch::Approx(expectedRed).margin(1e-5f));
                CHECK(floats[pixelIndex * 4 + 1] == Catch::Approx(expectedGreen).margin(1e-5f));
                CHECK(floats[pixelIndex * 4 + 2] == Catch::Approx(expectedBlue).margin(1e-5f));
                CHECK(floats[pixelIndex * 4 + 3] == 1.0f);

                foundHighDynamicRangeValue = foundHighDynamicRangeValue || (expectedRed > 255.0f);
            }
        }

        CHECK(foundHighDynamicRangeValue);
    }

    SECTION("Decodes RLE Radiance HDR scanlines")
    {
        const auto hdr = makeRleHdrImage();
        const auto result = converter.convert(hdr.data(), hdr.size());
        REQUIRE(result);

        const TextureUploadImage& image = result.image;
        CHECK(image.pixelFormat == TextureUploadPixelFormat::Rgba32Float);
        CHECK(image.size == sf::Vector2u{8, 1});
        REQUIRE(image.pixels.size() == 8 * 1 * 16);

        std::vector<float> floats(image.pixels.size() / 4);
        std::memcpy(floats.data(), image.pixels.data(), image.pixels.size());

        for (std::size_t x = 0; x < 8; ++x)
        {
            CHECK(floats[x * 4 + 0] == Catch::Approx(20.0f).margin(1e-6f));
            CHECK(floats[x * 4 + 1] == Catch::Approx(40.0f).margin(1e-6f));
            CHECK(floats[x * 4 + 2] == Catch::Approx(60.0f).margin(1e-6f));
            CHECK(floats[x * 4 + 3] == 1.0f);
        }
    }

    SECTION("Rejects invalid arguments and junk without throwing")
    {
        TextureUploadImage output;

        CHECK(converter.convert(nullptr, 0).status == TextureUploadConversionStatus::InvalidArgument);
        CHECK(!converter.convert(nullptr, 4, output));
        CHECK(output.pixels.empty());

        const std::vector<std::uint8_t> junk = {0x00, 0x01, 0x02, 0x03, 0xff, 0xd8, 0xff, 0x99};
        const auto result = converter.convert(junk.data(), junk.size());
        CHECK((result.status == TextureUploadConversionStatus::UnsupportedFormat ||
               result.status == TextureUploadConversionStatus::CorruptHeader ||
               result.status == TextureUploadConversionStatus::DecodeFailed));
        CHECK(!converter.convert(junk.data(), junk.size(), output));
        CHECK(output.pixels.empty());
    }

    SECTION("Rejects forged dimensions before large allocation")
    {
        const auto huge = makeFakeQoiHeader(0xffffffffu, 0xffffffffu);
        const auto hugeResult = converter.convert(huge.data(), huge.size());
        CHECK(!hugeResult);
        CHECK(hugeResult.status == TextureUploadConversionStatus::DimensionTooLarge);

        const auto aboveDefault = makeFakeQoiHeader(20000, 20000);
        const auto limitedDimensionResult = converter.convert(aboveDefault.data(), aboveDefault.size());
        CHECK(!limitedDimensionResult);
        CHECK(limitedDimensionResult.status == TextureUploadConversionStatus::DimensionTooLarge);

        const std::string fakeHdrHeader = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 100000 +X 100000\n";
        const std::vector<std::uint8_t> fakeHdr(fakeHdrHeader.begin(), fakeHdrHeader.end());
        const auto hugeHdrResult = converter.convert(fakeHdr.data(), fakeHdr.size());
        CHECK(!hugeHdrResult);
        CHECK(hugeHdrResult.status == TextureUploadConversionStatus::DimensionTooLarge);
    }

    SECTION("Enforces configurable input and output byte limits")
    {
        TextureUploadLimits limits;
        limits.maxWidth = 1024;
        limits.maxHeight = 1024;
        limits.maxInputBytes = 64;
        limits.maxRgba8Bytes = 64;
        limits.maxRgba32FloatBytes = 64;

        const TextureUploadConverter limitedConverter(limits);
        const auto png = encodeImage(makePattern({9, 5}, true), "png");

        CHECK(limitedConverter.convert(png.data(), png.size()).status ==
              TextureUploadConversionStatus::InputTooLarge);

        const auto oversizedPixels = makeFakeQoiHeader(10, 10);
        const auto result = limitedConverter.convert(oversizedPixels.data(), oversizedPixels.size());
        CHECK(!result);
        CHECK(result.status == TextureUploadConversionStatus::BufferLimitExceeded);

        TextureUploadLimits zeroLimits;
        const TextureUploadConverter defaultedConverter(zeroLimits);
        REQUIRE(defaultedConverter.getLimits().maxWidth == 16384);
        REQUIRE(defaultedConverter.getLimits().maxRgba8Bytes == 128ull * 1024 * 1024);
    }

    SECTION("Rejects truncated encoded streams and clears reused output")
    {
        const auto png = encodeImage(makePattern({31, 17}, true), "png");

        for (const std::size_t cut : {std::size_t{1}, std::size_t{8}, png.size() / 2, png.size() - 32})
        {
            const std::vector<std::uint8_t> truncated(png.begin(), png.begin() + static_cast<std::ptrdiff_t>(cut));
            CHECK(!converter.convert(truncated.data(), truncated.size()));
        }

        const auto qoi = loadFixtureBytes("sfml-logo-big.qoi");
        for (const std::size_t cut : {std::size_t{22}, qoi.size() / 2, qoi.size() - 16})
        {
            const std::vector<std::uint8_t> truncated(qoi.begin(), qoi.begin() + static_cast<std::ptrdiff_t>(cut));
            CHECK(!converter.convert(truncated.data(), truncated.size()));
        }

        const auto hdr = makeHdrImage();
        for (const std::size_t cut : {std::size_t{45}, std::size_t{100}, hdr.size() / 2})
        {
            const std::vector<std::uint8_t> truncated(hdr.begin(), hdr.begin() + static_cast<std::ptrdiff_t>(cut));
            CHECK(!converter.convert(truncated.data(), truncated.size()));
        }

        TextureUploadImage reused;
        REQUIRE(converter.convert(png.data(), png.size(), reused));
        REQUIRE(!reused.pixels.empty());

        const std::vector<std::uint8_t> junk = {1, 2, 3, 4};
        REQUIRE(!converter.convert(junk.data(), junk.size(), reused));
        CHECK(reused.pixels.empty());
        CHECK(reused.size == sf::Vector2u{});
    }

    SECTION("Shares one converter across threads without cross-image data")
    {
        const auto redImage = sf::Image(sf::Vector2u{7, 5}, sf::Color(201, 37, 11, 255));
        const auto blueImage = sf::Image(sf::Vector2u{11, 9}, sf::Color(12, 187, 223, 128));
        const auto redPng = encodeImage(redImage, "png");
        const auto bluePng = encodeImage(blueImage, "png");

        constexpr int ThreadCount = 8;
        constexpr int Iterations = 100;
        std::vector<std::thread> threads;
        std::atomic<int> failures{0};

        for (int threadIndex = 0; threadIndex < ThreadCount; ++threadIndex)
        {
            threads.emplace_back([&, threadIndex]()
            {
                for (int iteration = 0; iteration < Iterations; ++iteration)
                {
                    const bool useRed = ((threadIndex + iteration) % 2 == 0);
                    const auto& encoded = useRed ? redPng : bluePng;
                    TextureUploadImage image;

                    if (!converter.convert(encoded.data(), encoded.size(), image))
                    {
                        failures.fetch_add(1, std::memory_order_relaxed);
                        continue;
                    }

                    const bool valid = useRed
                                           ? verifySolidImage(image, 7, 5, 201, 37, 11, 255)
                                           : verifySolidImage(image, 11, 9, 12, 187, 223, 128);
                    if (!valid)
                        failures.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }

        for (std::thread& thread : threads)
            thread.join();

        CHECK(failures.load() == 0);
    }
}
