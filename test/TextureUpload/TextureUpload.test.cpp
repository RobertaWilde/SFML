// Tests for the scene-isolated texture upload pipeline.
//
// Covers the four acceptance properties of the task:
//   1. textures of different scenes never interfere ([isolation])
//   2. concurrent uploads never overwrite each other ([concurrency])
//   3. tampered texture descriptors are rejected ([integrity])
//   4. upload bandwidth is capped ([bandwidth])
//
// The Catch2 v2 single header is vendored under third_party so the suite can
// be built offline with any C++17 compiler.

#define CATCH_CONFIG_MAIN
#include "catch2/catch.hpp"

#include <SFML/TextureUpload/TextureUploadService.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using namespace sf::TextureUpload;
using Clock = BandwidthLimiter::Clock;

namespace
{

std::vector<std::uint8_t> rgbaSolid(std::uint32_t width,
                                   std::uint32_t height,
                                   std::uint8_t red,
                                   std::uint8_t green,
                                   std::uint8_t blue,
                                   std::uint8_t alpha = 255)
{
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t index = 0; index < pixels.size(); index += 4)
    {
        pixels[index + 0] = red;
        pixels[index + 1] = green;
        pixels[index + 2] = blue;
        pixels[index + 3] = alpha;
    }
    return pixels;
}

std::vector<std::uint8_t> rgbSolid(std::uint32_t width,
                                  std::uint32_t height,
                                  std::uint8_t red,
                                  std::uint8_t green,
                                  std::uint8_t blue)
{
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 3u);
    for (std::size_t index = 0; index < pixels.size(); index += 3)
    {
        pixels[index + 0] = red;
        pixels[index + 1] = green;
        pixels[index + 2] = blue;
    }
    return pixels;
}

// Deterministic per-byte pattern; a different seed yields a different image.
std::vector<std::uint8_t> rgbaPattern(std::uint32_t width, std::uint32_t height, unsigned seed)
{
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u);
    for (std::size_t index = 0; index < pixels.size(); ++index)
    {
        pixels[index] =
            static_cast<std::uint8_t>((index * 31u + seed * 109u + 17u) & 0xFFu);
    }
    return pixels;
}

bool containsByte(const std::vector<std::uint8_t>& pixels, std::uint8_t value)
{
    return std::find(pixels.begin(), pixels.end(), value) != pixels.end();
}

} // namespace

TEST_CASE("CRC-32 matches the standard check vectors", "[integrity][crc]")
{
    const char sample[] = "123456789";
    REQUIRE(crc32(reinterpret_cast<const std::uint8_t*>(sample), 9) == 0xCBF43926u);
    REQUIRE(crc32(nullptr, 0) == 0x00000000u);

    const std::vector<std::uint8_t> empty;
    REQUIRE(crc32(empty) == 0u);

    const std::vector<std::uint8_t> payload = {0x00, 0x01, 0x02, 0xFF};
    REQUIRE(crc32(payload) == crc32(payload.data(), payload.size()));
}

