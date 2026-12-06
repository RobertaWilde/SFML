#include <SFML/System/ResourceManager.hpp>

#include <SFML/System/Time.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace
{
struct TestResource
{
    explicit TestResource(std::string id) : id(std::move(id))
    {
        ++aliveCount;
    }

    ~TestResource()
    {
        --aliveCount;
    }

    std::string       id;
    static inline int aliveCount = 0;
};

struct LoaderState
{
    std::unordered_set<std::string> failing;
    int                             calls = 0;
};

struct ReentrantResource
{
    ~ReentrantResource()
    {
        if (onDestroy)
            onDestroy();
    }

    static inline std::function<void()> onDestroy;
};

using Manager = sf::ResourceManager<TestResource>;

Manager makeManager(LoaderState& loaderState, sf::Time delay = sf::seconds(5))
{
    return Manager(
        [&loaderState](const std::string& id) -> std::unique_ptr<TestResource>
        {
            ++loaderState.calls;
            if (loaderState.failing.count(id))
                return nullptr;
            return std::make_unique<TestResource>(id);
        },
        delay);
}

using Referrer = Manager::Referrer;
using State    = Manager::State;

Referrer external(std::string id)
{
    return Referrer{Referrer::Kind::External, std::move(id)};
}
} // namespace

TEST_CASE("[System] sf::ResourceManager")
{
    using namespace std::chrono_literals;

    SECTION("Type traits")
    {
        STATIC_CHECK(!std::is_copy_constructible_v<Manager>);
        STATIC_CHECK(!std::is_copy_assignable_v<Manager>);
        STATIC_CHECK(std::is_move_constructible_v<sf::ResourceHandle<TestResource>>);
        STATIC_CHECK(std::is_move_assignable_v<sf::ResourceHandle<TestResource>>);
        STATIC_CHECK(!std::is_copy_constructible_v<sf::ResourceHandle<TestResource>>);
        STATIC_CHECK(!std::is_copy_assignable_v<sf::ResourceHandle<TestResource>>);
    }

    SECTION("Acquire and release")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState);

        CHECK(manager.size() == 0);
        CHECK(manager.unloadDelay() == sf::seconds(5));

        {
            auto handle = manager.acquire("hero.png");
            REQUIRE(handle);
            CHECK(handle->id == "hero.png");
            CHECK((*handle).id == "hero.png");
            CHECK(handle.get() != nullptr);
            CHECK(manager.size() == 1);
            CHECK(manager.contains("hero.png"));
            CHECK(manager.state("hero.png") == State::Active);
            CHECK(manager.referenceCount("hero.png") == 1);
            CHECK(loaderState.calls == 1);
            CHECK(TestResource::aliveCount == 1);

            // Acquiring again reuses the loaded resource
            auto handle2 = manager.acquireAs("hero.png", external("scene"));
            CHECK(handle2.get() == handle.get());
            CHECK(manager.referenceCount("hero.png") == 2);
            CHECK(loaderState.calls == 1);
        }

        // All handles released: pending unload, but not yet destroyed
        CHECK(manager.state("hero.png") == State::PendingUnload);
        CHECK(manager.referenceCount("hero.png") == 0);
        CHECK(TestResource::aliveCount == 1);
        CHECK(manager.collectAll() == 1);
        CHECK(manager.size() == 0);
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Deferred unload respects the unload delay")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::seconds(3600));

        auto handle = manager.acquire("hero.png");
        handle.reset();
        REQUIRE(manager.state("hero.png") == State::PendingUnload);

        // Not expired yet: the scan reclaims nothing
        CHECK(manager.collect() == 0);
        CHECK(manager.contains("hero.png"));
        CHECK(TestResource::aliveCount == 1);

        // Expired: the resource is reclaimed
        manager.setUnloadDelay(sf::Time::Zero);
        CHECK(manager.unloadDelay() == sf::Time::Zero);
        CHECK(manager.collect() == 1);
        CHECK(!manager.contains("hero.png"));
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Scene switch reclaims everything in one batch")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::seconds(3600));

        std::vector<sf::ResourceHandle<TestResource>> handles;
        for (int i = 0; i < 100; ++i)
            handles.push_back(manager.acquire("texture/" + std::to_string(i)));
        handles.clear();

        REQUIRE(manager.size() == 100);
        CHECK(manager.collectAll() == 100);
        CHECK(manager.size() == 0);
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Reclaim scan of 10'000 resources stays below 30 ms")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        std::vector<sf::ResourceHandle<TestResource>> handles;
        handles.reserve(10'000);
        for (int i = 0; i < 10'000; ++i)
            handles.push_back(manager.acquire("texture/" + std::to_string(i)));
        handles.clear();
        REQUIRE(manager.size() == 10'000);

        const auto start     = std::chrono::steady_clock::now();
        const auto reclaimed = manager.collect();
        const auto elapsed   = std::chrono::steady_clock::now() - start;

        CHECK(reclaimed == 10'000);
        CHECK(manager.size() == 0);
        CHECK(TestResource::aliveCount == 0);
        CHECK(elapsed < 30ms);
    }

    SECTION("Resource reused by the new scene is not unloaded")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        TestResource* resource = nullptr;
        {
            auto scene1 = manager.acquireAs("hero.png", external("scene1"));
            resource    = scene1.get();
        }
        REQUIRE(manager.state("hero.png") == State::PendingUnload);

        // The new scene requests the resource before the reclaim scan runs
        auto scene2 = manager.acquireAs("hero.png", external("scene2"));
        CHECK(manager.state("hero.png") == State::Active);
        CHECK(scene2.get() == resource); // reused, not reloaded
        CHECK(loaderState.calls == 1);

        CHECK(manager.collect() == 0);
        CHECK(TestResource::aliveCount == 1);

        scene2.reset();
        CHECK(manager.collect() == 1);
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Resource requested again while being unloaded")
    {
        // Re-entrant request: a resource destructor acquires another resource
        using ReentrantManager = sf::ResourceManager<ReentrantResource>;
        ReentrantManager reentrantManager(
            [](const std::string&) { return std::make_unique<ReentrantResource>(); },
            sf::Time::Zero);

        sf::ResourceHandle<ReentrantResource> kept;
        ReentrantResource::onDestroy = [&]
        { kept = reentrantManager.acquire("requested-during-unload"); };

        {
            auto handle = reentrantManager.acquire("doomed");
        }
        CHECK(reentrantManager.collect() == 1);

        // The re-requested resource was loaded during the unload and survives
        CHECK(reentrantManager.contains("requested-during-unload"));
        CHECK(reentrantManager.state("requested-during-unload") == ReentrantManager::State::Active);
        CHECK(kept);
        ReentrantResource::onDestroy = nullptr;
    }

    SECTION("Cyclic references are reclaimed as a group")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        // scene -> A <-> B (resources referencing each other)
        auto scene = manager.acquireAs("A", external("scene"));
        auto bForA = manager.acquireForResource("B", "A");
        auto aForB = manager.acquireForResource("A", "B");
        REQUIRE(manager.referenceCount("A") == 2);
        REQUIRE(manager.referenceCount("B") == 1);

        scene.reset();
        bForA.reset();
        aForB.reset();
        REQUIRE(manager.state("A") == State::PendingUnload);
        REQUIRE(manager.state("B") == State::PendingUnload);

        // The cycle does not block the reclaim
        CHECK(manager.collect() == 2);
        CHECK(manager.size() == 0);
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Self-referencing resource is reclaimed")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        auto scene = manager.acquireAs("A", external("scene"));
        auto self  = manager.acquireForResource("A", "A");
        scene.reset();
        self.reset();

        CHECK(manager.collect() == 1);
        CHECK(manager.size() == 0);
    }

    SECTION("Cycle with a live external reference is kept alive")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        auto scene = manager.acquireAs("A", external("scene"));
        auto bForA = manager.acquireForResource("B", "A");
        auto aForB = manager.acquireForResource("A", "B");

        // The scene still anchors the cycle: nothing is reclaimed
        CHECK(manager.collect() == 0);
        CHECK(manager.size() == 2);
        CHECK(TestResource::aliveCount == 2);

        // Releasing the scene removes the last external anchor
        scene.reset();
        CHECK(manager.collect() == 2);
        CHECK(manager.size() == 0);
        CHECK(TestResource::aliveCount == 0);
    }

    SECTION("Chain of resources anchored by a corrupt entry")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        // A <- B <- C: B and C are only referenced by corrupt/pending entries
        loaderState.failing.insert("A");
        CHECK(!manager.acquire("A"));
        REQUIRE(manager.state("A") == State::Corrupt);

        auto bForA = manager.acquireForResource("B", "A");
        auto cForB = manager.acquireForResource("C", "B");
        bForA.reset();
        cForB.reset();

        CHECK(manager.collect() == 3);
        CHECK(manager.size() == 0);
    }

    SECTION("Failed load yields an empty handle and a corrupt entry")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        loaderState.failing.insert("broken.png");
        auto handle = manager.acquire("broken.png");
        CHECK(!handle);
        CHECK(handle.get() == nullptr);
        CHECK(manager.state("broken.png") == State::Corrupt);

        // The corrupt entry is reclaimed by the scan
        CHECK(manager.collect() == 1);
        CHECK(!manager.contains("broken.png"));
    }

    SECTION("Acquire retries loading a corrupt resource")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        loaderState.failing.insert("flaky.png");
        CHECK(!manager.acquire("flaky.png"));
        REQUIRE(manager.state("flaky.png") == State::Corrupt);

        loaderState.failing.erase("flaky.png");
        auto handle = manager.acquire("flaky.png");
        CHECK(handle);
        CHECK(manager.state("flaky.png") == State::Active);
        CHECK(loaderState.calls == 2);
    }

    SECTION("markCorrupt invalidates the resource and reloads on demand")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState, sf::Time::Zero);

        auto handle = manager.acquire("hero.png");
        REQUIRE(handle);

        manager.markCorrupt("hero.png");
        CHECK(manager.state("hero.png") == State::Corrupt);
        CHECK(handle.get() == nullptr);
        CHECK(TestResource::aliveCount == 0);

        // Next acquire reloads the resource
        auto reloaded = manager.acquireAs("hero.png", external("scene"));
        CHECK(reloaded);
        CHECK(manager.state("hero.png") == State::Active);
        CHECK(TestResource::aliveCount == 1);
    }

    SECTION("Releasing an unknown referrer is reported and ignored")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState);

        auto handle = manager.acquire("hero.png");
        manager.release("hero.png", external("no-such-scene"));
        manager.release("no-such-resource", external("scene"));
        CHECK(manager.state("hero.png") == State::Active);
        CHECK(manager.referenceCount("hero.png") == 1);
    }

    SECTION("Handles are movable")
    {
        LoaderState loaderState;
        auto        manager = makeManager(loaderState);

        auto handle = manager.acquire("hero.png");
        auto moved  = std::move(handle);
        CHECK(!handle);
        CHECK(moved);
        CHECK(manager.referenceCount("hero.png") == 1);

        sf::ResourceHandle<TestResource> assigned;
        assigned = std::move(moved);
        CHECK(assigned);
        CHECK(manager.referenceCount("hero.png") == 1);

        assigned.reset();
        CHECK(manager.state("hero.png") == State::PendingUnload);
    }
}
