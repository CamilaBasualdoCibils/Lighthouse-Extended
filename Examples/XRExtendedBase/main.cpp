#include <Lighthouse/Extended/World/Systems/XRSystem.hpp>
#include <Lighthouse/Extended/World/Entity/XROriginComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRControllerComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#ifdef LIGHTHOUSE_XR_EXTENDED_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_XR_EXTENDED_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
using namespace Lighthouse;

class XRExtendedBase final : public IApplicationExtended
{
  std::vector<std::shared_ptr<IInputDevice>> devices;

  void OnStartExtended() override
  {
    auto& backend = GetIOSystem().GetBackend<OpenXRBackend>();
    std::shared_ptr<IXRDisplayDevice> display;
    for (const auto& info : backend.EnumerateDevices())
    {
      auto device = backend.OpenDevice(info.id);
      const auto& settings = device->Info();
      std::cout << settings.name << " (" << settings.role << ")\n";
      for (const auto& control : settings.controls)
        std::cout << "  " << control.name << '\n';
      if (auto xrDisplay = std::dynamic_pointer_cast<IXRDisplayDevice>(device))
        display = xrDisplay;
      devices.push_back(std::move(device));
    }

    if (!display)
      throw std::runtime_error("No OpenXR display found");

    const auto& system = display->SystemInfo();
    std::cout << "Runtime: " << system.runtimeName
              << "\nSystem: " << system.systemName
              << "\nOrientation tracking: " << std::boolalpha << system.orientationTracking
              << "\nPosition tracking: " << system.positionTracking
              << "\nMax swapchain: " << system.maxSwapchainWidth << 'x' << system.maxSwapchainHeight
              << "\nMax layers: " << system.maxLayerCount << '\n';

    auto& composer = GetRenderer();
    auto session = display->CreateSession(*composer.GetRenderDevice());
    for (const auto& target : session->Targets())
      std::cout << "XR target: " << target.width << 'x' << target.height
                << ", format " << static_cast<int>(target.format) << '\n';

    const auto xrHandle = composer.CreateXRView(std::move(session));
    const auto window = composer.CreateWindowView({.title = "XRExtendedBase"});
    auto scene = Resource::LoadScene(
        std::filesystem::path(LIGHTHOUSE_XR_EXTENDED_ASSET_ROOT) / "DamagedHelmet.gltf",
        {.materialImporter = SceneMaterialImport::ImportUnlit})
                     .GetDefaultScene();

    auto helmet = scene.CreateEntity("Tracked helmet");
    auto& placement = helmet.Add<Transform>();
    placement.SetPos({0, .10f, -.08f});
    placement.SetScale(Vec3(.08f));
    for (auto entity : scene.Registry().view<Transform>())
      if (entity != helmet.ID() && !scene.Registry().get<Transform>(entity).HasParent())
        scene.Registry().get<Transform>(entity).SetParent(helmet.ID());

    auto origin = scene.CreateEntity("XR tracking origin");
    origin.Add<Transform>();
    origin.Add<XROriginComponent>().xrView = xrHandle;
    auto camera = scene.CreateEntity("Headset camera");
    camera.Add<Transform>().SetParent(origin.ID());
    auto& projection = camera.Add<XRCameraComponent>();
    projection.nearPlane = .05f;
    projection.farPlane = 100.f;
    auto controller = scene.CreateEntity("Left grip");
    controller.Add<Transform>().SetParent(origin.ID());
    controller.Add<XRControllerComponent>();
    placement.SetParent(controller.ID());
    auto windowCamera = scene.CreateEntity("Window camera");
    windowCamera.Add<Transform>().SetPos({0, 0, 1});
    windowCamera.Add<CameraComponent>();

    GetSystem<XRSystem>()->AddScene(scene);
    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(scene));
    auto& headsetView = GetRenderer().CreateView(xrHandle);
    headsetView.SetRenderFeature<UnlitRenderFeature>();
    GetRenderer().BindCamera(camera, headsetView);
    auto& windowView = GetRenderer().CreateView(window);
    windowView.SetRenderFeature<UnlitRenderFeature>();
    GetRenderer().BindCamera(windowCamera, windowView);

    composer.Compile();
  }

public:
  void OnUpdateExtended(float) override
  {
    GetRenderer().Render();
  }
};
} // namespace

int main(int argc, char** argv)
{


  const std::string_view api = argc > 1 ? argv[1] : "";
  if (api == "opengl")
  {
    std::cerr << "This Lighthouse Extended example requires Vulkan bindless rendering. OpenGL is unavailable.\n";
    return 2;
  }
  Config config;
  config.graphics.requirements.Require(GraphicsFeature::BindlessResources);
  config.name = "XRExtendedBase";
  config.AddIOBackend<GLFWBackend>();
  config.AddIOBackend<OpenXRBackend>();
#ifdef LIGHTHOUSE_XR_EXTENDED_VULKAN
  if (api == "vulkan" || api.empty())
    config.AddRenderBackend<VulkanBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "Requested graphics API was not built\n";
    return 2;
  }
  return Run<XRExtendedBase>(config);
}
