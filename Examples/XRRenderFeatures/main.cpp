#include "Lighthouse/Engine/Assets/TextureLoading.hpp"
#include "Lighthouse/Extended/Resources/SceneLoadOptions.hpp"
#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>
#ifdef LIGHTHOUSE_IMGUI
#include <Lighthouse/Engine/Rendering/ImGuiRenderTargetView.hpp>
#include <imgui.h>
#endif
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/SceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#ifdef LIGHTHOUSE_IMGUI
#include <Lighthouse/Backends/Render/Vulkan/VulkanRenderDevice.hpp>
#endif
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace
{
using namespace Lighthouse;

constexpr float eyeHeight = 1.65f;
constexpr float walkSpeed = 1.8f;
constexpr float stickDeadZone = 0.2f;

class CardStencilView final : public IRenderView
{
public:
  CardStencilView(XRView& xr, const RenderViewFamily& frame,
                  const std::array<Mat4, 3>& cards,
                  const std::optional<Mat4>* wrist)
      : xr(xr), frame(frame), cards(cards), wrist(wrist)
  {
  }

  void BuildGraph(ViewBuildContext& context) override
  {
    const auto eyeCount = xr.Targets().size();
    // Controller and card motion can rebuild the graph. The draw state depends
    // only on the render device and the number of eyes.
    if (!gpu || &gpu->device != &context.device || gpu->eyes.size() != eyeCount)
    {
      auto draw = std::make_shared<CardDraw>(context.device);
      draw->Initialize(eyeCount, wrist != nullptr);
      gpu = std::move(draw);
    }
    const auto draw = gpu;
    stencil.clear();
    for (std::size_t i = 0; i < xr.Targets().size(); ++i)
    {
      const auto width = xr.Targets()[i].width;
      const auto height = xr.Targets()[i].height;
      struct Pass
      {
        RenderGraphResource mask, scratch;
      };
      const auto& pass = context.graph.AddPass<Pass>(
          "Write card stencil IDs",
          [=](RenderGraph::Builder& builder, Pass& data)
          {
            data.mask = builder.Write(builder.Create<RenderGraphImage>(
                "Card stencil", {width, height, stencilFormat,
                                 ImageUsage::DepthStencilAttachment}));
            // The OpenGL backend requires a color attachment for every pass.
            data.scratch = builder.Write(builder.Create<RenderGraphImage>(
                "Stencil scratch",
                {width, height, ImageFormat::R8, ImageUsage::ColorAttachment}));
          },
          [this, draw, i, width, height](const Pass& data,
                                         FrameGraphPassResources& resources,
                                         RenderGraphExecutePassContext& execute)
          {
            if (!frame.active)
              return;
            const auto& eye = draw->eyes[i];
            std::array<Mat4, 4> mvp;
            for (std::size_t card = 0; card < cards.size(); ++card)
              mvp[card] = frame.views[i].ViewProjection() * cards[card];
            mvp.back() = wrist && wrist->has_value()
                             ? frame.views[i].ViewProjection() * **wrist
                             : Mat4(0);
            auto mapped = draw->device.MapMemory(eye.matrices);
            std::memcpy(mapped.data(), mvp.data(), sizeof(mvp));
            draw->device.FlushMappedMemoryRange(eye.matrices, 0, sizeof(mvp));
            draw->device.UnmapMemory(eye.matrices);

            const auto mask =
                resources.get<RenderGraphImage>(data.mask).viewHandle;
            auto& cmd = *execute.commandList;
            cmd.BeginRendering(
                {.colorAttachment =
                     resources.get<RenderGraphImage>(data.scratch).viewHandle,
                 .depthAttachment = mask,
                 .clearColor = true,
                 .clearDepth = true,
                 .width = width,
                 .height = height,
                 .stencilAttachment = mask});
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
                                const RenderOutputTarget& background,
                                RenderGraphResource overlay, std::uint32_t card)
  {
    struct Pass
    {
      RenderGraphResource color, source, mask;
    };
    return graph
        .AddPass<Pass>(
            card == 0 ? "Show wireframe through left card" : "Show Forward through middle card",
            [&](RenderGraph::Builder& builder, Pass& data)
            {
              data.color = builder.Write(background.image);
              data.source = builder.Read(overlay);
              data.mask = builder.Read(stencil.at(eye));
            },
            [this, draw = gpu, eye, card, size = background.viewport](
                const Pass& data, FrameGraphPassResources& resources,
                RenderGraphExecutePassContext& execute)
            {
              if (!frame.active)
                return;
              const auto mask =
                  resources.get<RenderGraphImage>(data.mask).viewHandle;
              const auto source =
                  resources.get<RenderGraphImage>(data.source).viewHandle;
              const DescriptorWrite texture{
                  .binding = 1,
                  .resource = DescriptorImageInfo{source, draw->sampler}};
              const auto set = draw->eyes[eye].compositeSets.at(card);
              draw->device.UpdateDescriptorSet(set, std::span(&texture, 1));
              auto& cmd = *execute.commandList;
              const std::array barriers{
                  MemoryBarrierDesc{
                      .srcStageMask = PipelineStage::ColorAttachmentOutput,
                      .srcAccessMask = PipelineAccess::ColorAttachmentWrite,
                      .dstStageMask = PipelineStage::ColorAttachmentOutput,
                      .dstAccessMask = {PipelineAccess::ColorAttachmentRead,
                                        PipelineAccess::ColorAttachmentWrite}},
                  MemoryBarrierDesc{
                      .srcStageMask = {PipelineStage::EarlyFragmentTests,
                                       PipelineStage::LateFragmentTests},
                      .srcAccessMask =
                          PipelineAccess::DepthStencilAttachmentWrite,
                      .dstStageMask = {PipelineStage::EarlyFragmentTests,
                                       PipelineStage::LateFragmentTests},
                      .dstAccessMask =
                          PipelineAccess::DepthStencilAttachmentRead}};
              cmd.PipelineBarrier({.memoryBarriers = barriers});
              cmd.BeginRendering(
                  {.colorAttachment =
                       resources.get<RenderGraphImage>(data.color).viewHandle,
                   .depthAttachment = mask,
                   .width = size.width,
                   .height = size.height,
                   .stencilAttachment = mask});
              cmd.BindPipeline(draw->compositePipeline);
              cmd.BindDescriptorSet(0, set);
              cmd.SetDrawIndex(card);
              cmd.SetStencilReference(card + 1);
              cmd.Draw(PrimitiveTopology::TriangleList, 6, 0);
              cmd.EndRendering();
            })
        .color;
  }

#ifdef LIGHTHOUSE_IMGUI
  RenderGraphResource CompositeTiming(RenderGraph& graph, std::size_t eye,
                                      const RenderOutputTarget& background,
                                      RenderGraphResource timing)
  {
    struct Pass
    {
      RenderGraphResource color, timing;
    };
    return graph
        .AddPass<Pass>(
            "Draw left wrist timing",
            [&](RenderGraph::Builder& builder, Pass& data)
            {
              data.color = builder.Write(background.image);
              data.timing = builder.Read(timing);
            },
            [this, draw = gpu, eye, size = background.viewport](
                const Pass& data, FrameGraphPassResources& resources,
                RenderGraphExecutePassContext& execute)
            {
              if (!frame.active || !wrist->has_value())
                return;
              const auto image =
                  resources.get<RenderGraphImage>(data.timing).viewHandle;
              const DescriptorWrite texture{
                  .binding = 1,
                  .resource = DescriptorImageInfo{image, draw->sampler}};
              const auto set = draw->eyes[eye].timingSet;
              draw->device.UpdateDescriptorSet(set, std::span(&texture, 1));

              auto& cmd = *execute.commandList;
              cmd.PipelineBarrier(
                  {.memoryBarriers = std::array{MemoryBarrierDesc{
                       .srcStageMask = PipelineStage::ColorAttachmentOutput,
                       .srcAccessMask = PipelineAccess::ColorAttachmentWrite,
                       .dstStageMask = PipelineStage::ColorAttachmentOutput,
                       .dstAccessMask = {
                           PipelineAccess::ColorAttachmentRead,
                           PipelineAccess::ColorAttachmentWrite}}}});
              cmd.BeginRendering(
                  {.colorAttachment =
                       resources.get<RenderGraphImage>(data.color).viewHandle,
                   .width = size.width,
                   .height = size.height});
              cmd.BindPipeline(draw->timingPipeline);
              cmd.BindDescriptorSet(0, set);
              cmd.SetDrawIndex(static_cast<std::uint32_t>(cards.size()));
              cmd.Draw(PrimitiveTopology::TriangleList, 6, 0);
              cmd.EndRendering();
            })
        .color;
  }
#endif

private:
  static constexpr auto stencilFormat = ImageFormat::Depth24Stencil8;
  struct CardDraw
  {
    struct Eye
    {
      BufferHandle matrices;
      DescriptorSetHandle maskSet;
      std::array<DescriptorSetHandle, 2> compositeSets{};
#ifdef LIGHTHOUSE_IMGUI
      DescriptorSetHandle timingSet{};
#endif
    };

    explicit CardDraw(IRenderDevice& device) : device(device) {}
    ~CardDraw()
    {
      for (const auto& eye : eyes)
      {
        if (eye.maskSet)
          device.DestroyDescriptorSet(eye.maskSet);
        for (const auto set : eye.compositeSets)
          if (set) device.DestroyDescriptorSet(set);
#ifdef LIGHTHOUSE_IMGUI
        if (eye.timingSet)
          device.DestroyDescriptorSet(eye.timingSet);
#endif
        if (eye.matrices)
          device.DestroyBuffer(eye.matrices);
      }
      if (maskPipeline)
        device.DestroyPipeline(maskPipeline);
      if (compositePipeline)
        device.DestroyPipeline(compositePipeline);
#ifdef LIGHTHOUSE_IMGUI
      if (timingPipeline)
        device.DestroyPipeline(timingPipeline);
      if (timingVertex)
        device.DestroyModule(timingVertex);
      if (timingFragment)
        device.DestroyModule(timingFragment);
#endif
      if (maskLayout)
        device.DestroyPipelineLayout(maskLayout);
      if (compositeLayout)
        device.DestroyPipelineLayout(compositeLayout);
      if (maskSetLayout)
        device.DestroyDescriptorSetLayout(maskSetLayout);
      if (compositeSetLayout)
        device.DestroyDescriptorSetLayout(compositeSetLayout);
      if (sampler)
        device.DestroySampler(sampler);
      if (vertex)
        device.DestroyModule(vertex);
      if (maskFragment)
        device.DestroyModule(maskFragment);
      if (compositeFragment)
        device.DestroyModule(compositeFragment);
    }

    void Initialize(std::size_t eyeCount, [[maybe_unused]] bool showTiming)
    {
      const Extended::SlangSource source{
          "xr_card_composite",
          ExtendedEmbedded::ReadText("examples/xr/Composite.slang")};
      vertex = device.CreateShaderModule(
          Extended::CompileSlang(source, ShaderStage::Vertex, "CardVS"));
      maskFragment = device.CreateShaderModule(
          Extended::CompileSlang(source, ShaderStage::Fragment, "MaskPS"));
      compositeFragment = device.CreateShaderModule(
          Extended::CompileSlang(source, ShaderStage::Fragment, "CompositePS"));

      const auto matrices =
          DescriptorBindingDesc{.binding = 0,
                                .type = DescriptorType::UniformBuffer,
                                .stages = ShaderStageFlags::Vertex};
      maskSetLayout =
          device.CreateDescriptorSetLayout({.bindings = {matrices}});
      compositeSetLayout = device.CreateDescriptorSetLayout(
          {.bindings = {matrices,
                        {.binding = 1,
                         .type = DescriptorType::CombinedImageSampler,
                         .stages = ShaderStageFlags::Fragment}}});
      maskLayout = device.CreatePipelineLayout(
          {.sets = {maskSetLayout}, .drawIndex = true});
      compositeLayout = device.CreatePipelineLayout(
          {.sets = {compositeSetLayout}, .drawIndex = true});
      maskPipeline = device.CreatePipeline(
          {.vertexShader = vertex,
           .fragmentShader = maskFragment,
           .colorFormats = {ImageFormat::R8},
           .depthFormat = stencilFormat,
           .stencilFormat = stencilFormat,
           .layout = maskLayout,
           .depthStencil = {.depthTest = true,
                            .depthWrite = true,
                            .stencil = StencilMode::Write}});
      compositePipeline = device.CreatePipeline(
          {.vertexShader = vertex,
           .fragmentShader = compositeFragment,
           .colorFormats = {ImageFormat::RGBA8Srgb},
           .depthFormat = stencilFormat,
           .stencilFormat = stencilFormat,
           .layout = compositeLayout,
           .depthStencil = {.stencil = StencilMode::Equal}});
#ifdef LIGHTHOUSE_IMGUI
      if (showTiming)
      {
        // ImGui's native backends produce opposite texture orientations.
        bool flipTimingUV = false;
#ifdef LIGHTHOUSE_XR_RENDER_FEATURE_VULKAN
        flipTimingUV = dynamic_cast<VulkanRenderDevice*>(&device) != nullptr;
#endif
        timingVertex = device.CreateShaderModule(Extended::CompileSlang(
            source, ShaderStage::Vertex,
            flipTimingUV ? "TimingVSVulkan" : "TimingVSOpenGL"));
        timingFragment = device.CreateShaderModule(
            Extended::CompileSlang(source, ShaderStage::Fragment, "TimingPS"));
        timingPipeline =
            device.CreatePipeline({.vertexShader = timingVertex,
                                   .fragmentShader = timingFragment,
                                   .colorFormats = {ImageFormat::RGBA8Srgb},
                                   .layout = compositeLayout});
      }
#endif
      sampler = device.CreateSampler({});
      eyes.resize(eyeCount);
      for (auto& eye : eyes)
      {
        eye.matrices = device.CreateBuffer(
            {.size = sizeof(Mat4) * 4,
             .usage = BufferUsage::Uniform,
             .memory = {.requiredAccess =
                            MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
        eye.maskSet = device.CreateDescriptorSet({maskSetLayout});
        const DescriptorWrite matricesWrite{
            .resource = DescriptorBufferInfo{eye.matrices}};
        device.UpdateDescriptorSet(eye.maskSet, std::span(&matricesWrite, 1));
        for (auto& set : eye.compositeSets)
        {
          set = device.CreateDescriptorSet({compositeSetLayout});
          device.UpdateDescriptorSet(set, std::span(&matricesWrite, 1));
        }
#ifdef LIGHTHOUSE_IMGUI
        if (showTiming)
        {
          eye.timingSet = device.CreateDescriptorSet({compositeSetLayout});
          device.UpdateDescriptorSet(eye.timingSet,
                                     std::span(&matricesWrite, 1));
        }
#endif
      }
    }

    IRenderDevice& device;
    ShaderModuleHandle vertex, maskFragment, compositeFragment;
    DescriptorSetLayoutHandle maskSetLayout, compositeSetLayout;
    PipelineLayoutHandle maskLayout, compositeLayout;
    GraphicsPipelineHandle maskPipeline, compositePipeline;
#ifdef LIGHTHOUSE_IMGUI
    ShaderModuleHandle timingVertex{}, timingFragment{};
    GraphicsPipelineHandle timingPipeline{};
#endif
    SamplerHandle sampler;
    std::vector<Eye> eyes;
  };

  XRView& xr;
  const RenderViewFamily& frame;
  const std::array<Mat4, 3>& cards;
  const std::optional<Mat4>* wrist;
  std::shared_ptr<CardDraw> gpu;
  std::vector<RenderGraphResource> stencil;
};

// The example's interaction meshes are fixed. Only their transform data
// changes.
class TrackedObjectsView final : public IMeshView
{
public:
  ~TrackedObjectsView() override
  {
    if (buffer)
      device->DestroyBuffer(buffer);
  }

  void SetScene(IRenderDevice& renderDevice, const Scene& objects) override
  {
    if (scene)
      throw std::logic_error("Tracked objects are initialized once");
    geometry.SetScene(renderDevice, objects);
    scene = objects;
    device = &renderDevice;
  }

  std::span<const MeshPage> BuildGraph(RenderGraph& graph) override
  {
    const auto pages = geometry.BuildGraph(graph);
    if (pages.empty())
      return {};
    if (pages.size() != 1 ||
        pages.front().instanceCount != pages.front().draws.size())
      throw std::logic_error("Tracked objects require a single mesh page with "
                             "one instance per draw");

    page = pages.front();
    if (!buffer)
    {
      const auto& registry = scene->Registry();
      std::map<std::uint64_t, entt::entity> entityByMaterial;
      for (const auto entity : registry.view<MeshRender, Transform>())
      {
        const auto& mesh = registry.get<MeshRender>(entity);
        if (mesh.visible && mesh.mesh)
        {
          // Each marker and card has a material handle unique to that object.
          if (!mesh.material ||
              !entityByMaterial.emplace(mesh.material.GetID(), entity).second)
            throw std::logic_error(
                "Each tracked object requires a unique material handle");
          if (registry.get<Transform>(entity).HasParent())
            throw std::logic_error(
                "Tracked objects require world-space transforms");
        }
      }
      for (const auto& draw : page.draws)
        entities.push_back(entityByMaterial.at(draw.material.GetID()));
      matrices.resize(entities.size());
      const auto data = GatherTransforms();
      buffer = device->CreateBuffer(
          {.size = data.size(),
           .usage = BufferUsage::Storage,
           .initialData = data,
           .memory = {.requiredAccess =
                          MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
    }

    // SceneMeshView's instance record indexes its transform by draw order.
    // Keep the original geometry and instance table, backed by writable poses.
    page.transforms = graph.Import(
        "Tracked object transforms",
        ImportedRenderGraphBuffer::Desc{.size = matrices.size() * sizeof(Mat4),
                                        .usage = BufferUsage::Storage},
        ImportedRenderGraphBuffer{buffer});
    return {&page, 1};
  }

  void UpdateTransforms()
  {
    if (!buffer)
      return;
    const auto data = GatherTransforms();
    auto mapped = device->MapMemory(buffer);
    std::memcpy(mapped.data(), data.data(), data.size());
    device->FlushMappedMemoryRange(buffer, 0, data.size());
    device->UnmapMemory(buffer);
  }

private:
  std::span<const std::byte> GatherTransforms()
  {
    const auto& registry = scene->Registry();
    for (std::size_t i = 0; i < entities.size(); ++i)
      matrices[i] = registry.get<Transform>(entities[i]).GetMatrix();
    return std::as_bytes(std::span(matrices));
  }

  SceneMeshView geometry;
  std::optional<Scene> scene;
  IRenderDevice* device{};
  BufferHandle buffer{};
  MeshPage page;
  std::vector<entt::entity> entities;
  std::vector<Mat4> matrices;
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

  Vec3 TrackingOrigin() const
  {
    return worldOffset + Vec3(0, eyeHeight, 0);
  }

  void UpdateLocomotion(const Quat& orientation, float deltaTime)
  {
    const auto direction = orientation * Vec3(0, 0, -1);
    const Vec3 horizontal{direction.x, 0, direction.z};
    if (glm::dot(horizontal, horizontal) > 0.0001f)
      walkForward = glm::normalize(horizontal);

    if (!move->IsActive() || !std::isfinite(deltaTime) || deltaTime <= 0)
      return;
    const auto stick = move->GetAxis2D();
    const auto magnitude = glm::length(stick);
    if (!std::isfinite(magnitude) || magnitude <= stickDeadZone)
      return;

    const auto strength = (std::min(magnitude, 1.0f) - stickDeadZone) / (1.0f - stickDeadZone);
    const auto right = glm::cross(walkForward, Vec3(0, 1, 0));
    worldOffset += (right * stick.x + walkForward * stick.y) *
                   (walkSpeed * strength * std::min(deltaTime, 0.05f) / magnitude);
  }

#ifdef LIGHTHOUSE_IMGUI
  void UpdateWristPanel(const XRView& xr,
                        std::span<const XRProjectionView> eyes)
  {
    wristPose.reset();
    if (eyes.empty() || !hands[0].grip->IsActive())
      return;
    const auto& grip = hands[0].grip->GetPose();
    if (!grip.positionValid || !grip.orientationValid ||
        grip.timestamp != xr.PredictedDisplayTime() ||
        grip.space != xr.ReferenceSpace())
      return;

    const auto& eye = eyes.front().projection.pose;
    const Vec3 head =
        (eye.position + eyes.back().projection.pose.position) * 0.5f;
    // The grip pose puts the panel just behind and above the controller.
    const Vec3 center =
        grip.position + grip.orientation * Vec3(0, 0.055f, 0.08f);
    const Vec3 toHead = head - center;
    if (glm::dot(toHead, toHead) < 0.01f)
      return;
    const Vec3 normal = glm::normalize(toHead);
    Vec3 right = glm::cross(eye.orientation * Vec3(0, 1, 0), normal);
    if (glm::dot(right, right) < 0.0001f)
    {
      const Vec3 eyeRight = eye.orientation * Vec3(1, 0, 0);
      right = eyeRight - normal * glm::dot(eyeRight, normal);
    }
    right = glm::normalize(right);
    const Vec3 up = glm::cross(normal, right);
    const Vec3 world = center + TrackingOrigin();
    wristPose = Mat4(Vec4(right * 0.23f, 0), Vec4(up * 0.104f, 0),
                     Vec4(normal, 0), Vec4(world, 1));
  }

  void DrawWristTiming(const XRView& xr) const
  {
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20, 14});
    ImGui::Begin("Wrist timing", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoSavedSettings);
    ImGui::SetWindowFontScale(1.8f);
    ImGui::TextUnformatted("XR Frame Timing");
    ImGui::Separator();
    if (smoothFrameMs > 0)
      ImGui::Text("%.0f FPS", 1000.f / smoothFrameMs);
    else
      ImGui::TextUnformatted("-- FPS");
    ImGui::Text("Frame interval   %.2f ms", frameMs);
    ImGui::Text("Render call      %.2f ms", renderMs);
    const std::chrono::duration<float, std::milli> period =
        xr.PredictedDisplayPeriod();
    if (period.count() > 0)
      ImGui::Text("XR display       %.2f ms", period.count());
    ImGui::End();
    ImGui::PopStyleVar();
  }

  std::optional<Mat4> wristPose;
  float frameMs{};
  float smoothFrameMs{};
  float renderMs{};
#endif

  void CreateInteractionEntities()
  {
    Mesh3D cube;
    for (const auto& position : std::array<Vec3, 8>{Vec3{-.5f, -.5f, -.5f},
                                                    {.5f, -.5f, -.5f},
                                                    {.5f, .5f, -.5f},
                                                    {-.5f, .5f, -.5f},
                                                    {-.5f, -.5f, .5f},
                                                    {.5f, -.5f, .5f},
                                                    {.5f, .5f, .5f},
                                                    {-.5f, .5f, .5f}})
      cube.vertices.push_back({.position = position});
    cube.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                    1, 2, 6, 1, 6, 5, 2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7};
    const auto cubeModel = ModelResource::FromData(std::move(cube));
    hands[0].marker = Add("Left controller", cubeModel, {40, 170, 255});
    hands[1].marker = Add("Right controller", cubeModel, {255, 155, 50});
    for (auto& hand : hands)
      hand.marker.Get<Transform>().SetScale(Vec3(0));

    Mesh3D rectangle;
    rectangle.vertices = {{.position = {-.5f, -.5f, 0}},
                          {.position = {.5f, -.5f, 0}},
                          {.position = {.5f, .5f, 0}},
                          {.position = {-.5f, .5f, 0}}};
    rectangle.indices = {0, 1, 2, 0, 2, 3};
    const auto panel = ModelResource::FromData(std::move(rectangle));
    panels = {Add("Left panel", panel, {236, 74, 95}),
              Add("Middle panel", panel, {87, 211, 151}),
              Add("Right panel", panel, {154, 115, 255})};
    for (auto& entity : panels)
      entity.Get<Transform>().SetScale(Vec3(0));
  }

  void UpdateInteraction(const XRView& xr,
                         std::span<const XRProjectionView> eyes)
  {
    if (!placed)
      PlacePanels(eyes);

    const auto current = [&](const InputPose& pose)
    {
      return pose.positionValid && pose.orientationValid &&
             pose.timestamp == xr.PredictedDisplayTime() &&
             pose.space == xr.ReferenceSpace();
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
          marker.SetScale(Vec3(0));
        hand.held.reset();
        continue;
      }

      const Vec3 position = grip.position + TrackingOrigin();
      if (marker.GetPos() != position || marker.GetRot() != grip.orientation ||
          marker.GetScale() != Vec3(0.075f))
      {
        marker.SetPos(position);
        marker.SetRot(grip.orientation);
        marker.SetScale(Vec3(0.075f));
      }
      const Mat4 gripMatrix =
          glm::translate(Mat4(1), position) * glm::mat4_cast(grip.orientation);

      if (!pressed)
        hand.held.reset();
      if (newPress)
      {
        const auto& aim = hand.aim->GetPose();
        const auto& ray = current(aim) ? aim : grip;
        hand.held = PickPanel(ray.position + TrackingOrigin(),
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
          panel.SetMatrix(pose);
      }
    }
  }

  Entity Add(const char* name, ModelHandle model,
             std::array<unsigned char, 3> color)
  {
    const auto toLinear = [](unsigned char channel)
    {
      const float srgb = channel / 255.f;
      return srgb <= 0.04045f ? srgb / 12.92f
                              : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
    };
    auto material = MaterialResource::FromData(
        {.baseColorFactor = {toLinear(color[0]), toLinear(color[1]),
                             toLinear(color[2]), 1.f}});
    auto entity = objects.CreateEntity(name);
    entity.Add<Transform>();
    entity.Add<MeshRender>(std::move(model), std::move(material));
    return entity;
  }

  void PlacePanels(std::span<const XRProjectionView> eyes)
  {
    const auto& head = eyes.front().projection.pose;
    const Vec3 position =
        (head.position + eyes.back().projection.pose.position) * 0.5f;
    Vec3 forward = head.orientation * Vec3(0, 0, -1);
    forward.y = 0;
    forward = glm::dot(forward, forward) > 0.0001f ? glm::normalize(forward)
                                                   : Vec3(0, 0, -1);
    const Vec3 right = glm::cross(forward, Vec3(0, 1, 0));
    for (std::size_t i = 0; i < panels.size(); ++i)
    {
      const auto center = position + TrackingOrigin() + Vec3(0, -0.22f, 0) +
                          forward * 0.8f +
                          right * (static_cast<float>(i) - 1) * 0.4f;
      panels[i].Get<Transform>().SetMatrix(
          Mat4(Vec4(right * 0.32f, 0), Vec4(0, 0.23f, 0, 0), Vec4(-forward, 0),
               Vec4(center, 1)));
    }
    placed = true;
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
  TrackedObjectsView* interactionMeshes{};
  std::shared_ptr<InputAction> move;
  Vec3 worldOffset{0};
  Vec3 walkForward{0, 0, -1};
  float frameDelta{};
  bool placed{};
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
              << "\nOrientation tracking: " << std::boolalpha
              << system.orientationTracking
              << "\nPosition tracking: " << system.positionTracking
              << "\nMax swapchain: " << system.maxSwapchainWidth << 'x'
              << system.maxSwapchainHeight
              << "\nMax layers: " << system.maxLayerCount << '\n';

    auto& composer = GetComposer();
    auto session = display->CreateSession(*composer.GetRenderDevice());
    for (const auto& target : session->Targets())
      std::cout << "XR target: " << target.width << 'x' << target.height
                << ", format " << static_cast<int>(target.format) << '\n';

    auto* xr = composer.GetView<XRView>(
        composer.CreateView<XRView>(std::move(session)));
    auto* window = composer.GetView<WindowView>(
        composer.CreateWindowView({.title = "XRRenderFeatures"}));
     /* auto scene = Resource::LoadScene(
         std::filesystem::path(LIGHTHOUSE_XR_RENDER_FEATURE_ASSET_ROOT) /
       "Sponza" / "Sponza.gltf") .GetDefaultScene();  */

     auto scene =
        Resource::LoadScene(
            "/home/camila/Downloads/sponza/main_sponza/NewSponza_Main_glTF_003.gltf",
            SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene(); 
auto curtains =
        Resource::LoadScene(
            "/home/camila/Downloads/sponza/pkg_a_curtains/NewSponza_Curtains_glTF.gltf",
            SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene(); 
            auto ivy =
        Resource::LoadScene(
            "/home/camila/Downloads/sponza/pkg_b_ivy/NewSponza_IvyGrowth_glTF.gltf",
            SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene(); 
            auto trees =
        Resource::LoadScene(
            "/home/camila/Downloads/sponza/pkg_c_trees/NewSponza_CypressTree_glTF.gltf",
            SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 256}})
            .GetDefaultScene(); 

           
            scene.Import(curtains);
            scene.Import(ivy);
            scene.Import(trees);
    auto origin = scene.CreateEntity("Courtyard origin");
    auto& root = origin.Add<Transform>();
    // Center of the courtyard opening at floor height, after the glTF node
    // scale.
    root.SetPos({0.520f, 0.020f, 0.285f});
    auto transforms = scene.Registry().view<Transform>();
    for (auto entity : transforms)
    {
      auto& transform = transforms.get<Transform>(entity);
      if (entity != origin.ID() && !transform.HasParent())
        transform.SetParent(origin.ID());
    }

    const auto lights = scene.Registry().view<Light>();
    if (std::none_of(lights.begin(), lights.end(), [&](auto entity)
        { const auto& light = lights.get<Light>(entity); return light.enabled && light.intensity > 0; }))
    {
      auto key = scene.CreateEntity("Forward card key light");
      key.Add<Transform>().SetRotEuler({-.65f, -.45f, 0});
      key.Add<Light>().intensity = 3.0f;
      auto fill = scene.CreateEntity("Forward card fill light");
      fill.Add<Transform>().SetRotEuler({-.4f, 2.35f, 0});
      fill.Add<Light>().intensity = 0.8f;
    }

    auto& wireframe = GetRenderer().CreateGraphOutputView();
    auto& forward = GetRenderer().CreateGraphOutputView();
    auto& unlit = GetRenderer().CreateGraphOutputView();
    auto& device = *composer.GetRenderDevice();
    auto unlitProvider = std::make_shared<SceneProvider>(device);
    auto wireProvider = std::make_shared<SceneProvider>(device);
    auto courtyardMeshes = std::make_shared<SceneMeshView>(true);
    wireProvider->AddProvider(courtyardMeshes);
    unlitProvider->AddProvider(courtyardMeshes);
    auto forwardProvider = std::make_shared<SceneProvider>(device);
    forwardProvider->AddProvider(courtyardMeshes);
    auto& forwardLights = forwardProvider->AddProvider<SceneLightView>();
    const auto input = GetInputSystem().CreateActionSet("Controller panels");
    CreateInteractionEntities();
    for (std::size_t i = 0; i < hands.size(); ++i)
    {
      const std::string side = i == 0 ? "Left " : "Right ";
      auto& hand = hands[i];
      hand.grip = input->AddAction(side + "grip", InputActionType::Pose);
      hand.aim = input->AddAction(side + "aim", InputActionType::Pose);
      hand.trigger =
          input->AddAction(side + "trigger", InputActionType::Axis1D);
      if (controllers[i])
      {
        hand.grip->Bind(controllers[i],
                        InputControl::Pose(XRControl::GripPose));
        hand.aim->Bind(controllers[i], InputControl::Pose(XRControl::AimPose));
        hand.trigger->Bind(controllers[i],
                           InputControl::Axis(XRControl::Trigger));
      }
    }
    move = input->AddAction("Left thumbstick movement", InputActionType::Axis2D);
    if (controllers[0])
      move->Bind(controllers[0], InputControl::Axis2D(XRControl::Thumbstick));
    input->SetEnabled(true);
    courtyardMeshes->SetScene(device, scene);
    forwardLights.SetScene(device, scene);
    interactionMeshes = &unlitProvider->AddProvider<TrackedObjectsView>();
    interactionMeshes->SetScene(device, objects);
    wireframe.SetRenderFeature<WireframeRenderFeature>(std::move(wireProvider));
    unlit.SetRenderFeature<UnlitRenderFeature>(std::move(unlitProvider));
    forward.SetRenderFeature<ForwardRenderFeature>(std::move(forwardProvider));

    wireframe.SetViewFamily(
        [this, xr]
        {
          RenderViewFamily family;
          family.grouping = RenderViewGrouping::Stereo;
          const auto targets = xr->Targets();
          const auto projections = xr->GetProjectionViews();
          family.active =
              !projections.empty() && projections.size() == targets.size();
          if (family.active)
          {
            GetInputSystem().Update();
            const auto& head = projections.front().projection.pose;
            if (head.orientationValid)
              UpdateLocomotion(head.orientation, frameDelta);
            frameDelta = 0;
            UpdateInteraction(*xr, projections);
            // PrepareFrame runs after the composer retires the previous frame.
            interactionMeshes->UpdateTransforms();
            for (std::size_t i = 0; i < panels.size(); ++i)
              cardTransforms[i] = panels[i].Get<Transform>().GetMatrix();
          }
#ifdef LIGHTHOUSE_IMGUI
          UpdateWristPanel(*xr, family.active
                                    ? projections
                                    : std::span<const XRProjectionView>{});
#endif
          for (std::size_t i = 0; i < targets.size(); ++i)
          {
            RenderViewData view{
                .id = i + 1,
                .resolution = {targets[i].width, targets[i].height},
                .role = i == 0 ? RenderViewRole::LeftEye
                               : RenderViewRole::RightEye};
            if (family.active)
            {
              const auto& eye = projections[i].projection;
              // OpenXR LOCAL starts at head height. Place it above the
              // courtyard floor.
              const auto origin = TrackingOrigin();
              view.view = eye.GetViewMatrix() * glm::translate(Mat4(1), -origin);
              view.cameraPosition = eye.pose.position + origin;
              view.projection = eye.GetProjectionMatrix(0.05f, 100.f);
            }
            family.views.push_back(view);
          }
          frameViews = std::move(family);
          return frameViews;
        });
    unlit.SetViewFamily([this] { return frameViews; });
    forward.SetViewFamily([this] { return frameViews; });
    const std::optional<Mat4>* wrist = nullptr;
#ifdef LIGHTHOUSE_IMGUI
    ImGuiRenderTargetView* timing = nullptr;
    if (controllers[0])
    {
      timing = composer.GetView<ImGuiRenderTargetView>(
          composer.CreateView<ImGuiRenderTargetView>(
              ImGuiRenderTargetDesc{.resolution = {512, 232}},
              [this, xr] { DrawWristTiming(*xr); }));
      wrist = &wristPose;
    }
#endif
    auto* masks =
        composer.GetView<CardStencilView>(composer.CreateView<CardStencilView>(
            *xr, frameViews, cardTransforms, wrist));

    composer.AddLambdaTechnique(
        [xr, window, masks, &wireframe, &unlit, &forward
#ifdef LIGHTHOUSE_IMGUI
         ,
         timing
#endif
    ](TechniqueBuildContext& context)
        {
          auto colors =
              unlit.GetResult().outputs.at(UnlitRenderFeature::ColorOutput);
          const auto& wireColors = wireframe.GetResult().outputs.at(
              WireframeRenderFeature::ColorOutput);
          const auto& forwardColors = forward.GetResult().outputs.at(ForwardRenderFeature::ColorOutput);
          for (std::size_t i = 0; i < colors.size(); ++i)
          {
            colors[i].image = masks->Composite(context.graph, i, colors[i],
                                               wireColors[i].image, 0);
            colors[i].image = masks->Composite(context.graph, i, colors[i],
                                               forwardColors[i].image, 1);
#ifdef LIGHTHOUSE_IMGUI
            if (timing)
              colors[i].image = masks->CompositeTiming(
                  context.graph, i, colors[i], timing->GetRenderTarget());
#endif
          }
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
                pass.window =
                    builder.Write(window->GetAcquiredImageAsRGResource());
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
                  const auto& src =
                      resources.get<RenderGraphImage>(color.image);
                  auto& commands = *execute.commandList;
                  TransitionImage(commands, src.handle, src.layout,
                                  ImageLayout::TransferSource, src.subresource);
                  TransitionImage(commands, dst.currentImage, dst.layout,
                                  ImageLayout::TransferDestination);
                  commands.BlitImage(
                      src.handle, dst.currentImage,
                      {.srcOffsets = {UVec3(0),
                                      UVec3(color.viewport.width,
                                            color.viewport.height, 1)},
                       .dstOffsets = {UVec3(0), UVec3(size, 1)}},
                      ImageFilter::Nearest);
                };

                for (std::size_t i = 0; i < pass.eyes.size(); ++i)
                  blit(pass.colors[i], pass.eyes[i],
                       {pass.colors[i].viewport.width,
                        pass.colors[i].viewport.height});
                if (!pass.colors.empty())
                {
                  const auto size = window->GetWindow()->GetFramebufferSize();
                  blit(pass.colors.front(), pass.window,
                       {size.width, size.height});
                }
              });
        });
    composer.Compile();
  }

public:
  void OnUpdate(float deltaTime) override
  {
    frameDelta = deltaTime;
    auto& composer = GetComposer();
#ifdef LIGHTHOUSE_IMGUI
    if (deltaTime > 0.001f && std::isfinite(deltaTime))
    {
      frameMs = deltaTime * 1000.f;
      smoothFrameMs = smoothFrameMs > 0
                          ? std::lerp(smoothFrameMs, frameMs,
                                      std::min(deltaTime * 6.f, 1.f))
                          : frameMs;
    }
    const auto renderStart = std::chrono::steady_clock::now();
#endif
    composer.Render();
#ifdef LIGHTHOUSE_IMGUI
    renderMs = std::chrono::duration<float, std::milli>(
                   std::chrono::steady_clock::now() - renderStart)
                   .count();
#endif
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
  config.name = "XRRenderFeatures";
  config.AddIOBackend<GLFWBackend>();
  config.AddIOBackend<OpenXRBackend>();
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
