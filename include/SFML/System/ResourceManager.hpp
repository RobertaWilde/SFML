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
#include <SFML/System/Export.hpp>

#include <SFML/System/Time.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>


namespace sf
{
template <typename Resource>
class ResourceHandle;

////////////////////////////////////////////////////////////
/// \brief Reference-counted resource cache with deferred unloading
///
/// `sf::ResourceManager` owns a set of heavy resources (textures,
/// sounds, shaders, ...) identified by a unique id. Resources are
/// handed out through RAII handles (`sf::ResourceHandle`); each
/// handle registers a referrer on the resource entry.
///
/// Every entry is stored in a table holding:
///   - the resource itself
///   - the set of referrers currently using it
///   - the last time it was used
///   - its state (Loading, Active, PendingUnload, Unloading, Corrupt)
///
/// When the last external referrer is released the resource is not
/// destroyed immediately. It is marked `PendingUnload` and only
/// reclaimed by `collect()` once it has been unused for longer than
/// the configured unload delay, or by `collectAll()` which performs a
/// batch reclaim, typically on a scene switch. Before any entry is
/// unloaded its referrer set and state are validated.
///
/// Resources may reference other resources (see `acquireForResource`).
/// Cycles of resources that only reference each other are detected
/// during the reclaim scan and reclaimed as a group.
///
/// This class is not thread-safe. All functions must be called from
/// the same thread.
///
////////////////////////////////////////////////////////////
template <typename Resource>
class ResourceManager
{
public:
    ////////////////////////////////////////////////////////////
    /// \brief Unique identifier of a managed resource
    ///
    ////////////////////////////////////////////////////////////
    using Id = std::string;

    ////////////////////////////////////////////////////////////
    /// \brief Function loading a resource from its id
    ///
    /// Must return a null pointer when the resource cannot be
    /// loaded; the entry is then marked as corrupt.
    ///
    ////////////////////////////////////////////////////////////
    using Loader = std::function<std::unique_ptr<Resource>(const Id& id)>;

    ////////////////////////////////////////////////////////////
    /// \brief Lifecycle state of a resource entry
    ///
    ////////////////////////////////////////////////////////////
    enum class State
    {
        Loading,       //!< The resource is being loaded
        Active,        //!< The resource is loaded and referenced
        PendingUnload, //!< The resource is unreferenced, waiting for deferred reclaim
        Unloading,     //!< The resource is being reclaimed
        Corrupt        //!< The resource failed to load or was invalidated
    };

    ////////////////////////////////////////////////////////////
    /// \brief Identifies one user of a resource
    ///
    /// External referrers (scenes, systems, ...) keep a resource
    /// alive unconditionally. Resource referrers model a resource
    /// referencing another one; they allow the manager to detect
    /// reference cycles and reclaim them as a group.
    ///
    ////////////////////////////////////////////////////////////
    struct Referrer
    {
        ////////////////////////////////////////////////////////////
        /// \brief Kind of referrer
        ///
        ////////////////////////////////////////////////////////////
        enum class Kind
        {
            External, //!< A referrer outside of the manager (scene, system, ...)
            Internal  //!< Another managed resource
        };

        Kind        kind = Kind::External; //!< Kind of referrer
        std::string id;                    //!< Referrer identifier (scene name, resource id, ...)

        ////////////////////////////////////////////////////////////
        /// \brief Equality comparison
        ///
        ////////////////////////////////////////////////////////////
        friend bool operator==(const Referrer& lhs, const Referrer& rhs)
        {
            return lhs.kind == rhs.kind && lhs.id == rhs.id;
        }
    };

    ////////////////////////////////////////////////////////////
    /// \brief Construct the manager with a loader and an unload delay
    ///
    /// \param loader      Function used to load resources on demand
    /// \param unloadDelay How long an unreferenced resource is kept
    ///                    before `collect()` reclaims it
    ///
    ////////////////////////////////////////////////////////////
    explicit ResourceManager(Loader loader, Time unloadDelay = seconds(5));

    ////////////////////////////////////////////////////////////
    // Managers are neither copyable nor movable: handles and
    // referrers point back at the manager instance.
    ////////////////////////////////////////////////////////////
    ResourceManager(const ResourceManager&) = delete;
    ResourceManager(ResourceManager&&) = delete;
    ResourceManager& operator=(const ResourceManager&) = delete;
    ResourceManager& operator=(ResourceManager&&) = delete;

    ////////////////////////////////////////////////////////////
    /// \brief Acquire a resource, generating a unique external referrer
    ///
    /// Loads the resource on first use. If the resource was pending
    /// unload, it is revived instead of being reloaded. If the
    /// previous load failed, loading is retried.
    ///
    /// \param id Identifier of the resource
    ///
    /// \return RAII handle keeping the resource alive, or an empty
    ///         handle if the resource could not be loaded
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] ResourceHandle<Resource> acquire(const Id& id);

