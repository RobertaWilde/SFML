#include <SFML/TextureUpload/SceneTextureStore.hpp>

#include <utility>

namespace sf::TextureUpload
{

SceneTextureStore::SceneTextureStore(SceneId sceneId) : sceneId_(std::move(sceneId))
{
}

const SceneId& SceneTextureStore::sceneId() const noexcept
{
    return sceneId_;
}

SceneTextureStore::InsertOutcome SceneTextureStore::insert(const std::string& name,
                                                            TextureId id,
                                                            const TextureDescriptor& descriptor,
                                                            std::vector<std::uint8_t> pixels)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (nameToId_.find(name) != nameToId_.end())
    {
        return InsertOutcome::NameAlreadyExists;
    }

    StoredTexture texture;
    texture.id = id;
    texture.name = name;
    texture.descriptor = descriptor;
    texture.pixels = std::move(pixels);

    textures_.emplace(id, std::move(texture));
    nameToId_.emplace(name, id);
    return InsertOutcome::Inserted;
}

bool SceneTextureStore::containsName(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return nameToId_.find(name) != nameToId_.end();
}

bool SceneTextureStore::containsId(TextureId id) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return textures_.find(id) != textures_.end();
}

TextureId SceneTextureStore::idOf(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = nameToId_.find(name);
    return (it == nameToId_.end()) ? 0 : it->second;
}

const StoredTexture* SceneTextureStore::findByNameLocked(const std::string& name) const
{
    const auto nameIt = nameToId_.find(name);
    if (nameIt == nameToId_.end())
    {
        return nullptr;
    }
    return findByIdLocked(nameIt->second);
}

const StoredTexture* SceneTextureStore::findByIdLocked(TextureId id) const
{
    const auto it = textures_.find(id);
    return (it == textures_.end()) ? nullptr : &it->second;
}

std::optional<TextureInfo> SceneTextureStore::infoByName(const std::string& name) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const StoredTexture* texture = findByNameLocked(name);
    if (texture == nullptr)
    {
        return std::nullopt;
    }

    TextureInfo info;
    info.id = texture->id;
    info.name = texture->name;
    info.width = texture->descriptor.width;
    info.height = texture->descriptor.height;
    info.format = texture->descriptor.format;
    info.payloadBytes = texture->descriptor.payloadBytes;
    info.checksum = texture->descriptor.checksum;
    return info;
}

std::optional<TextureInfo> SceneTextureStore::infoById(TextureId id) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const StoredTexture* texture = findByIdLocked(id);
    if (texture == nullptr)
    {
        return std::nullopt;
    }

    TextureInfo info;
    info.id = texture->id;
    info.name = texture->name;
    info.width = texture->descriptor.width;
    info.height = texture->descriptor.height;
    info.format = texture->descriptor.format;
    info.payloadBytes = texture->descriptor.payloadBytes;
    info.checksum = texture->descriptor.checksum;
    return info;
}

bool SceneTextureStore::copyPixelsByName(const std::string& name, std::vector<std::uint8_t>& out) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const StoredTexture* texture = findByNameLocked(name);
    if (texture == nullptr)
    {
        return false;
    }
    out = texture->pixels;
    return true;
}

bool SceneTextureStore::copyPixelsById(TextureId id, std::vector<std::uint8_t>& out) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const StoredTexture* texture = findByIdLocked(id);
    if (texture == nullptr)
    {
        return false;
    }
    out = texture->pixels;
    return true;
}

std::vector<std::string> SceneTextureStore::names() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> result;
    result.reserve(nameToId_.size());
    for (const auto& [name, id] : nameToId_)
    {
        (void)id;
        result.push_back(name);
    }
    return result;
}

std::vector<TextureId> SceneTextureStore::ids() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TextureId> result;
    result.reserve(textures_.size());
    for (const auto& [id, texture] : textures_)
    {
        (void)texture;
        result.push_back(id);
    }
    return result;
}

std::size_t SceneTextureStore::size() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return textures_.size();
}

bool SceneTextureStore::eraseName(const std::string& name)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const auto nameIt = nameToId_.find(name);
    if (nameIt == nameToId_.end())
    {
        return false;
    }
    textures_.erase(nameIt->second);
    nameToId_.erase(nameIt);
    return true;
}

void SceneTextureStore::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    nameToId_.clear();
    textures_.clear();
}

} // namespace sf::TextureUpload
