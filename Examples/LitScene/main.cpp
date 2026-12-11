#include "Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp"
#include "Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp"
#include "Lighthouse/Engine/Core/Application.hpp"
#include "Lighthouse/Engine/Rendering/ImGuiView.hpp"
#include "Lighthouse/Engine/Tools/ISimpleTool.hpp"
#include "Lighthouse/Engine/Tools/ITool.hpp"
#include "Lighthouse/Extended/Core/ApplicationExtended.hpp"
#include "Lighthouse/Extended/Editor/EntitySystemTool.hpp"
#include "Lighthouse/Extended/Editor/RendererTool.hpp"
#include "Lighthouse/Extended/Rendering/Feature/Deferred/DeferredRenderFeature.hpp"
#include "Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp"
#include "Lighthouse/Extended/Rendering/Renderer.hpp"
#include "Lighthouse/Extended/Resources/Resource.hpp"
#include "Lighthouse/Extended/World/Entity/CameraComponent.hpp"
#include "Lighthouse/Extended/World/Entity/Transform.hpp"
#include "Lighthouse/Extended/World/Entity/Light.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>
using namespace Lighthouse;
class LitSceneExample : public IApplicationExtended
{

protected:
  void OnStartExtended() override
  {
    auto windowView = GetRenderer().CreateWindowView();
    auto& view = GetRenderer().CreateView(windowView);
    auto scene =
        Resource::LoadScene(
            "/home/camila/Downloads/Sponza/main_sponza/"
            "NewSponza_Main_glTF_003.gltf",
            SceneLoadOptions{.textureOptions =
                                 TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene();
    const auto importedLights = scene.Registry().view<Light>();
    if (std::ranges::none_of(importedLights, [&](auto entity) {
          const auto& light = importedLights.get<Light>(entity);
          return light.enabled && light.intensity > 0 &&
                 (light.type == LightType::Directional || light.range > 0);
        }))
    {
      auto key = scene.CreateEntity("Preview key light");
      key.Add<Transform>().SetRotEuler({-.8f, -.35f, 0});
      key.Add<Light>().intensity = 3.0f;
    }
    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(scene));
    view.SetRenderFeature<Lighthouse::DeferredRenderFeature>();
    auto cameraEntity = scene.CreateEntity("Camera");
    cameraEntity.Add<CameraComponent>();
    cameraEntity.Add<Transform>().SetPos({0, 1.8f, 0});
    GetRenderer().BindCamera(cameraEntity, view);

    GetToolBox().AddTool<Lighthouse::RendererTool>();
    GetToolBox().AddTool<Lighthouse::EntitySystemTool>(scene,[](){});
    class imguimetrics : public ISimpleTool
    {

    public:
    imguimetrics(Lighthouse::EngineRuntime&) {}
      void Draw() override
      {
       ImGui::ShowMetricsWindow();
      }

      std::string_view Name() const noexcept override
      {
        return "imguiMetrics";
      }

  
    };
    GetToolBox().AddTool<imguimetrics>();
    const auto imgui = GetRenderer().CreateOutputView<Lighthouse::ImGuiView>();
    GetRenderer().GetView<Lighthouse::ImGuiView>(imgui)->AddObject(
        GetToolBox());
  }

public:
  void OnUpdateExtended(float deltaTime) override {}
};

int main()
{
  Lighthouse::Config config;
  config.name = "Lighthouse Lit Scene";
  config.AddIOBackend<GLFWBackend>();
  config.AddRenderBackend<Lighthouse::VulkanBackend>();
  Lighthouse::Run<LitSceneExample>(config);

  return 0;
}