TEST_CASE("Well-formed descriptors validate and every tamper class is rejected", "[integrity]")
{
    constexpr std::uint32_t width = 4;
    constexpr std::uint32_t height = 4;
    const std::vector<std::uint8_t> payload = rgbaPattern(width, height, 7);
    const TextureDescriptor good = makeDescriptor(width, height, PixelFormat::RGBA8, payload);

    REQUIRE(good.payloadBytes == 64u);
    REQUIRE(validateUpload(good, payload) == RejectReason::None);

    TextureDescriptor mutated = good;
    mutated.magic = 0;
    CHECK(validateUpload(mutated, payload) == RejectReason::BadDescriptorMagic);

    mutated = good;
    mutated.version = 9;
    CHECK(validateUpload(mutated, payload) == RejectReason::UnsupportedVersion);

    mutated = good;
    mutated.format = static_cast<PixelFormat>(42);
    CHECK(validateUpload(mutated, payload) == RejectReason::UnsupportedFormat);

    mutated = good;
    mutated.width = 0;
    CHECK(validateUpload(mutated, payload) == RejectReason::InvalidDimensions);

    mutated = good;
    mutated.height = MaxTextureDimension + 1;
    CHECK(validateUpload(mutated, payload) == RejectReason::InvalidDimensions);

    mutated = good;
    mutated.payloadBytes += 1;
    CHECK(validateUpload(mutated, payload) == RejectReason::PayloadSizeMismatch);

    mutated = good;
    mutated.payloadBytes = 12; // contradicts width*height*bpp = 64
    CHECK(validateUpload(mutated, payload) == RejectReason::PayloadSizeMismatch);

    // Geometry and declared size are rewritten consistently but the real buffer
    // still has 64 bytes: the actual-size invariant catches the tampering.
    mutated = good;
    mutated.width = 2;
    mutated.height = 4;
    mutated.payloadBytes = 32;
    CHECK(validateUpload(mutated, payload) == RejectReason::PayloadSizeMismatch);

    mutated = good;
    mutated.checksum ^= 0xFFFFFFFFu;
    CHECK(validateUpload(mutated, payload) == RejectReason::ChecksumMismatch);

    std::vector<std::uint8_t> tamperedPayload = payload;
    tamperedPayload[10] = static_cast<std::uint8_t>(tamperedPayload[10] ^ 0x01u);
    CHECK(validateUpload(good, tamperedPayload) == RejectReason::ChecksumMismatch);

    // Each supported format round-trips with its exact byte count.
    const std::vector<std::uint8_t> rgb = rgbSolid(4, 4, 10, 20, 30);
    REQUIRE(rgb.size() == 48u);
    const TextureDescriptor rgbDescriptor = makeDescriptor(4, 4, PixelFormat::RGB8, rgb);
    REQUIRE(rgbDescriptor.payloadBytes == 48u);
    REQUIRE(validateUpload(rgbDescriptor, rgb) == RejectReason::None);

    const std::vector<std::uint8_t> grayPayload(16, 0x55);
    const TextureDescriptor grayDescriptor = makeDescriptor(4, 4, PixelFormat::Gray8, grayPayload);
    REQUIRE(grayDescriptor.payloadBytes == 16u);
    REQUIRE(validateUpload(grayDescriptor, grayPayload) == RejectReason::None);

    // Descriptor claims RGB8 geometry while the supplied buffer is RGBA-sized.
    CHECK(validateUpload(rgbDescriptor, payload) == RejectReason::PayloadSizeMismatch);
}

TEST_CASE("Service rejects tampered descriptors and stores nothing", "[integrity][service]")
{
    TextureUploadService service;
    service.registerScene("scene");

    const std::vector<std::uint8_t> goodPayload = rgbaSolid(2, 2, 11, 22, 33);
    const TextureDescriptor goodDescriptor = makeDescriptor(2, 2, PixelFormat::RGBA8, goodPayload);
    const UploadResult accepted = service.upload("scene", "good", goodDescriptor, goodPayload);
    REQUIRE(accepted.accepted());

    const std::uint64_t grantedBefore = service.bandwidthLimiter().grantedBytes();

    struct TamperCase
    {
        std::string name;
        TextureDescriptor descriptor;
        std::vector<std::uint8_t> payload;
        RejectReason expected;
    };

    std::vector<TamperCase> cases;

    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.magic ^= 0x01u;
        cases.push_back({"bad-magic", descriptor, goodPayload, RejectReason::BadDescriptorMagic});
    }
    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.version = 7;
        cases.push_back({"bad-version", descriptor, goodPayload, RejectReason::UnsupportedVersion});
    }
    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.format = static_cast<PixelFormat>(99);
        cases.push_back({"bad-format", descriptor, goodPayload, RejectReason::UnsupportedFormat});
    }
    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.width = 0;
        cases.push_back({"bad-dimensions", descriptor, goodPayload, RejectReason::InvalidDimensions});
    }
    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.payloadBytes = 999;
        cases.push_back({"bad-size", descriptor, goodPayload, RejectReason::PayloadSizeMismatch});
    }
    {
        TextureDescriptor descriptor = goodDescriptor;
        descriptor.checksum = 0;
        cases.push_back({"bad-checksum", descriptor, goodPayload, RejectReason::ChecksumMismatch});
    }
    {
        std::vector<std::uint8_t> payload = goodPayload;
        payload.back() ^= 0x01u;
        cases.push_back({"tampered-pixels", goodDescriptor, payload, RejectReason::ChecksumMismatch});
    }

    for (const TamperCase& testCase : cases)
    {
        const UploadResult result =
            service.upload("scene", testCase.name, testCase.descriptor, testCase.payload);
        CHECK_FALSE(result.accepted());
        CHECK(result.reason == testCase.expected);

        std::vector<std::uint8_t> readBack;
        CHECK_FALSE(service.readPixels("scene", testCase.name, readBack));
        CHECK_FALSE(service.textureInfo("scene", testCase.name).has_value());
    }

    REQUIRE(service.sceneTextureCount("scene") == 1u);
    // Rejected uploads fail before the bandwidth governor, so no bytes are charged.
    REQUIRE(service.bandwidthLimiter().grantedBytes() == grantedBefore);
}

