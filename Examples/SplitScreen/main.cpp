#include "SplitScreenTechnique.hpp"
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Deferred/DeferredRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>

namespace
{
using namespace Lighthouse;

class SplitScreenExample final : public IApplicationExtended
{
  void OnStartExtended() override
  {
    const auto window = GetRenderer().CreateWindowView({.title = "Deferred and Forward", .width = 960, .height = 540});
    const auto left = GetRenderer().CreateGraphView({480, 540});
    const auto right = GetRenderer().CreateGraphView({480, 540});
    Scene scene("Split screen");
    auto materials = std::make_shared<Extended::Materials::MaterialSystem>();
    materials->RegisterBuiltins();
    Mesh3D mesh;
    mesh.vertices = {{{-1, -.8f, 0}, {0, 0, 1}, {0, 0}},
                     {{1, -.8f, 0}, {0, 0, 1}, {1, 0}},
                     {{0, 1, 0}, {0, 0, 1}, {.5f, 1}}};
    auto object = scene.CreateEntity("Lambert triangle");
    object.Add<Transform>();
    object.Add<MeshRender>(ModelResource::FromData(std::move(mesh)),
        materials->CreateMaterialInstance("lighthouse.lambert", {{"Color", Vec3(.12f, .55f, .9f)}}));
    auto light = scene.CreateEntity("Key light");
    light.Add<Transform>().SetRotEuler({-.35f, -.4f, 0});
    light.Add<Light>().intensity = 3.f;
    const auto makeCamera = [&](const char* name, Vec3 eye) {
      auto camera = scene.CreateEntity(name);
      camera.Add<Transform>().SetMatrix(glm::inverse(glm::lookAtRH(eye, Vec3(0), Vec3(0, 1, 0))));
      camera.Add<CameraComponent>();
      return camera;
    };
    const auto cameraA = makeCamera("Deferred camera", {-.8f, .25f, 4.4f});
    const auto cameraB = makeCamera("Forward camera", {.8f, .25f, 4.4f});
    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(scene, materials));

    auto& deferred = GetRenderer().CreateView(left);
    deferred.SetRenderFeature<DeferredRenderFeature>();
    GetRenderer().BindCamera(cameraA, deferred);
    auto& forward = GetRenderer().CreateView(right);
    forward.SetRenderFeature<ForwardRenderFeature>();
    GetRenderer().BindCamera(cameraB, forward);
    GetRenderer().AddPostTechnique<Examples::SplitScreenTechnique>(GetRenderer(), left, right, window);
  }

  void OnUpdateExtended(float) override { GetRenderer().Render(); }
};
}

int main()
{
  Lighthouse::Config config;
  config.name = "Lighthouse Split Screen";
  config.graphics.requirements.Require(Lighthouse::GraphicsFeature::BindlessResources);
  config.AddRenderBackend<Lighthouse::VulkanBackend>();
  return Lighthouse::Run<SplitScreenExample>(config);
}
