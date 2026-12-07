#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
using namespace Lighthouse;

constexpr float eyeHeight = 1.65f;

class XRRenderFeatures final : public IApplicationExtended
{
  struct Hand
  {
    std::shared_ptr<InputAction> grip, aim, trigger;
    Entity marker;
    std::optional<std::size_t> held;
    Mat4 grabOffset{1};
    bool pressed{};
  };

  void CreateInteractionEntities()
  {
    Mesh3D cube;
    for (const auto& position : std::array<Vec3, 8>{
             Vec3{-.5f, -.5f, -.5f}, { .5f, -.5f, -.5f},
             { .5f,  .5f, -.5f}, {-.5f,  .5f, -.5f},
             {-.5f, -.5f,  .5f}, { .5f, -.5f,  .5f},
             { .5f,  .5f,  .5f}, {-.5f,  .5f,  .5f}})
      cube.vertices.push_back({.position = position});
    cube.indices = {0,2,1, 0,3,2, 4,5,6, 4,6,7, 0,1,5, 0,5,4,
                    1,2,6, 1,6,5, 2,3,7, 2,7,6, 3,0,4, 3,4,7};
    const auto cubeModel = ModelResource::FromData(std::move(cube));
    hands[0].marker = Add("Left controller", cubeModel, {40, 170, 255});
    hands[1].marker = Add("Right controller", cubeModel, {255, 155, 50});
    for (auto& hand : hands)
      hand.marker.Get<Transform>().SetScale(Vec3(0));

    Mesh3D rectangle;
    rectangle.vertices = {{.position = {-.5f, -.5f, 0}},
                          {.position = { .5f, -.5f, 0}},
                          {.position = { .5f,  .5f, 0}},
                          {.position = {-.5f,  .5f, 0}}};
    rectangle.indices = {0, 1, 2, 0, 2, 3};
    const auto panel = ModelResource::FromData(std::move(rectangle));
    panels = {Add("Left panel", panel, {236, 74, 95}),
              Add("Middle panel", panel, {87, 211, 151}),
              Add("Right panel", panel, {154, 115, 255})};
    for (auto& entity : panels)
      entity.Get<Transform>().SetScale(Vec3(0));
  }

  void UpdateInteraction(const XRView& xr, std::span<const XRProjectionView> eyes)
  {
    if (!placed)
      PlacePanels(eyes);

    const auto current = [&](const InputPose& pose)
    {
      return pose.positionValid && pose.orientationValid &&
             pose.timestamp == xr.PredictedDisplayTime() && pose.space == xr.ReferenceSpace();
    };
    for (auto& hand : hands)
    {
      const auto& grip = hand.grip->GetPose();
      const bool pressed = hand.trigger->GetAxis1D() >= 0.5f;
      const bool newPress = pressed && !hand.pressed;
      hand.pressed = pressed;
      auto& marker = hand.marker.Get<Transform>();
      if (!current(grip))
      {
        if (marker.GetScale() != Vec3(0))
        {
          marker.SetScale(Vec3(0));
          interactionChanged = true;
        }
        hand.held.reset();
        continue;
      }

      const Vec3 position = grip.position + Vec3(0, eyeHeight, 0);
      if (marker.GetPos() != position || marker.GetRot() != grip.orientation ||
          marker.GetScale() != Vec3(0.075f))
      {
        marker.SetPos(position);
        marker.SetRot(grip.orientation);
        marker.SetScale(Vec3(0.075f));
        interactionChanged = true;
      }
      const Mat4 gripMatrix = glm::translate(Mat4(1), position) *
                              glm::mat4_cast(grip.orientation);

      if (!pressed)
        hand.held.reset();
      if (newPress)
      {
        const auto& aim = hand.aim->GetPose();
        const auto& ray = current(aim) ? aim : grip;
        hand.held = PickPanel(ray.position + Vec3(0, eyeHeight, 0),
                              ray.orientation * Vec3(0, 0, -1));
        if (hand.held)
          hand.grabOffset = glm::inverse(gripMatrix) *
                            panels[*hand.held].Get<Transform>().GetMatrix();
      }
      if (hand.held)
      {
        auto& panel = panels[*hand.held].Get<Transform>();
        const Mat4 pose = gripMatrix * hand.grabOffset;
        if (panel.GetMatrix() != pose)
        {
          panel.SetMatrix(pose);
          interactionChanged = true;
        }
      }
    }
  }