TEST_CASE("Two scenes using the same texture name stay fully isolated", "[isolation]")
{
    TextureUploadService service;
    service.registerScene("scene-a");
    service.registerScene("scene-b");

    // Scene A: small red-ish image (3x2 RGBA = 24 bytes).
    const std::vector<std::uint8_t> imageA = rgbaSolid(3, 2, 10, 20, 30, 255);
    const TextureDescriptor descriptorA = makeDescriptor(3, 2, PixelFormat::RGBA8, imageA);

    // Scene B: larger green-ish image (2x4 RGBA = 32 bytes).
    const std::vector<std::uint8_t> imageB = rgbaSolid(2, 4, 200, 100, 50, 255);
    const TextureDescriptor descriptorB = makeDescriptor(2, 4, PixelFormat::RGBA8, imageB);

    const UploadResult uploadA = service.upload("scene-a", "main", descriptorA, imageA);
    const UploadResult uploadB = service.upload("scene-b", "main", descriptorB, imageB);
    REQUIRE(uploadA.accepted());
    REQUIRE(uploadB.accepted());
    REQUIRE(uploadA.textureId != uploadB.textureId);

    // Repeated reads must always return the owning scene's pixels.
    for (int iteration = 0; iteration < 64; ++iteration)
    {
        std::vector<std::uint8_t> pixelsA;
        std::vector<std::uint8_t> pixelsB;
        REQUIRE(service.readPixels("scene-a", "main", pixelsA));
        REQUIRE(service.readPixels("scene-b", "main", pixelsB));
        REQUIRE(pixelsA == imageA);
        REQUIRE(pixelsB == imageB);
        REQUIRE(pixelsA != pixelsB);
    }

    const std::optional<TextureInfo> infoA = service.textureInfo("scene-a", "main");
    const std::optional<TextureInfo> infoB = service.textureInfo("scene-b", "main");
    REQUIRE(infoA.has_value());
    REQUIRE(infoB.has_value());
    REQUIRE(infoA->width == 3u);
    REQUIRE(infoA->height == 2u);
    REQUIRE(infoB->width == 2u);
    REQUIRE(infoB->height == 4u);

    // An id belonging to A must not resolve inside B and vice versa.
    std::vector<std::uint8_t> crossRead;
    CHECK_FALSE(service.readPixelsById("scene-b", uploadA.textureId, crossRead));
    CHECK_FALSE(service.readPixelsById("scene-a", uploadB.textureId, crossRead));

    // Scene-private names are independent even when they do not overlap.
    const std::vector<std::uint8_t> onlyA = rgbaPattern(2, 2, 11);
    const std::vector<std::uint8_t> onlyB = rgbaPattern(2, 2, 22);
    REQUIRE(service.uploadPixels("scene-a", "a-only", 2, 2, PixelFormat::RGBA8, onlyA).accepted());
    REQUIRE(service.uploadPixels("scene-b", "b-only", 2, 2, PixelFormat::RGBA8, onlyB).accepted());

    CHECK_FALSE(service.readPixels("scene-b", "a-only", crossRead));
    CHECK_FALSE(service.readPixels("scene-a", "b-only", crossRead));

    const std::vector<std::string> namesA = service.textureNames("scene-a");
    const std::vector<std::string> namesB = service.textureNames("scene-b");
    CHECK(std::find(namesA.begin(), namesA.end(), "a-only") != namesA.end());
    CHECK(std::find(namesB.begin(), namesB.end(), "b-only") != namesB.end());
    CHECK(std::find(namesA.begin(), namesA.end(), "b-only") == namesA.end());
    CHECK(std::find(namesB.begin(), namesB.end(), "a-only") == namesB.end());
    REQUIRE(service.sceneTextureCount("scene-a") == 2u);
    REQUIRE(service.sceneTextureCount("scene-b") == 2u);
}

