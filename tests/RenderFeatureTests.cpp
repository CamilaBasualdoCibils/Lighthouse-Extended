#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <gtest/gtest.h>

using namespace Lighthouse;

TEST(RenderFeatures, RejectsInvalidCameraBindings)
{
  Scene scene("Camera scene");
  Scene foreign("Other scene");
  Renderer renderer;
  renderer.SetSceneProvider(std::make_shared<BasicSceneProvider>(scene));
  auto& route = renderer.CreateGraphOutputView();
  auto entity = scene.CreateEntity("Camera");
  EXPECT_THROW(renderer.BindCamera(entity, UVec2(64), route), std::invalid_argument);
  entity.Add<CameraComponent>();
  EXPECT_THROW(renderer.BindCamera(entity, UVec2(0, 64), route), std::invalid_argument);
  EXPECT_NO_THROW(renderer.BindCamera(entity, UVec2(64), route));

  auto outsider = foreign.CreateEntity("Camera");
  outsider.Add<CameraComponent>();
  EXPECT_THROW(renderer.BindCamera(outsider, UVec2(64), route), std::invalid_argument);
  EXPECT_TRUE(renderer.RemoveView(route));
}
