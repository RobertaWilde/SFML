#pragma once

#include <SFML/TextureUpload/BandwidthLimiter.hpp>
#include <SFML/TextureUpload/SceneTextureStore.hpp>
#include <SFML/TextureUpload/TextureDescriptor.hpp>
#include <SFML/TextureUpload/TextureUploadTypes.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace sf::TextureUpload
{
////////////////////////////////////////////////////////////
/// \brief Configuration of the texture upload service.
////////////////////////////////////////////////////////////
struct TextureUploadConfig
{
    /// Aggregate sustained upload bandwidth cap in bytes per second.
    /// 0 means unlimited. Shared by every scene and every uploading thread.
    std::uint64_t maxBytesPerSecond = 0;

    /// Token-bucket burst capacity in bytes. 0 resolves to one second of rate.
    std::uint64_t burstBytes = 0;

    /// Payload chunk size handed to the bandwidth governor.
    std::uint64_t chunkBytes = 64u * 1024u;

    /// Hard cap on a single texture payload; larger uploads are rejected.
    std::uint64_t maxUploadBytes = 256u * 1024u * 1024u;
};

////////////////////////////////////////////////////////////
/// \brief Scene-isolated, thread-safe texture upload service.
///
/// Invariants enforced by this class:
/// - Scenes are separate `SceneTextureStore` namespaces. A texture uploaded to
///   scene A can never be resolved through scene B, and same names in two
///   scenes are independent entries.
/// - Every accepted upload gets a process-unique id and a private pixel copy;
///   concurrent uploads use disjoint buffers and map entries, so they cannot
///   overwrite each other. Same-name races are resolved by a single winner and
///   a clean `NameConflict` rejection for the losers.
/// - A descriptor is fully validated (magic, version, format, dimensions,
///   size agreement and CRC-32) before anything is stored; tampered
///   descriptions are rejected.
/// - All payload bytes pass through one `BandwidthLimiter` in chunks, giving
///   the whole service an upper bound on upload bandwidth.
////////////////////////////////////////////////////////////
class TextureUploadService
{
public:
    explicit TextureUploadService(TextureUploadConfig config = {});

    /// Registers a scene namespace. Idempotent: registering an existing scene
    /// changes nothing.
    void registerScene(const SceneId& scene);

    /// Returns whether @p scene has been registered.
    [[nodiscard]] bool hasScene(const SceneId& scene) const;

    /// Returns all registered scene ids in sorted order.
    [[nodiscard]] std::vector<SceneId> scenes() const;

    /// Drops a scene and all of its textures. Returns true when it existed.
    bool dropScene(const SceneId& scene);

    ////////////////////////////////////////////////////////////
    /// \brief Validates and uploads a described texture into a scene.
    ///
    /// @p name is the texture's logical name inside the scene. The same name
    /// can be used independently in different scenes.
    ////////////////////////////////////////////////////////////
    UploadResult upload(const SceneId& scene,
                        const std::string& name,
                        const TextureDescriptor& descriptor,
                        const std::vector<std::uint8_t>& payload);

    /// Builds a descriptor from raw pixels and uploads them. The payload size
    /// must equal width * height * bytesPerPixel(format).
    UploadResult uploadPixels(const SceneId& scene,
                              const std::string& name,
                              std::uint32_t width,
                              std::uint32_t height,
                              PixelFormat format,
                              const std::vector<std::uint8_t>& payload);

    /// Copies the pixels of the named texture in @p scene into @p out.
    /// Returns false when the scene or name does not exist.
    [[nodiscard]] bool readPixels(const SceneId& scene,
                                 const std::string& name,
                                 std::vector<std::uint8_t>& out) const;

    /// Copies the pixels of texture @p id in @p scene into @p out.
    /// Returns false when the scene or id does not exist (including an id
    /// that belongs to a different scene).
    [[nodiscard]] bool readPixelsById(const SceneId& scene,
                                      TextureId id,
                                      std::vector<std::uint8_t>& out) const;

    /// Returns the metadata of a named texture in @p scene, or std::nullopt.
    [[nodiscard]] std::optional<TextureInfo> textureInfo(const SceneId& scene,
                                                          const std::string& name) const;

    /// Returns the names stored in @p scene (empty for unknown scenes).
    [[nodiscard]] std::vector<std::string> textureNames(const SceneId& scene) const;

    /// Returns the number of textures in @p scene (0 for unknown scenes).
    [[nodiscard]] std::size_t sceneTextureCount(const SceneId& scene) const;

    /// The shared bandwidth governor (used by tests to inspect accounting).
    [[nodiscard]] BandwidthLimiter& bandwidthLimiter() noexcept;
    [[nodiscard]] const BandwidthLimiter& bandwidthLimiter() const noexcept;

    /// Total payload bytes granted through the governor across all uploads.
    [[nodiscard]] std::uint64_t totalBytesTransferred() const noexcept;

    /// The effective configuration.
    [[nodiscard]] const TextureUploadConfig& config() const noexcept;

private:
    [[nodiscard]] std::shared_ptr<SceneTextureStore> findStore(const SceneId& scene) const;

    TextureUploadConfig config_;
    BandwidthLimiter limiter_;

    mutable std::mutex scenesMutex_;
    std::unordered_map<SceneId, std::shared_ptr<SceneTextureStore>> scenes_;

    std::atomic<TextureId> nextTextureId_{1};
    std::atomic<std::uint64_t> totalTransferred_{0};
};

} // namespace sf::TextureUpload