TEST_CASE("Reported symptom: A scene image never renders through scene B", "[isolation][regression]")
{
    TextureUploadService service;
    service.registerScene("alpha");
    service.registerScene("beta");

    // Distinctive images: A is dominated by marker byte 0xA1, B by 0x42.
    std::vector<std::uint8_t> imageA(16 * 16 * 4, 0xA1);
    for (std::size_t i = 3; i < imageA.size(); i += 4)
    {
        imageA[i] = 0xFF; // opaque alpha
    }
    std::vector<std::uint8_t> imageB(8 * 8 * 4, 0x42);
    for (std::size_t i = 3; i < imageB.size(); i += 4)
    {
        imageB[i] = 0xFF;
    }

    REQUIRE(service.uploadPixels("alpha", "scene-main", 16, 16, PixelFormat::RGBA8, imageA).accepted());
    REQUIRE(service.uploadPixels("beta", "scene-main", 8, 8, PixelFormat::RGBA8, imageB).accepted());

    std::vector<std::uint8_t> betaPixels;
    REQUIRE(service.readPixels("beta", "scene-main", betaPixels));
    REQUIRE(betaPixels == imageB);
    REQUIRE(betaPixels.size() == 256u);
    // B's image must not contain A's signature fill anywhere.
    CHECK_FALSE(containsByte(betaPixels, 0xA1));

    std::vector<std::uint8_t> alphaPixels;
    REQUIRE(service.readPixels("alpha", "scene-main", alphaPixels));
    REQUIRE(alphaPixels == imageA);
    CHECK_FALSE(containsByte(alphaPixels, 0x42));
}

TEST_CASE("Unknown and dropped scenes cannot be accessed", "[isolation]")
{
    TextureUploadService service;
    const std::vector<std::uint8_t> pixels = rgbaSolid(1, 1, 1, 2, 3);
    const TextureDescriptor descriptor = makeDescriptor(1, 1, PixelFormat::RGBA8, pixels);

    CHECK_FALSE(service.hasScene("missing"));
    const UploadResult result = service.upload("missing", "x", descriptor, pixels);
    CHECK_FALSE(result.accepted());
    CHECK(result.reason == RejectReason::UnknownScene);

    service.registerScene("temporary");
    REQUIRE(service.upload("temporary", "x", descriptor, pixels).accepted());
    REQUIRE(service.sceneTextureCount("temporary") == 1u);
    REQUIRE(service.dropScene("temporary"));
    CHECK_FALSE(service.hasScene("temporary"));
    REQUIRE(service.sceneTextureCount("temporary") == 0u);

    std::vector<std::uint8_t> out;
    CHECK_FALSE(service.readPixels("temporary", "x", out));

    // Re-registering starts with an empty namespace.
    service.registerScene("temporary");
    REQUIRE(service.sceneTextureCount("temporary") == 0u);
    REQUIRE(service.upload("temporary", "x", descriptor, pixels).accepted());
}

