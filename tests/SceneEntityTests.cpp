#include <Lighthouse/Extended/World/Scene.hpp>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

struct ValueComponent {
    explicit ValueComponent(int value) : value(value) {}
    int value;
};

class MockComponent {
public:
    MOCK_METHOD(int, Invoke, ());
};

struct MockComponentHolder {
    explicit MockComponentHolder(std::shared_ptr<MockComponent> component)
        : component(std::move(component)) {}

    std::shared_ptr<MockComponent> component;
};

TEST(EntityTests, AddsComponentsAndReturnsStoredReference) {
    Lighthouse::Scene scene{"Main"};
    auto entity = scene.CreateEntity("Player");

    auto& component = entity.Add<ValueComponent>(42);

    EXPECT_EQ(component.value, 42);
    EXPECT_TRUE(entity.IsValid());
    EXPECT_EQ(entity.Name(), "Player");
}

TEST(EntityTests, SupportsGoogleMockComponents) {
    Lighthouse::Scene scene{"Main"};
    auto entity = scene.CreateEntity("Mocked");
    auto mock = std::make_shared<MockComponent>();
    auto& holder = entity.Add<MockComponentHolder>(mock);

    EXPECT_CALL(*holder.component, Invoke()).WillOnce(testing::Return(7));
    EXPECT_EQ(holder.component->Invoke(), 7);
}

TEST(SceneTests, CreatesEntitiesWithNames) {
    Lighthouse::Scene scene{"Main"};
    auto first = scene.CreateEntity("First");
    auto second = scene.CreateEntity("Second");

    EXPECT_EQ(scene.Name(), "Main");
    EXPECT_TRUE(first.IsValid());
    EXPECT_TRUE(second.IsValid());
    EXPECT_EQ(first.Name(), "First");
    EXPECT_EQ(second.Name(), "Second");
}

struct ImportLink {
    Lighthouse::EntityID target;
};
void RemapSceneImportReferences(ImportLink& component, const Lighthouse::SceneImportEntityMapping& mapping) {
    component.target = mapping.at(component.target);
}

struct ImportTag {};
struct ImportPayload {
    int number;
};

TEST(SceneTests, ImportsCustomComponentsAndRemapsTheirLinks) {
    Lighthouse::Scene source{"Source"};
    const auto target = source.CreateEntity("Target").ID();
    auto link = source.CreateEntity("Link");
    link.Add<ImportLink>(target);
    link.Add<ImportTag>();
    Lighthouse::RegisterSceneImportComponent<ImportPayload>();
    constexpr auto namedStorage = entt::hashed_string::value("import payload");
    source.Registry().storage<ImportPayload>(namedStorage).emplace(target, 18);

    Lighthouse::Scene destination{"Destination"};
    const auto parent = destination.CreateEntity("Anchor").ID();
    const auto result = destination.Import(source, {.parent = parent});
    ASSERT_EQ(result.rootEntities.size(), 2u);
    const auto newLink = result.entityMapping.at(link.ID());
    const auto newTarget = result.entityMapping.at(target);
    EXPECT_EQ(destination.Registry().get<ImportLink>(newLink).target, newTarget);
    EXPECT_TRUE(destination.Registry().all_of<ImportTag>(newLink));
    EXPECT_EQ(destination.Registry().storage<ImportPayload>(namedStorage).get(newTarget).number, 18);
    EXPECT_EQ(destination.Registry().get<Lighthouse::Transform>(newLink).GetParent(), parent);
    EXPECT_EQ(link.Get<ImportLink>().target, target);
    EXPECT_FALSE(link.Has<Lighthouse::Transform>());
}

TEST(SceneTests, RejectsInvalidImportAndRollsBackACopyFailure) {
    Lighthouse::Scene source{"Source"};
    auto entity = source.CreateEntity("Move-only");
    entity.Add<std::unique_ptr<int>>(std::make_unique<int>(7));

    Lighthouse::Scene destination{"Destination"};
    const auto anchor = destination.CreateEntity("Anchor").ID();
    EXPECT_THROW(destination.Import(source, {.parent = static_cast<Lighthouse::EntityID>(entt::null)}), std::invalid_argument);
    EXPECT_THROW(destination.Import(source), std::invalid_argument);
    EXPECT_EQ(destination.Registry().storage<Lighthouse::EntityID>().free_list(), 1u);
    EXPECT_EQ(destination.Registry().get<Lighthouse::EntityName>(anchor).value, "Anchor");
    EXPECT_EQ(*entity.Get<std::unique_ptr<int>>(), 7);

    auto alias = source;
    EXPECT_THROW(source.Import(alias), std::invalid_argument);
    EXPECT_EQ(source.Registry().storage<Lighthouse::EntityID>().free_list(), 1u);
}

} // namespace