    ////////////////////////////////////////////////////////////
    /// \brief Acquire a resource on behalf of an explicit referrer
    ///
    /// \param id       Identifier of the resource
    /// \param referrer Referrer to register on the resource
    ///
    /// \return RAII handle keeping the resource alive, or an empty
    ///         handle if the resource could not be loaded
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] ResourceHandle<Resource> acquireAs(const Id& id, Referrer referrer);

    ////////////////////////////////////////////////////////////
    /// \brief Acquire a resource on behalf of another managed resource
    ///
    /// Registers a resource-to-resource reference, which takes part
    /// in cycle detection during the reclaim scan.
    ///
    /// \param id       Identifier of the resource
    /// \param ownerId  Identifier of the managed resource using it
    ///
    /// \return RAII handle keeping the resource alive, or an empty
    ///         handle if the resource could not be loaded
    ///
    ////////////////////////////////////////////////////////////
    [[nodiscard]] ResourceHandle<Resource> acquireForResource(const Id& id, const Id& ownerId);

    ////////////////////////////////////////////////////////////
    /// \brief Release a referrer previously registered on a resource
    ///
    /// When the last external referrer is released the entry switches
    /// to `PendingUnload`; the resource itself is destroyed later by
    /// `collect()` or `collectAll()`. Internal resource referrers do
    /// not keep the entry active on their own, which allows reference
    /// cycles to be reclaimed.
    ///
    /// \param id       Identifier of the resource
    /// \param referrer Referrer to remove
    ///
    ////////////////////////////////////////////////////////////
    void release(const Id& id, const Referrer& referrer);

    ////////////////////////////////////////////////////////////
    /// \brief Reclaim resources unused for longer than the unload delay
    ///
    /// Scans the table and unloads every entry without external
    /// referrers whose last use is older than the unload delay.
    /// Entries are validated before being unloaded; cycles of
    /// resources that only reference each other are reclaimed as a
    /// group, while entries still reachable from a live resource are
    /// kept.
    ///
    /// The scan is linear in the number of entries.
    ///
    /// \return Number of reclaimed entries
    ///
    ////////////////////////////////////////////////////////////
    std::size_t collect();

    ////////////////////////////////////////////////////////////
    /// \brief Reclaim all unreferenced resources immediately
    ///
    /// Batch reclaim ignoring the unload delay, typically called on
    /// a scene switch. Validation and cycle detection behave exactly
    /// like in `collect()`.
    ///
    /// \return Number of reclaimed entries
    ///
    ////////////////////////////////////////////////////////////
    std::size_t collectAll();

    ////////////////////////////////////////////////////////////
    /// \brief Mark a resource as corrupt
    ///
    /// Destroys the underlying resource immediately and marks the
    /// entry as corrupt. Existing handles observe a null resource.
    /// The next `acquire()` reloads the resource. Corrupt entries
    /// without referrers are reclaimed by `collect()`/`collectAll()`.
    ///
    /// \param id Identifier of the resource
    ///
    ////////////////////////////////////////////////////////////
    void markCorrupt(const Id& id);

    ////////////////////////////////////////////////////////////
    /// \brief Get the number of entries in the table
    ///
    /// \return Number of managed entries, in any state
    ///
    ////////////////////////////////////////////////////////////
    std::size_t size() const;

    ////////////////////////////////////////////////////////////
    /// \brief Check whether an entry exists for a given id
    ///
    /// \param id Identifier of the resource
    ///
    /// \return True if an entry exists, in any state
    ///
    ////////////////////////////////////////////////////////////
    bool contains(const Id& id) const;

    ////////////////////////////////////////////////////////////
    /// \brief Get the state of an entry
    ///
    /// \param id Identifier of the resource
    ///
    /// \return State of the entry, or `std::nullopt` if it doesn't exist
    ///
    ////////////////////////////////////////////////////////////
    std::optional<State> state(const Id& id) const;

    ////////////////////////////////////////////////////////////
    /// \brief Get the number of referrers of an entry
    ///
    /// \param id Identifier of the resource
    ///
    /// \return Number of registered referrers, or 0 if the entry
    ///         doesn't exist
    ///
    ////////////////////////////////////////////////////////////
    std::size_t referenceCount(const Id& id) const;

    ////////////////////////////////////////////////////////////
    /// \brief Set the unload delay used by `collect()`
    ///
    /// \param delay New unload delay
    ///
    ////////////////////////////////////////////////////////////
    void setUnloadDelay(Time delay);

    ////////////////////////////////////////////////////////////
    /// \brief Get the unload delay used by `collect()`
    ///
    /// \return Current unload delay
    ///
    ////////////////////////////////////////////////////////////
    Time unloadDelay() const;