TEST_CASE("Concurrent distinct uploads are all stored without overwrite", "[concurrency]")
{
    TextureUploadService service;
    service.registerScene("shared-scene");

    constexpr int threadCount = 16;
    constexpr int uploadsPerThread = 25;
    constexpr int totalUploads = threadCount * uploadsPerThread;

    std::vector<UploadResult> results(totalUploads);
    std::vector<std::vector<std::uint8_t>> payloads(totalUploads);
    std::atomic<bool> start{false};

    std::vector<std::thread> threads;
    threads.reserve(threadCount);
    for (int thread = 0; thread < threadCount; ++thread)
    {
        threads.emplace_back([&, thread] {
            while (!start.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }
            for (int index = 0; index < uploadsPerThread; ++index)
            {
                const int globalIndex = thread * uploadsPerThread + index;
                payloads[globalIndex] = rgbaPattern(8, 4, static_cast<unsigned>(globalIndex + 1));
                const std::string name = "texture-" + std::to_string(globalIndex);
                results[globalIndex] = service.uploadPixels("shared-scene", name, 8, 4,
                                                           PixelFormat::RGBA8, payloads[globalIndex]);
            }
        });
    }

    start.store(true, std::memory_order_release);
    for (std::thread& thread : threads)
    {
        thread.join();
    }

    std::vector<TextureId> ids;
    ids.reserve(totalUploads);
    for (int index = 0; index < totalUploads; ++index)
    {
        CAPTURE(index);
        REQUIRE(results[index].accepted());
        ids.push_back(results[index].textureId);
    }

    // Every upload received a unique process-wide id.
    std::sort(ids.begin(), ids.end());
    REQUIRE(std::adjacent_find(ids.begin(), ids.end()) == ids.end());

    REQUIRE(service.sceneTextureCount("shared-scene") == static_cast<std::size_t>(totalUploads));
    REQUIRE(service.textureNames("shared-scene").size() == static_cast<std::size_t>(totalUploads));

    // Every stored image is exactly the payload its uploader supplied.
    for (int index = 0; index < totalUploads; ++index)
    {
        const std::string name = "texture-" + std::to_string(index);
        std::vector<std::uint8_t> readBack;
        REQUIRE(service.readPixels("shared-scene", name, readBack));
        REQUIRE(readBack == payloads[index]);
        REQUIRE(readBack == rgbaPattern(8, 4, static_cast<unsigned>(index + 1)));
    }
}

TEST_CASE("Concurrent uploads of one name elect exactly one winner", "[concurrency]")
{
    constexpr int contenderCount = 12;

    for (int round = 0; round < 5; ++round)
    {
        TextureUploadService service;
        service.registerScene("contested");

        std::vector<std::vector<std::uint8_t>> payloads(contenderCount);
        std::vector<UploadResult> results(contenderCount);
        std::atomic<bool> start{false};

        std::vector<std::thread> threads;
        threads.reserve(contenderCount);
        for (int contender = 0; contender < contenderCount; ++contender)
        {
            threads.emplace_back([&, contender] {
                payloads[contender] = rgbaPattern(4, 4, static_cast<unsigned>(contender + 100 + round));
                const TextureDescriptor contenderDescriptor =
                    makeDescriptor(4, 4, PixelFormat::RGBA8, payloads[contender]);
                while (!start.load(std::memory_order_acquire))
                {
                    std::this_thread::yield();
                }
                results[contender] =
                    service.upload("contested", "contested-name", contenderDescriptor, payloads[contender]);
            });
        }

        start.store(true, std::memory_order_release);
        for (std::thread& thread : threads)
        {
            thread.join();
        }

        int winners = 0;
        int conflicts = 0;
        int winnerIndex = -1;
        for (int contender = 0; contender < contenderCount; ++contender)
        {
            if (results[contender].accepted())
            {
                ++winners;
                winnerIndex = contender;
            }
            else
            {
                ++conflicts;
                CHECK(results[contender].reason == RejectReason::NameConflict);
            }
        }
        CAPTURE(round);
        REQUIRE(winners == 1);
        REQUIRE(conflicts == contenderCount - 1);
        REQUIRE(winnerIndex >= 0);

        REQUIRE(service.sceneTextureCount("contested") == 1u);
        std::vector<std::uint8_t> stored;
        REQUIRE(service.readPixels("contested", "contested-name", stored));
        // The single committed texture is the winner's own payload, never a mix.
        REQUIRE(stored == payloads[winnerIndex]);
    }
}

