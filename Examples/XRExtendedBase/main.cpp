#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>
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

    auto* xr = composer.GetView<XRView>(composer.CreateView<XRView>(std::move(session)));
    auto* window = composer.GetView<WindowView>(
        composer.CreateWindowView({.title = "XRExtendedBase"}));
    auto scene = Resource::LoadScene(
        std::filesystem::path(LIGHTHOUSE_XR_EXTENDED_ASSET_ROOT) / "DamagedHelmet.gltf",
        {.materialImporter = SceneMaterialImport::ImportUnlit})
                     .GetDefaultScene();

    auto& output = GetRenderer().CreateView();
    auto provider = std::make_shared<SceneProvider>(*composer.GetRenderDevice());
    provider->AddProvider<SceneMeshView>();
    provider->SetScene(std::move(scene));
    output.SetRenderFeature<UnlitRenderFeature>(std::move(provider));
    const auto tracking = GetInputSystem().CreateActionSet("Helmet tracking");
    const auto grip = tracking->AddAction("Left grip", InputActionType::Pose);
    if (leftHand)
      grip->Bind(leftHand, InputControl::Pose(XRControl::GripPose));
    tracking->SetEnabled(true);

    output.SetViewFamily([this, xr, grip]
    {
      RenderViewFamily family;
      family.grouping = RenderViewGrouping::Stereo;
      const auto targets = xr->Targets();
      const auto projections = xr->GetProjectionViews();
      if (!projections.empty())
        GetInputSystem().Update();
      const auto& pose = grip->GetPose();
      family.active = projections.size() == targets.size() &&
                      pose.positionValid && pose.orientationValid &&
                      pose.timestamp == xr->PredictedDisplayTime() &&
                      pose.space == xr->ReferenceSpace();
      const Mat4 helmet = family.active ?
          glm::translate(Mat4(1), pose.position) * glm::mat4_cast(pose.orientation) *
          glm::translate(Mat4(1), Vec3(0, 0.10f, -0.08f)) * glm::scale(Mat4(1), Vec3(0.08f)) :
          Mat4(1);
      for (std::size_t i = 0; i < targets.size(); ++i)
      {
        RenderViewData view{
            .id = i + 1,
            .resolution = {targets[i].width, targets[i].height},
            .role = i == 0 ? RenderViewRole::LeftEye : RenderViewRole::RightEye};
        if (family.active)
        {
          const auto& eye = projections[i].projection;
          view.view = eye.GetViewMatrix() * helmet;
          view.projection = eye.GetProjectionMatrix(0.05f, 100.f);
        }
        family.views.push_back(view);
      }
      return family;
    });

    composer.AddLambdaTechnique([xr, window, &output](TechniqueBuildContext& context)
    {
      struct Pass
      {
        std::vector<RenderOutputTarget> colors;
        std::vector<RenderGraphResource> eyes;
        RenderGraphResource window;
      };
      context.graph.AddPass<Pass>(
          "Blit unlit to XR and window",
          [&](RenderGraph::Builder& builder, Pass& pass)
          {
            pass.colors = output.GetResult().outputs.at(UnlitRenderFeature::ColorOutput);
            for (auto& color : pass.colors)
              color.image = builder.Read(color.image);
            for (auto eye : xr->TargetResources())
              pass.eyes.push_back(builder.Write(eye));
            pass.window = builder.Write(window->GetAcquiredImageAsRGResource());
            builder.SetSideEffect();
          },
          [window](const Pass& pass, FrameGraphPassResources& resources,
                   RenderGraphExecutePassContext& execute)
          {
            const auto blit = [&](const RenderOutputTarget& color,
                                  RenderGraphResource target, UVec2 size)
            {
              const auto& dst = resources.get<ImportedOutputImage>(target);
              if (!dst.currentImage || !size.x || !size.y)
                return;
              const auto& src = resources.get<RenderGraphImage>(color.image);
              auto& commands = *execute.commandList;
              TransitionImage(commands, src.handle, src.layout, ImageLayout::TransferSource,
                              src.subresource);
              TransitionImage(commands, dst.currentImage, dst.layout,
                              ImageLayout::TransferDestination);
              commands.BlitImage(src.handle, dst.currentImage,
                  {.srcOffsets = {UVec3(0), UVec3(color.viewport.width, color.viewport.height, 1)},
                   .dstOffsets = {UVec3(0), UVec3(size, 1)}},
                  ImageFilter::Nearest);
            };

            for (std::size_t i = 0; i < pass.eyes.size(); ++i)
              blit(pass.colors[i], pass.eyes[i],
                   {pass.colors[i].viewport.width, pass.colors[i].viewport.height});
            if (!pass.colors.empty())
            {
              const auto size = window->GetWindow()->GetFramebufferSize();
              blit(pass.colors.front(), pass.window, {size.width, size.height});
            }
          });
    });
    composer.Compile();
  }

public:
  void OnUpdate(float) override { GetComposer().Render(); }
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