private:
    friend class ResourceHandle<Resource>;

    ////////////////////////////////////////////////////////////
    /// \brief Hash functor for referrers
    ///
    ////////////////////////////////////////////////////////////
    struct ReferrerHash
    {
        std::size_t operator()(const Referrer& referrer) const
        {
            const std::size_t idHash   = std::hash<std::string>{}(referrer.id);
            const std::size_t kindHash = std::hash<int>{}(static_cast<int>(referrer.kind));
            return idHash ^ (kindHash + 0x9e3779b9 + (idHash << 6) + (idHash >> 2));
        }
    };

    ////////////////////////////////////////////////////////////
    /// \brief Resource table entry: resource, referrer set, last use
    /// time and state
    ///
    ////////////////////////////////////////////////////////////
    struct Entry
    {
        std::unique_ptr<Resource>                        resource;
        std::unordered_set<Referrer, ReferrerHash>       referrers;
        std::chrono::steady_clock::time_point            lastUsed;
        State                                            state = State::Loading;
    };

    ////////////////////////////////////////////////////////////
    /// \brief Get the raw pointer to a resource, if usable
    ///
    ////////////////////////////////////////////////////////////
    Resource* get(const Id& id);

    ////////////////////////////////////////////////////////////
    /// \brief Shared implementation of `collect()`/`collectAll()`
    ///
    ////////////////////////////////////////////////////////////
    std::size_t collectImpl(bool force);

    ////////////////////////////////////////////////////////////
    // Member data
    ////////////////////////////////////////////////////////////
    Loader                        m_loader;        //!< Function loading resources on demand
    std::chrono::microseconds     m_unloadDelay;   //!< Delay before unreferenced resources are reclaimed
    std::unordered_map<Id, Entry> m_entries;       //!< Resource table: id -> (resource, referrers, last use, state)
    std::uint64_t                 m_nextReferrerId = 0; //!< Counter for generated external referrers
};

////////////////////////////////////////////////////////////
/// \brief RAII handle keeping a managed resource alive
///
/// A handle registers a referrer on the resource entry and removes
/// it on destruction. Handles are move-only. The pointed resource
/// stays valid as long as the handle (or any other referrer) is
/// alive, unless the resource is marked corrupt.
///
////////////////////////////////////////////////////////////
template <typename Resource>
class ResourceHandle
{
public:
    ////////////////////////////////////////////////////////////
    /// \brief Construct an empty handle
    ///
    ////////////////////////////////////////////////////////////
    ResourceHandle() = default;

    ////////////////////////////////////////////////////////////
    /// \brief Destructor: releases the reference on the resource
    ///
    ////////////////////////////////////////////////////////////
    ~ResourceHandle();

    ////////////////////////////////////////////////////////////
    /// \brief Move constructor
    ///
    ////////////////////////////////////////////////////////////
    ResourceHandle(ResourceHandle&& other) noexcept;

    ////////////////////////////////////////////////////////////
    /// \brief Move assignment operator
    ///
    ////////////////////////////////////////////////////////////
    ResourceHandle& operator=(ResourceHandle&& other) noexcept;

    ////////////////////////////////////////////////////////////
    // Handles are move-only
    ////////////////////////////////////////////////////////////
    ResourceHandle(const ResourceHandle&) = delete;
    ResourceHandle& operator=(const ResourceHandle&) = delete;

    ////////////////////////////////////////////////////////////
    /// \brief Release the reference, if any
    ///
    ////////////////////////////////////////////////////////////
    void reset();

    ////////////////////////////////////////////////////////////
    /// \brief Get the managed resource
    ///
    /// \return Pointer to the resource, or null if the handle is
    ///         empty or the resource is corrupt
    ///
    ////////////////////////////////////////////////////////////
    Resource* get() const;

    ////////////////////////////////////////////////////////////
    /// \brief Dereference the handle
    ///
    ////////////////////////////////////////////////////////////
    Resource& operator*() const;

    ////////////////////////////////////////////////////////////
    /// \brief Access a member of the managed resource
    ///
    ////////////////////////////////////////////////////////////
    Resource* operator->() const;

    ////////////////////////////////////////////////////////////
    /// \brief Check whether the handle points to a usable resource
    ///
    ////////////////////////////////////////////////////////////
    explicit operator bool() const;

private:
    friend class ResourceManager<Resource>;

    using Referrer = typename ResourceManager<Resource>::Referrer;
    using Id       = typename ResourceManager<Resource>::Id;

    ////////////////////////////////////////////////////////////
    /// \brief Construct a handle from a manager, resource id and referrer
    ///
    ////////////////////////////////////////////////////////////
    ResourceHandle(ResourceManager<Resource>& manager, Id id, Referrer referrer);

    ////////////////////////////////////////////////////////////
    // Member data
    ////////////////////////////////////////////////////////////
    ResourceManager<Resource>* m_manager = nullptr; //!< Owning manager
    Id                         m_id;                //!< Identifier of the referenced resource
    Referrer                   m_referrer;          //!< Referrer registered on the entry
};

} // namespace sf

#include <SFML/System/ResourceManager.inl>
