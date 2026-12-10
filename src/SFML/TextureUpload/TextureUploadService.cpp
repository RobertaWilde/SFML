#include <SFML/TextureUpload/TextureUploadService.hpp>

#include <algorithm>
#include <utility>

namespace sf::TextureUpload
{

TextureUploadService::TextureUploadService(TextureUploadConfig config)
    : config_(std::move(config)),
      limiter_(BandwidthLimiter::Config{config_.maxBytesPerSecond, config_.burstBytes})
{
}

std::shared_ptr<SceneTextureStore> TextureUploadService::findStore(const SceneId& scene) const
{
    std::lock_guard<std::mutex> lock(scenesMutex_);
    const auto it = scenes_.find(scene);
    return (it == scenes_.end()) ? nullptr : it->second;
}

void TextureUploadService::registerScene(const SceneId& scene)
{
    std::lock_guard<std::mutex> lock(scenesMutex_);
    scenes_.try_emplace(scene, std::make_shared<SceneTextureStore>(scene));
}

bool TextureUploadService::hasScene(const SceneId& scene) const
{
    return findStore(scene) != nullptr;
}

std::vector<SceneId> TextureUploadService::scenes() const
{
    std::lock_guard<std::mutex> lock(scenesMutex_);
    std::vector<SceneId> result;
    result.reserve(scenes_.size());
    for (const auto& [id, store] : scenes_)
    {
        (void)store;
        result.push_back(id);
    }
    std::sort(result.begin(), result.end());
    return result;
}

bool TextureUploadService::dropScene(const SceneId& scene)
{
    std::lock_guard<std::mutex> lock(scenesMutex_);
    return scenes_.erase(scene) > 0;
}

UploadResult TextureUploadService::upload(const SceneId& scene,
                                          const std::string& name,
                                          const TextureDescriptor& descriptor,
                                          const std::vector<std::uint8_t>& payload)
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    if (store == nullptr)
    {
        return {UploadStatus::Rejected, RejectReason::UnknownScene, 0, 0};
    }

    // Control-plane validation first: a tampered or inconsistent description
    // never reaches the bandwidth governor or the store.
    const RejectReason invalid = validateUpload(descriptor, payload);
    if (invalid != RejectReason::None)
    {
        return {UploadStatus::Rejected, invalid, 0, 0};
    }

    if (static_cast<std::uint64_t>(payload.size()) > config_.maxUploadBytes)
    {
        return {UploadStatus::Rejected, RejectReason::UploadTooLarge, 0, 0};
    }

    // Fast fail on an existing name. The authoritative check is repeated inside
    // the store under its lock to close the concurrent same-name race.
    if (store->containsName(name))
    {
        return {UploadStatus::Rejected, RejectReason::NameConflict, 0, 0};
    }

    // Data-plane transfer: every chunk is charged through the shared governor,
    // so the aggregate upload rate stays within the configured upper bound.
    const std::uint64_t chunkSize = (config_.chunkBytes == 0)
                                        ? static_cast<std::uint64_t>(payload.size())
                                        : config_.chunkBytes;
    std::size_t offset = 0;
    while (offset < payload.size())
    {
        const std::size_t chunk = static_cast<std::size_t>(
            std::min<std::uint64_t>(chunkSize, static_cast<std::uint64_t>(payload.size() - offset)));
        limiter_.acquire(static_cast<std::uint64_t>(chunk));
        offset += chunk;
    }

    totalTransferred_.fetch_add(static_cast<std::uint64_t>(payload.size()), std::memory_order_relaxed);

    // Each upload gets a fresh process-unique id and its own pixel copy; no
    // shared scratch buffer or fixed slot is ever reused.
    const TextureId textureId = nextTextureId_.fetch_add(1, std::memory_order_relaxed);
    std::vector<std::uint8_t> ownedPixels = payload;
    const SceneTextureStore::InsertOutcome outcome =
        store->insert(name, textureId, descriptor, std::move(ownedPixels));

    if (outcome != SceneTextureStore::InsertOutcome::Inserted)
    {
        // A concurrent upload with the same name committed first. Nothing was
        // overwritten: the winner stays intact and this upload is rejected.
        return {UploadStatus::Rejected, RejectReason::NameConflict, textureId, payload.size()};
    }

    return {UploadStatus::Accepted, RejectReason::None, textureId, payload.size()};
}

UploadResult TextureUploadService::uploadPixels(const SceneId& scene,
                                                const std::string& name,
                                                std::uint32_t width,
                                                std::uint32_t height,
                                                PixelFormat format,
                                                const std::vector<std::uint8_t>& payload)
{
    const TextureDescriptor descriptor = makeDescriptor(width, height, format, payload);
    return upload(scene, name, descriptor, payload);
}

bool TextureUploadService::readPixels(const SceneId& scene,
                                     const std::string& name,
                                     std::vector<std::uint8_t>& out) const
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    return (store != nullptr) && store->copyPixelsByName(name, out);
}

bool TextureUploadService::readPixelsById(const SceneId& scene,
                                          TextureId id,
                                          std::vector<std::uint8_t>& out) const
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    return (store != nullptr) && store->copyPixelsById(id, out);
}

std::optional<TextureInfo> TextureUploadService::textureInfo(const SceneId& scene,
                                                             const std::string& name) const
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    return (store == nullptr) ? std::nullopt : store->infoByName(name);
}

std::vector<std::string> TextureUploadService::textureNames(const SceneId& scene) const
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    return (store == nullptr) ? std::vector<std::string>{} : store->names();
}

std::size_t TextureUploadService::sceneTextureCount(const SceneId& scene) const
{
    const std::shared_ptr<SceneTextureStore> store = findStore(scene);
    return (store == nullptr) ? 0u : store->size();
}

BandwidthLimiter& TextureUploadService::bandwidthLimiter() noexcept
{
    return limiter_;
}

const BandwidthLimiter& TextureUploadService::bandwidthLimiter() const noexcept
{
    return limiter_;
}

std::uint64_t TextureUploadService::totalBytesTransferred() const noexcept
{
    return totalTransferred_.load(std::memory_order_relaxed);
}

const TextureUploadConfig& TextureUploadService::config() const noexcept
{
    return config_;
}

} // namespace sf::TextureUpload