  Entity Add(const char* name, ModelHandle model, std::array<unsigned char, 3> color)
  {
    auto material = MaterialResource::FromData();
    material.SetTexture("baseColor", TextureResource::FromImage(Image::FromData(
        ImageData({1, 1}, ImageFormat::RGBA8Srgb,
                  {std::byte(color[0]), std::byte(color[1]), std::byte(color[2]), std::byte{255}}))));
    auto entity = objects.CreateEntity(name);
    entity.Add<Transform>();
    entity.Add<MeshRender>(std::move(model), std::move(material));
    return entity;
  }

  void PlacePanels(std::span<const XRProjectionView> eyes)
  {
    const auto& head = eyes.front().projection.pose;
    const Vec3 position = (head.position + eyes.back().projection.pose.position) * 0.5f;
    Vec3 forward = head.orientation * Vec3(0, 0, -1);
    forward.y = 0;
    forward = glm::dot(forward, forward) > 0.0001f ? glm::normalize(forward) : Vec3(0, 0, -1);
    const Vec3 right = glm::cross(forward, Vec3(0, 1, 0));
    for (std::size_t i = 0; i < panels.size(); ++i)
    {
      const auto center = position + Vec3(0, eyeHeight - 0.22f, 0) +
                          forward * 1.25f + right * (static_cast<float>(i) - 1) * 0.4f;
      panels[i].Get<Transform>().SetMatrix(
          Mat4(Vec4(right * 0.32f, 0), Vec4(0, 0.23f, 0, 0),
               Vec4(-forward, 0), Vec4(center, 1)));
    }
    placed = true;
    interactionChanged = true;
  }

  std::optional<std::size_t> PickPanel(Vec3 origin, Vec3 direction) const
  {
    std::optional<std::size_t> result;
    float nearest = 3.f;
    for (std::size_t i = 0; i < panels.size(); ++i)
    {
      if (hands[0].held == i || hands[1].held == i)
        continue;
      const Mat4 inverse = glm::inverse(panels[i].Get<Transform>().GetMatrix());
      const Vec3 localOrigin = Vec3(inverse * Vec4(origin, 1));
      const Vec3 localDirection = Vec3(inverse * Vec4(direction, 0));
      if (std::abs(localDirection.z) < 0.0001f)
        continue;
      const float distance = -localOrigin.z / localDirection.z;
      const Vec3 hit = localOrigin + localDirection * distance;
      if (distance >= 0 && distance < nearest && std::abs(hit.x) <= 0.5f &&
          std::abs(hit.y) <= 0.5f)
      {
        nearest = distance;
        result = i;
      }
    }
    return result;
  }

  Scene objects{"Controller markers and panels"};
  std::array<Hand, 2> hands;
  std::array<Entity, 3> panels;
  std::vector<std::shared_ptr<IInputDevice>> devices;
  SceneMeshView* interactionMeshes{};
  bool placed{};
  bool interactionChanged{};

  void OnStartExtended() override
  {
    auto& backend = GetIOSystem().GetBackend<OpenXRBackend>();
    std::shared_ptr<IXRDisplayDevice> display;
    std::array<std::shared_ptr<IInputDevice>, 2> controllers;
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
        controllers[0] = device;
      else if (settings.role == "right_hand")
        controllers[1] = device;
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
        composer.CreateWindowView({.title = "XRRenderFeatures"}));
    auto scene = Resource::LoadScene(
        std::filesystem::path(LIGHTHOUSE_XR_RENDER_FEATURE_ASSET_ROOT) / "Sponza" / "Sponza.gltf")
                     .GetDefaultScene();

