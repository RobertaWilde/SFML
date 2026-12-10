#pragma once

#include <SFML/TextureUpload/TextureDescriptor.hpp>
#include <SFML/TextureUpload/TextureUploadTypes.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace sf::TextureUpload
{
////////////////////////////////////////////////////////////
/// \brief One stored texture: validated descriptor plus its own pixel copy.
////////////////////////////////////////////////////////////
struct StoredTexture
{
    TextureId id = 0;                          ///< Unique id within the process
    std::string name;                           ///< Logical name within the scene
    TextureDescriptor descriptor;               ///< Validated description
    std::vector<std::uint8_t> pixels;           ///< Private owned pixel buffer
};

////////////////////////////////////////////////////////////
/// \brief Private texture namespace of a single scene.
///
/// A store never shares its maps or pixel buffers with another scene. Every
/// access is guarded by its own mutex, so concurrent uploads and reads are
/// safe. Names are unique inside one store; the same name in two different
/// stores refers to two independent textures.
////////////////////////////////////////////////////////////
class SceneTextureStore
{
public:
    enum class InsertOutcome
    {
        Inserted,         ///< Texture committed
        NameAlreadyExists ///< A texture with the same name is already present
    };

    explicit SceneTextureStore(SceneId sceneId);

    /// Returns the scene identifier this store belongs to.
    [[nodiscard]] const SceneId& sceneId() const noexcept;

    /// Inserts a texture. The caller supplies a process-unique @p id.
    /// Ownership of @p pixels is moved into the stored texture.
    [[nodiscard]] InsertOutcome insert(const std::string& name,
                                      TextureId id,
                                      const TextureDescriptor& descriptor,
                                      std::vector<std::uint8_t> pixels);

    [[nodiscard]] bool containsName(const std::string& name) const;
    [[nodiscard]] bool containsId(TextureId id) const;

    /// Returns the id registered under @p name, or 0 when absent (ids start at 1).
    [[nodiscard]] TextureId idOf(const std::string& name) const;

    [[nodiscard]] std::optional<TextureInfo> infoByName(const std::string& name) const;
    [[nodiscard]] std::optional<TextureInfo> infoById(TextureId id) const;

    /// Copies the pixels of the named texture into @p out. Returns false when absent.
    [[nodiscard]] bool copyPixelsByName(const std::string& name, std::vector<std::uint8_t>& out) const;

    /// Copies the pixels of the texture with @p id into @p out. Returns false when absent.
    [[nodiscard]] bool copyPixelsById(TextureId id, std::vector<std::uint8_t>& out) const;

    /// Returns all logical names in unspecified order.
    [[nodiscard]] std::vector<std::string> names() const;

    /// Returns all texture ids in unspecified order.
    [[nodiscard]] std::vector<TextureId> ids() const;

    /// Number of textures currently stored in this scene.
    [[nodiscard]] std::size_t size() const;

    /// Removes the texture registered under @p name. Returns true when it existed.
    bool eraseName(const std::string& name);

    /// Removes every texture from the scene.
    void clear();

private:
    [[nodiscard]] const StoredTexture* findByNameLocked(const std::string& name) const;
    [[nodiscard]] const StoredTexture* findByIdLocked(TextureId id) const;

    SceneId sceneId_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, TextureId> nameToId_;
    std::unordered_map<TextureId, StoredTexture> textures_;
};

} // namespace sf::TextureUpload