TEST_CASE("Concurrent same-name uploads to two scenes never cross", "[concurrency][isolation]")
{
    TextureUploadService service;
    service.registerScene("a");
    service.registerScene("b");

    constexpr int rounds = 32;
    for (int round = 0; round < rounds; ++round)
    {
        const std::vector<std::uint8_t> payloadA = rgbaPattern(6, 6, static_cast<unsigned>(round) + 1);
        const std::vector<std::uint8_t> payloadB =
            rgbaPattern(6, 6, static_cast<unsigned>(round) + 1000);
        const std::string name = "shared-" + std::to_string(round);

        UploadResult resultA;
        UploadResult resultB;
        std::atomic<bool> start{false};

        std::thread threadA([&] {
            while (!start.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }
            resultA = service.uploadPixels("a", name, 6, 6, PixelFormat::RGBA8, payloadA);
        });
        std::thread threadB([&] {
            while (!start.load(std::memory_order_acquire))
            {
                std::this_thread::yield();
            }
            resultB = service.uploadPixels("b", name, 6, 6, PixelFormat::RGBA8, payloadB);
        });

        start.store(true, std::memory_order_release);
        threadA.join();
        threadB.join();

        CAPTURE(round);
        REQUIRE(resultA.accepted());
        REQUIRE(resultB.accepted());

        std::vector<std::uint8_t> readA;
        std::vector<std::uint8_t> readB;
        REQUIRE(service.readPixels("a", name, readA));
        REQUIRE(service.readPixels("b", name, readB));
        REQUIRE(readA == payloadA);
        REQUIRE(readB == payloadB);
    }

    REQUIRE(service.sceneTextureCount("a") == static_cast<std::size_t>(rounds));
    REQUIRE(service.sceneTextureCount("b") == static_cast<std::size_t>(rounds));
}