    auto origin = scene.CreateEntity("Courtyard origin");
    auto& root = origin.Add<Transform>();
    // Center of the courtyard opening at floor height, after the glTF node scale.
    root.SetPos({0.520f, 0.020f, 0.285f});
    auto transforms = scene.Registry().view<Transform>();
    for (auto entity : transforms)
    {
      auto& transform = transforms.get<Transform>(entity);
      if (entity != origin.ID() && !transform.HasParent())
        transform.SetParent(origin.ID());
    }

    auto& output = GetRenderer().CreateView();
    auto provider = std::make_shared<SceneProvider>(*composer.GetRenderDevice());
    auto& courtyardMeshes = provider->AddProvider<SceneMeshView>();
    const auto input = GetInputSystem().CreateActionSet("Controller panels");
    CreateInteractionEntities();
    for (std::size_t i = 0; i < hands.size(); ++i)
    {
      const std::string side = i == 0 ? "Left " : "Right ";
      auto& hand = hands[i];
      hand.grip = input->AddAction(side + "grip", InputActionType::Pose);
      hand.aim = input->AddAction(side + "aim", InputActionType::Pose);
      hand.trigger = input->AddAction(side + "trigger", InputActionType::Axis1D);
      if (controllers[i])
      {
        hand.grip->Bind(controllers[i], InputControl::Pose(XRControl::GripPose));
        hand.aim->Bind(controllers[i], InputControl::Pose(XRControl::AimPose));
        hand.trigger->Bind(controllers[i], InputControl::Axis(XRControl::Trigger));
      }
    }
    input->SetEnabled(true);
    courtyardMeshes.SetScene(*composer.GetRenderDevice(), scene);
    interactionMeshes = &provider->AddProvider<SceneMeshView>();
    interactionMeshes->SetScene(*composer.GetRenderDevice(), objects);
    output.SetRenderFeature<UnlitRenderFeature>(std::move(provider));

    output.SetViewFamily([this, xr]
    {
      RenderViewFamily family;
      family.grouping = RenderViewGrouping::Stereo;
      const auto targets = xr->Targets();
      const auto projections = xr->GetProjectionViews();
      family.active = !projections.empty() && projections.size() == targets.size();
      if (family.active)
      {
        GetInputSystem().Update();
        UpdateInteraction(*xr, projections);
      }
      for (std::size_t i = 0; i < targets.size(); ++i)
      {
        RenderViewData view{
            .id = i + 1,
            .resolution = {targets[i].width, targets[i].height},
            .role = i == 0 ? RenderViewRole::LeftEye : RenderViewRole::RightEye};
        if (family.active)
        {
          const auto& eye = projections[i].projection;
          // OpenXR LOCAL starts at head height. Place it above the courtyard floor.
          view.view = eye.GetViewMatrix() * glm::translate(Mat4(1), Vec3(0, -eyeHeight, 0));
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
  void OnUpdate(float) override
  {
    auto& composer = GetComposer();
    if (interactionChanged)
    {
      interactionMeshes->SetScene(*composer.GetRenderDevice(), objects);
      composer.Compile();
      interactionChanged = false;
    }
    composer.Render();
  }
};
} // namespace

int main(int argc, char** argv)
{


  const std::string_view api = argc > 1 ? argv[1] : "";
  Config config;
  config.name = "XRRenderFeatures";
  config.AddIOBackend<GLFWBackend>();
  config.AddIOBackend<OpenXRBackend>();
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_OPENGL
  if (api == "opengl")
    config.AddRenderBackend<OpenGLBackend>();
#endif
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_VULKAN
  if (api == "vulkan" || api.empty())
    config.AddRenderBackend<VulkanBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "Requested graphics API was not built\n";
    return 2;
  }
  return Run<XRRenderFeatures>(config);
}
