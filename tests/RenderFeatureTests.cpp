#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <gtest/gtest.h>

using namespace Lighthouse;

TEST(RenderFeatures, RejectsInvalidGraphExtent)
{
  EXPECT_THROW(GraphView(UVec2(0, 64)), std::invalid_argument);
  EXPECT_NO_THROW(GraphView(UVec2(64)));
}