TEST_CASE("Token bucket arithmetic enforces the rate on a deterministic clock", "[bandwidth]")
{
    BandwidthLimiter limiter(BandwidthLimiter::Config{1000, 1000});
    const Clock::time_point t0 = Clock::now();

    REQUIRE(limiter.tryConsume(1000, t0));       // full burst
    REQUIRE_FALSE(limiter.tryConsume(1, t0));    // bucket empty at the same instant
    REQUIRE(limiter.tryConsume(1, t0 + std::chrono::milliseconds(1))); // 1 refilled token
    REQUIRE_FALSE(limiter.tryConsume(1, t0 + std::chrono::milliseconds(1)));
    REQUIRE(limiter.tryConsume(500, t0 + std::chrono::milliseconds(501)));
    REQUIRE(limiter.grantedBytes() == 1501u);

    // Credit accumulates but never exceeds the burst capacity.
    BandwidthLimiter capped(BandwidthLimiter::Config{1000, 1000});
    REQUIRE(capped.tryConsume(1000, t0));
    REQUIRE(capped.tryConsume(1000, t0 + std::chrono::seconds(10)));
    REQUIRE(capped.availableTokens(t0 + std::chrono::seconds(11)) == 1000u);

    // Rate zero means unlimited.
    BandwidthLimiter unlimited(BandwidthLimiter::Config{0, 0});
    REQUIRE(unlimited.tryConsume(1'000'000'000ULL, t0));
    REQUIRE(unlimited.grantedBytes() == 1'000'000'000ULL);

    // Greedy simulated traffic at 10000 B/s with a 10000-byte burst: granted
    // bytes must stay within burst + rate * elapsed plus refill truncation slack.
    BandwidthLimiter greedy(BandwidthLimiter::Config{10000, 10000});
    std::uint64_t granted = 0;
    for (int step = 0; step <= 100; ++step)
    {
        const Clock::time_point now = t0 + std::chrono::milliseconds(10 * step);
        if (greedy.tryConsume(100, now))
        {
            granted += 100;
        }
        const double elapsedSeconds = 0.01 * step;
        const std::uint64_t allowed = 10000u + static_cast<std::uint64_t>(10000.0 * elapsedSeconds) + 256u;
        REQUIRE(granted <= allowed);
    }
    REQUIRE(granted > 0);
}

TEST_CASE("Concurrent acquire calls share one bucket and account every byte", "[bandwidth][concurrency]")
{
    BandwidthLimiter limiter(BandwidthLimiter::Config{64u * 1024u * 1024u, 4u * 1024u * 1024u});
    constexpr int threadCount = 8;
    constexpr int chunksPerThread = 50;
    constexpr std::uint64_t chunkBytes = 8192;

    std::vector<std::thread> threads;
    for (int thread = 0; thread < threadCount; ++thread)
    {
        threads.emplace_back([&] {
            for (int chunk = 0; chunk < chunksPerThread; ++chunk)
            {
                limiter.acquire(chunkBytes);
            }
        });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }

    REQUIRE(limiter.grantedBytes() ==
            static_cast<std::uint64_t>(threadCount) * chunksPerThread * chunkBytes);
}

TEST_CASE("Upload transfer is paced by the configured bandwidth cap", "[bandwidth][timing]")
{
    TextureUploadConfig config;
    config.maxBytesPerSecond = 16u * 1024u; // 16 KiB/s
    config.burstBytes = 16u * 1024u;       // one-second burst
    config.chunkBytes = 4096;               // 4 KiB chunks

    TextureUploadService service(config);
    service.registerScene("paced");

    // 32 KiB payload (128x64 RGBA): the first 16 KiB use the burst, the
    // remaining 16 KiB need roughly one second of refill at 16 KiB/s.
    const std::vector<std::uint8_t> payload = rgbaPattern(128, 64, 3);
    REQUIRE(payload.size() == 32u * 1024u);

    const Clock::time_point start = Clock::now();
    const UploadResult result =
        service.uploadPixels("paced", "big-texture", 128, 64, PixelFormat::RGBA8, payload);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();

    REQUIRE(result.accepted());
    REQUIRE(result.bytesTransferred == payload.size());
    REQUIRE(service.bandwidthLimiter().grantedBytes() == payload.size());
    REQUIRE(service.totalBytesTransferred() == payload.size());

    std::vector<std::uint8_t> readBack;
    REQUIRE(service.readPixels("paced", "big-texture", readBack));
    REQUIRE(readBack == payload);

    // The cap must actually slow the transfer: without pacing this is microseconds.
    INFO("paced upload elapsed " << elapsedMs << " ms for " << payload.size() << " bytes");
    CHECK(elapsedMs >= 800);
    CHECK(elapsedMs < 20'000);
}

TEST_CASE("Per-upload byte cap rejects oversized textures", "[bandwidth]")
{
    TextureUploadConfig config;
    config.maxUploadBytes = 16; // 4x4 RGBA needs 64 bytes

    TextureUploadService service(config);
    service.registerScene("capped");

    const std::vector<std::uint8_t> payload = rgbaPattern(4, 4, 5);
    const TextureDescriptor descriptor = makeDescriptor(4, 4, PixelFormat::RGBA8, payload);
    const std::uint64_t grantedBefore = service.bandwidthLimiter().grantedBytes();

    const UploadResult result = service.upload("capped", "too-big", descriptor, payload);
    CHECK_FALSE(result.accepted());
    CHECK(result.reason == RejectReason::UploadTooLarge);
    REQUIRE(service.sceneTextureCount("capped") == 0u);
    REQUIRE(service.bandwidthLimiter().grantedBytes() == grantedBefore);
}
