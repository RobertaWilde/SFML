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

////////////////////////////////////////////////////////////
// Headers
////////////////////////////////////////////////////////////
#include <SFML/System/Err.hpp>

#include <algorithm>
#include <ostream>
#include <utility>
#include <vector>


namespace sf
{
////////////////////////////////////////////////////////////
template <typename Resource>
ResourceManager<Resource>::ResourceManager(Loader loader, Time unloadDelay) :
m_loader(std::move(loader)),
m_unloadDelay(unloadDelay.asMicroseconds())
{
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource> ResourceManager<Resource>::acquire(const Id& id)
{
    return acquireAs(id, Referrer{Referrer::Kind::External, "#auto" + std::to_string(m_nextReferrerId++)});
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource> ResourceManager<Resource>::acquireAs(const Id& id, Referrer referrer)
{
    const auto [it, inserted] = m_entries.try_emplace(id);
    Entry& entry              = it->second;
    entry.lastUsed            = std::chrono::steady_clock::now();

    if (!inserted && entry.state == State::Loading)
    {
        // The loader re-entered acquire() for the same id: broken dependency
        sf::err() << "Failed to acquire resource '" << id << "': recursive load" << std::endl;
        return {};
    }

    if (!entry.resource)
    {
        // First load, or retry after the entry was marked corrupt
        entry.state    = State::Loading;
        entry.resource = m_loader(id);

        if (!entry.resource)
        {
            entry.state = State::Corrupt;
            sf::err() << "Failed to load resource '" << id << "'" << std::endl;
            return {};
        }
    }

    // Revive entries that were pending unload or corrupt
    entry.state = State::Active;
    entry.referrers.insert(referrer);

    return ResourceHandle<Resource>(*this, id, std::move(referrer));
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource> ResourceManager<Resource>::acquireForResource(const Id& id, const Id& ownerId)
{
    return acquireAs(id, Referrer{Referrer::Kind::Internal, ownerId});
}


////////////////////////////////////////////////////////////
template <typename Resource>
void ResourceManager<Resource>::release(const Id& id, const Referrer& referrer)
{
    const auto it = m_entries.find(id);
    if (it == m_entries.end())
    {
        sf::err() << "Failed to release resource '" << id << "': no such entry" << std::endl;
        return;
    }

    Entry& entry = it->second;
    if (entry.referrers.erase(referrer) == 0)
    {
        sf::err() << "Failed to release resource '" << id << "': no such referrer" << std::endl;
        return;
    }

    entry.lastUsed = std::chrono::steady_clock::now();

    // An entry without any external referrer is eligible for deferred
    // unloading, even if other resources still reference it. Whether such
    // internal references keep it alive is decided by the cycle detection
    // in collectImpl().
    if (entry.state == State::Active)
    {
        const auto hasExternalReferrer = std::any_of(entry.referrers.begin(),
                                                     entry.referrers.end(),
                                                     [](const Referrer& referrer)
                                                     { return referrer.kind == Referrer::Kind::External; });
        if (!hasExternalReferrer)
            entry.state = State::PendingUnload;
    }
}


////////////////////////////////////////////////////////////
template <typename Resource>
std::size_t ResourceManager<Resource>::collect()
{
    return collectImpl(false);
}


////////////////////////////////////////////////////////////
template <typename Resource>
std::size_t ResourceManager<Resource>::collectAll()
{
    return collectImpl(true);
}


////////////////////////////////////////////////////////////
template <typename Resource>
std::size_t ResourceManager<Resource>::collectImpl(bool force)
{
    const auto now = std::chrono::steady_clock::now();

    // Gather reclaim candidates: entries without any external referrer
    // whose last use is older than the unload delay. Entries only
    // referenced by other resources are candidates too; the cycle
    // detection below keeps the ones still reachable from a live entry.
    std::unordered_set<Id> candidates;
    for (const auto& [id, entry] : m_entries)
    {
        if (entry.state == State::Loading || entry.state == State::Unloading)
            continue;

        if (!force && (now - entry.lastUsed < m_unloadDelay))
            continue;

        const auto hasExternalReferrer = std::any_of(entry.referrers.begin(),
                                                     entry.referrers.end(),
                                                     [](const Referrer& referrer)
                                                     { return referrer.kind == Referrer::Kind::External; });
        if (!hasExternalReferrer)
            candidates.insert(id);
    }

    // Build reverse edges between candidates: referrer resource id -> referred entries.
    // This allows cycle detection to run in linear time.
    std::unordered_map<Id, std::vector<Id>> referredBy;
    for (const Id& id : candidates)
    {
        for (const Referrer& referrer : m_entries[id].referrers)
        {
            if (referrer.kind == Referrer::Kind::Internal && referrer.id != id && candidates.count(referrer.id))
                referredBy[referrer.id].push_back(id);
        }
    }

    // A candidate is blocked if it still has an external referrer, or a resource
    // referrer that is not itself a reclaim candidate. Blocked candidates
    // propagate to the entries that depend on them, so that only closed
    // groups of mutually referencing resources (cycles) remain.
    std::vector<Id> blocked;
    for (const Id& id : candidates)
    {
        const auto isBlocking = [&](const Referrer& referrer)
        {
            return referrer.kind == Referrer::Kind::External ||
                   (referrer.id != id && candidates.count(referrer.id) == 0);
        };
        const auto& referrers = m_entries[id].referrers;
        if (std::any_of(referrers.begin(), referrers.end(), isBlocking))
            blocked.push_back(id);
    }

    while (!blocked.empty())
    {
        const Id id = blocked.back();
        blocked.pop_back();

        if (candidates.erase(id) == 0)
            continue;

        const auto dependants = referredBy.find(id);
        if (dependants != referredBy.end())
        {
            for (const Id& dependant : dependants->second)
            {
                if (candidates.count(dependant))
                    blocked.push_back(dependant);
            }
        }
    }

    // Validate and reclaim the remaining candidates. The id list is a copy,
    // so re-entrant acquire() calls triggered by resource destructors are safe.
    const std::vector<Id> reclaimable(candidates.begin(), candidates.end());
    std::size_t           reclaimed = 0;

    for (const Id& id : reclaimable)
    {
        const auto it = m_entries.find(id);
        if (it == m_entries.end())
            continue;

        Entry& entry = it->second;

        // Pre-unload validation: the entry must still be in a reclaimable
        // state and must not have gained external referrers in the meantime
        const bool validState = entry.state != State::Loading && entry.state != State::Unloading;
        const auto hasExternalReferrer = std::any_of(entry.referrers.begin(),
                                                     entry.referrers.end(),
                                                     [](const Referrer& referrer)
                                                     { return referrer.kind == Referrer::Kind::External; });

        if (!validState || hasExternalReferrer)
        {
            sf::err() << "Skipping unload of resource '" << id << "': entry failed validation" << std::endl;
            continue;
        }

        entry.state = State::Unloading;

        // Erase the entry before destroying the resource, so that a
        // destructor re-requesting this resource triggers a fresh load
        std::unique_ptr<Resource> resource = std::move(entry.resource);
        m_entries.erase(it);
        resource.reset();

        ++reclaimed;
    }

    return reclaimed;
}


////////////////////////////////////////////////////////////
template <typename Resource>
void ResourceManager<Resource>::markCorrupt(const Id& id)
{
    const auto it = m_entries.find(id);
    if (it == m_entries.end())
        return;

    it->second.resource.reset();
    it->second.state    = State::Corrupt;
    it->second.lastUsed = std::chrono::steady_clock::now();
}


////////////////////////////////////////////////////////////
template <typename Resource>
std::size_t ResourceManager<Resource>::size() const
{
    return m_entries.size();
}


////////////////////////////////////////////////////////////
template <typename Resource>
bool ResourceManager<Resource>::contains(const Id& id) const
{
    return m_entries.find(id) != m_entries.end();
}


////////////////////////////////////////////////////////////
template <typename Resource>
auto ResourceManager<Resource>::state(const Id& id) const -> std::optional<State>
{
    const auto it = m_entries.find(id);
    if (it == m_entries.end())
        return std::nullopt;

    return it->second.state;
}


////////////////////////////////////////////////////////////
template <typename Resource>
std::size_t ResourceManager<Resource>::referenceCount(const Id& id) const
{
    const auto it = m_entries.find(id);
    if (it == m_entries.end())
        return 0;

    return it->second.referrers.size();
}


////////////////////////////////////////////////////////////
template <typename Resource>
void ResourceManager<Resource>::setUnloadDelay(Time delay)
{
    m_unloadDelay = std::chrono::microseconds(delay.asMicroseconds());
}


////////////////////////////////////////////////////////////
template <typename Resource>
Time ResourceManager<Resource>::unloadDelay() const
{
    return microseconds(m_unloadDelay.count());
}


////////////////////////////////////////////////////////////
template <typename Resource>
Resource* ResourceManager<Resource>::get(const Id& id)
{
    const auto it = m_entries.find(id);
    if (it == m_entries.end())
        return nullptr;

    const Entry& entry = it->second;
    if (entry.state != State::Active && entry.state != State::PendingUnload)
        return nullptr;

    return entry.resource.get();
}


////////////////////////////////////////////////////////////
// ResourceHandle
////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource>::ResourceHandle(ResourceManager<Resource>& manager, Id id, Referrer referrer) :
m_manager(&manager),
m_id(std::move(id)),
m_referrer(std::move(referrer))
{
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource>::~ResourceHandle()
{
    reset();
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource>::ResourceHandle(ResourceHandle&& other) noexcept :
m_manager(other.m_manager),
m_id(std::move(other.m_id)),
m_referrer(std::move(other.m_referrer))
{
    other.m_manager = nullptr;
}


////////////////////////////////////////////////////////////
template <typename Resource>
auto ResourceHandle<Resource>::operator=(ResourceHandle&& other) noexcept -> ResourceHandle&
{
    if (this != &other)
    {
        reset();
        m_manager       = other.m_manager;
        m_id            = std::move(other.m_id);
        m_referrer      = std::move(other.m_referrer);
        other.m_manager = nullptr;
    }

    return *this;
}


////////////////////////////////////////////////////////////
template <typename Resource>
void ResourceHandle<Resource>::reset()
{
    if (m_manager)
    {
        m_manager->release(m_id, m_referrer);
        m_manager = nullptr;
    }
}


////////////////////////////////////////////////////////////
template <typename Resource>
Resource* ResourceHandle<Resource>::get() const
{
    return m_manager ? m_manager->get(m_id) : nullptr;
}


////////////////////////////////////////////////////////////
template <typename Resource>
Resource& ResourceHandle<Resource>::operator*() const
{
    return *get();
}


////////////////////////////////////////////////////////////
template <typename Resource>
Resource* ResourceHandle<Resource>::operator->() const
{
    return get();
}


////////////////////////////////////////////////////////////
template <typename Resource>
ResourceHandle<Resource>::operator bool() const
{
    return get() != nullptr;
}

} // namespace sf
