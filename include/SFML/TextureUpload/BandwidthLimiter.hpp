#pragma once

#include <SFML/TextureUpload/TextureUploadTypes.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace sf::TextureUpload
{
////////////////////////////////////////////////////////////
/// \brief Token-bucket bandwidth governor shared by all uploads of a service.
///
/// The bucket refills at `bytesPerSecond` bytes per second and may accumulate
/// at most `burstBytes` bytes of credit. Upload chunks call `acquire` before
/// being transferred, so the aggregate upload throughput is capped even when
/// many threads upload concurrently. A rate of zero means unlimited.
///
/// `tryConsume` takes an explicit clock reading and never blocks, which lets
/// unit tests verify the pacing arithmetic deterministically; `acquire` uses
/// the steady clock and blocks until credit is available.
////////////////////////////////////////////////////////////
class BandwidthLimiter
{
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    struct Config
    {
        std::uint64_t bytesPerSecond = 0; ///< Sustained cap; 0 disables limiting
        std::uint64_t burstBytes = 0;     ///< Bucket capacity; 0 means one second of rate
    };

    explicit BandwidthLimiter(Config config);

    /// Non-blocking grant attempt evaluated at @p now. Returns true and debits
    /// the bucket when enough credit is available.
    [[nodiscard]] bool tryConsume(std::uint64_t bytes, TimePoint now);

    /// Blocks until @p bytes of credit have been granted, pacing the caller.
    /// Thread-safe: concurrent callers share the same bucket.
    void acquire(std::uint64_t bytes);

    /// Total number of bytes granted through this limiter (all threads).
    [[nodiscard]] std::uint64_t grantedBytes() const noexcept;

    /// Current available credit after refilling up to @p now.
    [[nodiscard]] std::uint64_t availableTokens(TimePoint now);

    /// Effective configuration (burst is resolved to a concrete value).
    [[nodiscard]] const Config& config() const noexcept;

private:
    void refillLocked(TimePoint now);

    Config config_;
    bool unlimited_ = false;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::uint64_t tokens_ = 0;
    TimePoint lastRefill_{};
    std::atomic<std::uint64_t> granted_{0};
};

} // namespace sf::TextureUpload
