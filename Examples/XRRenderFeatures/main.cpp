#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Engine/Assets/ShaderCompiler.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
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
#include <cstring>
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

class CardStencilView final : public IRenderView
{
public:
  CardStencilView(XRView& xr, const RenderViewFamily& frame, const std::array<Mat4, 3>& cards)
      : xr(xr), frame(frame), cards(cards) {}

  void BuildGraph(ViewBuildContext& context) override
  {
    auto draw = std::make_shared<CardDraw>(context.device);
    draw->Initialize(xr.Targets().size());
    gpu = draw;
    stencil.clear();
    for (std::size_t i = 0; i < xr.Targets().size(); ++i)
    {
      const auto width = xr.Targets()[i].width;
      const auto height = xr.Targets()[i].height;
      struct Pass { RenderGraphResource mask, scratch; };
      const auto& pass = context.graph.AddPass<Pass>(
          "Write card stencil IDs",
          [=](RenderGraph::Builder& builder, Pass& data)
          {
            data.mask = builder.Write(builder.Create<RenderGraphImage>("Card stencil",
                {width, height, stencilFormat, ImageUsage::DepthStencilAttachment}));
            // The OpenGL backend requires a color attachment for every pass.
            data.scratch = builder.Write(builder.Create<RenderGraphImage>("Stencil scratch",
                {width, height, ImageFormat::R8, ImageUsage::ColorAttachment}));
          },
          [this, draw, i, width, height](const Pass& data, FrameGraphPassResources& resources,
                                        RenderGraphExecutePassContext& execute)
          {
            if (!frame.active)
              return;
            const auto& eye = draw->eyes[i];
            std::array<Mat4, 3> mvp;
            for (std::size_t card = 0; card < cards.size(); ++card)
              mvp[card] = frame.views[i].ViewProjection() * cards[card];
            auto mapped = draw->device.MapMemory(eye.matrices);
            std::memcpy(mapped.data(), mvp.data(), sizeof(mvp));
            draw->device.FlushMappedMemoryRange(eye.matrices, 0, sizeof(mvp));
            draw->device.UnmapMemory(eye.matrices);

            const auto mask = resources.get<RenderGraphImage>(data.mask).viewHandle;
            auto& cmd = *execute.commandList;
            cmd.BeginRendering({
                .colorAttachment = resources.get<RenderGraphImage>(data.scratch).viewHandle,
                .depthAttachment = mask, .clearColor = true, .clearDepth = true,
                .width = width, .height = height, .stencilAttachment = mask});
            cmd.BindPipeline(draw->maskPipeline);
            cmd.BindDescriptorSet(0, eye.maskSet);
            for (std::uint32_t card = 0; card < cards.size(); ++card)
            {
              cmd.SetDrawIndex(card);
              cmd.SetStencilReference(card + 1);
              cmd.Draw(PrimitiveTopology::TriangleList, 6, 0);
            }
            cmd.EndRendering();
          });
      stencil.push_back(pass.mask);
    }
  }

  RenderGraphResource Composite(RenderGraph& graph, std::size_t eye,
                                const RenderOutputTarget& background, RenderGraphResource overlay)
  {
    struct Pass { RenderGraphResource color, source, mask; };
    return graph.AddPass<Pass>(
        "Show wireframe through left card",
        [&](RenderGraph::Builder& builder, Pass& data)
        {
          data.color = builder.Write(background.image);
          data.source = builder.Read(overlay);
          data.mask = builder.Read(stencil.at(eye));
        },
        [this, draw = gpu, eye, size = background.viewport](const Pass& data,
            FrameGraphPassResources& resources, RenderGraphExecutePassContext& execute)
        {
          if (!frame.active)
            return;
          const auto mask = resources.get<RenderGraphImage>(data.mask).viewHandle;
          const auto source = resources.get<RenderGraphImage>(data.source).viewHandle;
          const DescriptorWrite texture{.binding = 1,
              .resource = DescriptorImageInfo{source, draw->sampler}};
          const auto set = draw->eyes[eye].compositeSet;
          draw->device.UpdateDescriptorSet(set, std::span(&texture, 1));
          auto& cmd = *execute.commandList;
          const std::array barriers{
              MemoryBarrierDesc{
                  .srcStageMask = PipelineStage::ColorAttachmentOutput,
                  .srcAccessMask = PipelineAccess::ColorAttachmentWrite,
                  .dstStageMask = PipelineStage::ColorAttachmentOutput,
                  .dstAccessMask = {PipelineAccess::ColorAttachmentRead, PipelineAccess::ColorAttachmentWrite}},
              MemoryBarrierDesc{
                  .srcStageMask = {PipelineStage::EarlyFragmentTests, PipelineStage::LateFragmentTests},
                  .srcAccessMask = PipelineAccess::DepthStencilAttachmentWrite,
                  .dstStageMask = {PipelineStage::EarlyFragmentTests, PipelineStage::LateFragmentTests},
                  .dstAccessMask = PipelineAccess::DepthStencilAttachmentRead}};
          cmd.PipelineBarrier({.memoryBarriers = barriers});
          cmd.BeginRendering({
              .colorAttachment = resources.get<RenderGraphImage>(data.color).viewHandle,
              .depthAttachment = mask, .width = size.width, .height = size.height,
              .stencilAttachment = mask});
          cmd.BindPipeline(draw->compositePipeline);
          cmd.BindDescriptorSet(0, set);
          cmd.SetDrawIndex(0);
          cmd.SetStencilReference(1);
          cmd.Draw(PrimitiveTopology::TriangleList, 6, 0);
          cmd.EndRendering();
        }).color;
  }

private:
  static constexpr auto stencilFormat = ImageFormat::Depth24Stencil8;
  struct CardDraw
  {
    struct Eye
    {
      BufferHandle matrices;
      DescriptorSetHandle maskSet, compositeSet;
    };

