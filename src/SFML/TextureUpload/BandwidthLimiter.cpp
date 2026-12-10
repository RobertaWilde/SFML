#include <SFML/TextureUpload/BandwidthLimiter.hpp>

#include <algorithm>

namespace sf::TextureUpload
{

BandwidthLimiter::BandwidthLimiter(Config config) : config_(config)
{
    unlimited_ = (config_.bytesPerSecond == 0);
    if ((config_.burstBytes == 0) && !unlimited_)
    {
        // Allow a one-second burst, the conventional token-bucket capacity.
        config_.burstBytes = config_.bytesPerSecond;
    }
    tokens_ = config_.burstBytes;
    lastRefill_ = Clock::now();
}

void BandwidthLimiter::refillLocked(TimePoint now)
{
    if (unlimited_)
    {
        return;
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - lastRefill_);
    const std::int64_t elapsedNanoseconds = elapsed.count();
    if (elapsedNanoseconds <= 0)
    {
        return;
    }

    // Use 128-bit intermediate arithmetic so large rates/time spans cannot overflow.
    const __uint128_t refilled =
        static_cast<__uint128_t>(static_cast<std::uint64_t>(elapsedNanoseconds)) *
        static_cast<__uint128_t>(config_.bytesPerSecond) / 1'000'000'000ULL;
    if (refilled == 0)
    {
        return;
    }

    const std::uint64_t addBytes = static_cast<std::uint64_t>(refilled);
    if ((tokens_ >= config_.burstBytes) || (addBytes > (config_.burstBytes - tokens_)))
    {
        tokens_ = config_.burstBytes;
    }
    else
    {
        tokens_ += addBytes;
    }
    lastRefill_ = now;
}

bool BandwidthLimiter::tryConsume(std::uint64_t bytes, TimePoint now)
{
    if (bytes == 0)
    {
        return true;
    }
    if (unlimited_)
    {
        granted_.fetch_add(bytes, std::memory_order_relaxed);
        return true;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    refillLocked(now);
    if (tokens_ < bytes)
    {
        return false;
    }

    tokens_ -= bytes;
    granted_.fetch_add(bytes, std::memory_order_relaxed);
    return true;
}

void BandwidthLimiter::acquire(std::uint64_t bytes)
{
    if (bytes == 0)
    {
        return;
    }
    if (unlimited_)
    {
        granted_.fetch_add(bytes, std::memory_order_relaxed);
        return;
    }

    std::uint64_t remaining = bytes;
    while (remaining > 0)
    {
        // Never request more than the bucket capacity in one grant; this keeps
        // transfers larger than a burst completable.
        const std::uint64_t grant = std::min(remaining, config_.burstBytes);

        std::unique_lock<std::mutex> lock(mutex_);
        refillLocked(Clock::now());
        if (tokens_ >= grant)
        {
            tokens_ -= grant;
            remaining -= grant;
            granted_.fetch_add(grant, std::memory_order_relaxed);
            continue;
        }

        const std::uint64_t deficit = grant - tokens_;
        const __uint128_t waitNanoseconds =
            static_cast<__uint128_t>(deficit) * 1'000'000'000ULL / config_.bytesPerSecond;
        std::uint64_t waitNs = static_cast<std::uint64_t>(waitNanoseconds);
        if (waitNs == 0)
        {
            waitNs = 1;
        }
        cv_.wait_for(lock, std::chrono::nanoseconds(waitNs));
    }
}

std::uint64_t BandwidthLimiter::grantedBytes() const noexcept
{
    return granted_.load(std::memory_order_relaxed);
}

std::uint64_t BandwidthLimiter::availableTokens(TimePoint now)
{
    std::lock_guard<std::mutex> lock(mutex_);
    refillLocked(now);
    return tokens_;
}

const BandwidthLimiter::Config& BandwidthLimiter::config() const noexcept
{
    return config_;
}

} // namespace sf::TextureUpload
