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
    std::shared_ptr<IInputDevice> leftHand;
    for (const auto& info : backend.EnumerateDevices())
    {
      auto device = backend.OpenDevice(info.id);
      const auto& settings = device->Info();
      std::cout << settings.name << " (" << settings.role << ")\n";
      for (const auto& control : settings.controls)
        std::cout << "  " << control.name << '\n';
      if (auto xrDisplay = std::dynamic_pointer_cast<IXRDisplayDevice>(device))
        display = xrDisplay;
      if (settings.role == "left_hand")
        leftHand = device;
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

    auto& composer = GetComposer();
    auto session = display->CreateSession(*composer.GetRenderDevice());
    for (const auto& target : session->Targets())
      std::cout << "XR target: " << target.width << 'x' << target.height
                << ", format " << static_cast<int>(target.format) << '\n';

    const auto xrHandle = composer.CreateView<XRView>(std::move(session));
    auto* xr = composer.GetView<XRView>(xrHandle);
    const auto window = composer.CreateWindowView({.title = "XRExtendedBase"});
    auto scene = Resource::LoadScene(
        std::filesystem::path(LIGHTHOUSE_XR_EXTENDED_ASSET_ROOT) / "DamagedHelmet.gltf",
        {.materialImporter = SceneMaterialImport::ImportUnlit})
                     .GetDefaultScene();

    auto camera = scene.CreateEntity("XR tracking origin");
    camera.Add<Transform>();
    std::get<CameraAsset::Perspective>(camera.Add<CameraComponent>().projection).znear = .05f;
    auto helmet = scene.CreateEntity("Tracked helmet");
    helmet.Add<Transform>();
    for (auto entity : scene.Registry().view<Transform>())
      if (entity != camera.ID() && entity != helmet.ID() &&
          !scene.Registry().get<Transform>(entity).HasParent())
        scene.Registry().get<Transform>(entity).SetParent(helmet.ID());

    GetRenderer().SetSceneProvider(std::make_shared<BasicSceneProvider>(std::move(scene)));
    GetRenderer().BindCamera(camera, xrHandle).SetRenderFeature<UnlitRenderFeature>();
    GetRenderer().BindCamera(camera, window).SetRenderFeature<UnlitRenderFeature>();
    const auto tracking = GetInputSystem().CreateActionSet("Helmet tracking");
    const auto grip = tracking->AddAction("Left grip", InputActionType::Pose);
    if (leftHand)
      grip->Bind(leftHand, InputControl::Pose(XRControl::GripPose));
    tracking->SetEnabled(true);

    GetRenderer().SetFrameUpdate([this, xr, grip, helmet]() mutable
    {
      if (xr->Views().empty())
        return;
      GetInputSystem().Update();
      const auto& pose = grip->GetPose();
      const bool valid = pose.positionValid && pose.orientationValid &&
                         pose.timestamp == xr->PredictedDisplayTime() &&
                         pose.space == xr->ReferenceSpace();
      helmet.Get<Transform>().SetMatrix(valid ?
          glm::translate(Mat4(1), pose.position) * glm::mat4_cast(pose.orientation) *
          glm::translate(Mat4(1), Vec3(0, 0.10f, -0.08f)) * glm::scale(Mat4(1), Vec3(0.08f)) :
          glm::translate(Mat4(1), Vec3(0, 0, 1000)));
    });

    composer.Compile();
  }

public:
  void OnUpdate(float) override
  {
    if (GetRenderer().NeedsRebuild())
      GetComposer().Compile();
    GetComposer().Render();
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