    explicit CardDraw(IRenderDevice& device) : device(device) {}
    ~CardDraw()
    {
      for (const auto& eye : eyes)
      {
        if (eye.maskSet) device.DestroyDescriptorSet(eye.maskSet);
        if (eye.compositeSet) device.DestroyDescriptorSet(eye.compositeSet);
        if (eye.matrices) device.DestroyBuffer(eye.matrices);
      }
      if (maskPipeline) device.DestroyPipeline(maskPipeline);
      if (compositePipeline) device.DestroyPipeline(compositePipeline);
      if (maskLayout) device.DestroyPipelineLayout(maskLayout);
      if (compositeLayout) device.DestroyPipelineLayout(compositeLayout);
      if (maskSetLayout) device.DestroyDescriptorSetLayout(maskSetLayout);
      if (compositeSetLayout) device.DestroyDescriptorSetLayout(compositeSetLayout);
      if (sampler) device.DestroySampler(sampler);
      if (vertex) device.DestroyModule(vertex);
      if (maskFragment) device.DestroyModule(maskFragment);
      if (compositeFragment) device.DestroyModule(compositeFragment);
    }

    void Initialize(std::size_t eyeCount)
    {
      vertex = device.CreateShaderModule(ShaderCompiler::Compile(R"(#version 450
layout(set=0,binding=0) uniform Cards { mat4 mvp[3]; } cards;
layout(push_constant) uniform DrawIndex { uint index; } EESG_draw;
void main() {
  const vec2 corners[6] = vec2[6](vec2(-.5,-.5), vec2(.5,-.5), vec2(.5,.5),
                                  vec2(-.5,-.5), vec2(.5,.5), vec2(-.5,.5));
  gl_Position = cards.mvp[EESG_draw.index] * vec4(corners[gl_VertexIndex], 0, 1);
}
)", {.stage = ShaderStage::Vertex}));
      maskFragment = device.CreateShaderModule(ShaderCompiler::Compile(R"(#version 450
layout(location=0) out float scratch;
void main() { scratch = 0; }
)", {.stage = ShaderStage::Fragment}));
      compositeFragment = device.CreateShaderModule(ShaderCompiler::Compile(R"(#version 450
layout(set=0,binding=1) uniform sampler2D overlay;
layout(location=0) out vec4 color;
void main() { color = texelFetch(overlay, ivec2(gl_FragCoord.xy), 0); }
)", {.stage = ShaderStage::Fragment}));

      const auto matrices = DescriptorBindingDesc{
          .binding = 0, .type = DescriptorType::UniformBuffer, .stages = ShaderStageFlags::Vertex};
      maskSetLayout = device.CreateDescriptorSetLayout({.bindings = {matrices}});
      compositeSetLayout = device.CreateDescriptorSetLayout({.bindings = {
          matrices,
          {.binding = 1, .type = DescriptorType::CombinedImageSampler, .stages = ShaderStageFlags::Fragment}}});
      maskLayout = device.CreatePipelineLayout({.sets = {maskSetLayout}, .drawIndex = true});
      compositeLayout = device.CreatePipelineLayout({.sets = {compositeSetLayout}, .drawIndex = true});
      maskPipeline = device.CreatePipeline({
          .vertexShader = vertex, .fragmentShader = maskFragment,
          .colorFormats = {ImageFormat::R8},
          .depthFormat = stencilFormat, .stencilFormat = stencilFormat, .layout = maskLayout,
          .depthStencil = {.depthTest = true, .depthWrite = true, .stencil = StencilMode::Write}});
      compositePipeline = device.CreatePipeline({
          .vertexShader = vertex, .fragmentShader = compositeFragment,
          .colorFormats = {ImageFormat::RGBA8Srgb},
          .depthFormat = stencilFormat, .stencilFormat = stencilFormat, .layout = compositeLayout,
          .depthStencil = {.stencil = StencilMode::Equal}});
      sampler = device.CreateSampler({});
      eyes.resize(eyeCount);
      for (auto& eye : eyes)
      {
        eye.matrices = device.CreateBuffer({
            .size = sizeof(Mat4) * 3, .usage = BufferUsage::Uniform,
            .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
        eye.maskSet = device.CreateDescriptorSet({maskSetLayout});
        eye.compositeSet = device.CreateDescriptorSet({compositeSetLayout});
        const DescriptorWrite matricesWrite{.resource = DescriptorBufferInfo{eye.matrices}};
        device.UpdateDescriptorSet(eye.maskSet, std::span(&matricesWrite, 1));
        device.UpdateDescriptorSet(eye.compositeSet, std::span(&matricesWrite, 1));
      }
    }

    IRenderDevice& device;
    ShaderModuleHandle vertex, maskFragment, compositeFragment;
    DescriptorSetLayoutHandle maskSetLayout, compositeSetLayout;
    PipelineLayoutHandle maskLayout, compositeLayout;
    GraphicsPipelineHandle maskPipeline, compositePipeline;
    SamplerHandle sampler;
    std::vector<Eye> eyes;
  };

  XRView& xr;
  const RenderViewFamily& frame;
  const std::array<Mat4, 3>& cards;
  std::shared_ptr<CardDraw> gpu;
  std::vector<RenderGraphResource> stencil;
};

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
                          forward * 0.8f + right * (static_cast<float>(i) - 1) * 0.4f;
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
  RenderViewFamily frameViews;
  std::array<Mat4, 3> cardTransforms{Mat4(0), Mat4(0), Mat4(0)};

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

    auto& wireframe = GetRenderer().CreateGraphOutputView();
    auto& unlit = GetRenderer().CreateGraphOutputView();
    auto& device = *composer.GetRenderDevice();
    auto unlitProvider = std::make_shared<SceneProvider>(device);
    auto wireProvider = std::make_shared<SceneProvider>(device);
    auto courtyardMeshes = std::make_shared<SceneMeshView>(true);
    wireProvider->AddProvider(courtyardMeshes);
    unlitProvider->AddProvider(courtyardMeshes);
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
    courtyardMeshes->SetScene(device, scene);
    interactionMeshes = &unlitProvider->AddProvider<SceneMeshView>();
    interactionMeshes->SetScene(*composer.GetRenderDevice(), objects);
    wireframe.SetRenderFeature<WireframeRenderFeature>(std::move(wireProvider));
    unlit.SetRenderFeature<UnlitRenderFeature>(std::move(unlitProvider));

    wireframe.SetViewFamily([this, xr]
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
      frameViews = std::move(family);
      return frameViews;
    });
    unlit.SetViewFamily([this] { return frameViews; });
    auto* masks = composer.GetView<CardStencilView>(
        composer.CreateView<CardStencilView>(*xr, frameViews, cardTransforms));

    composer.AddLambdaTechnique([xr, window, masks, &wireframe, &unlit](TechniqueBuildContext& context)
    {
      auto colors = unlit.GetResult().outputs.at(UnlitRenderFeature::ColorOutput);
      const auto& wireColors = wireframe.GetResult().outputs.at(WireframeRenderFeature::ColorOutput);
      for (std::size_t i = 0; i < colors.size(); ++i)
        colors[i].image = masks->Composite(context.graph, i, colors[i], wireColors[i].image);
      struct Pass
      {
        std::vector<RenderOutputTarget> colors;
        std::vector<RenderGraphResource> eyes;
        RenderGraphResource window;
      };
      context.graph.AddPass<Pass>(
          "Blit composited scene to XR and window",
          [&](RenderGraph::Builder& builder, Pass& pass)
          {
            pass.colors = colors;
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
      for (std::size_t i = 0; i < panels.size(); ++i)
        cardTransforms[i] = panels[i].Get<Transform>().GetMatrix();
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
