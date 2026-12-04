#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Backends/IO/OpenXR/OpenXRBackend.hpp>
#include <Lighthouse/Engine/Assets/ShaderCompiler.hpp>
#include <Lighthouse/Engine/Core/Application.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Extended/Rendering/Bloom.hpp>
#include <Lighthouse/Extended/Rendering/EnvironmentProviders.hpp>
#include <Lighthouse/Extended/Rendering/ForwardRendering.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/SceneProvider.hpp>
#include <Lighthouse/Extended/Resources/Resources.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#ifdef LIGHTHOUSE_XR_EXTENDED_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif // LIGHTHOUSE_XR_EXTENDED_VULKAN
#ifdef LIGHTHOUSE_XR_EXTENDED_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif // LIGHTHOUSE_XR_EXTENDED_OPENGL
#include <csignal>
#include <cstring>
#include <filesystem>
#include <map>
#include <thread>

namespace
{
using namespace Lighthouse;
volatile std::sig_atomic_t closeRequested{};
bool useMultiview = true;
unsigned frameLimit{};
std::filesystem::path assets = LIGHTHOUSE_XR_EXTENDED_ASSET_ROOT;

// Copies already tone-mapped, sampled sRGB eye images. The mirror and left eye
// consume the same source, without requiring sampled OpenXR swapchain images.
class Presenter
{
  IRenderDevice& device;
  bool flip;
  ShaderModuleHandle vertex;
  DescriptorSetLayoutHandle setLayout;
  PipelineLayoutHandle layout;
  SamplerHandle sampler;
  struct Pipeline
  {
    ShaderModuleHandle fragment;
    GraphicsPipelineHandle pipeline;
  };
  std::map<ImageFormat, Pipeline> pipelines;
  struct Binding
  {
    BufferHandle buffer;
    DescriptorSetHandle set;
  };
  std::vector<Binding> bindings;

public:
  Presenter(IRenderDevice& device, bool flip) : device(device), flip(flip)
  {
    vertex = device.CreateShaderModule(
        ShaderCompiler::Compile(R"(#version 450
layout(set=0,binding=1) uniform Transform { mat4 matrix; } transform;
layout(location=0) out vec2 uv;
void main() {
 const vec2 corners[6]=vec2[6](vec2(0,0),vec2(1,0),vec2(0,1),vec2(0,1),vec2(1,0),vec2(1,1));
 vec2 p=corners[gl_VertexIndex];
 gl_Position=transform.matrix*vec4(p*2.0-1.0,0,1);
 uv=p;
})",
                                {.stage = ShaderStage::Vertex}));
    setLayout = device.CreateDescriptorSetLayout(
        {.bindings = {{.binding = 0,
                       .type = DescriptorType::CombinedImageSampler,
                       .stages = ShaderStageFlags::Fragment},
                      {.binding = 1,
                       .type = DescriptorType::UniformBuffer,
                       .stages = ShaderStageFlags::Vertex}}});
    layout = device.CreatePipelineLayout({.sets = {setLayout}});
    sampler =
        device.CreateSampler({.addressU = SamplerAddressMode::ClampToEdge,
                              .addressV = SamplerAddressMode::ClampToEdge});
    for (int i = 0; i < 3; ++i)
    {
      auto buffer = device.CreateBuffer(
          {.size = sizeof(Mat4),
           .usage = BufferUsage::Uniform,
           .memory = {.requiredAccess =
                          MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
      bindings.push_back(
          {buffer, device.CreateDescriptorSet({.layout = setLayout})});
    }
  }
  ~Presenter()
  {
    for (auto b : bindings)
    {
      device.DestroyDescriptorSet(b.set);
      device.DestroyBuffer(b.buffer);
    }
    for (auto [format, p] : pipelines)
    {
      device.DestroyPipeline(p.pipeline);
      device.DestroyModule(p.fragment);
    }
    device.DestroySampler(sampler);
    device.DestroyPipelineLayout(layout);
    device.DestroyDescriptorSetLayout(setLayout);
    device.DestroyModule(vertex);
  }
  void Prepare(ImageFormat format)
  {
    if (pipelines.contains(format))
      return;
    const bool srgb =
        format == ImageFormat::RGBA8Srgb || format == ImageFormat::BGRA8Srgb;
    const std::string source = std::string("#version 450\n") +
                               (flip ? "#define FLIP_Y\n" : "") +
                               (srgb ? "#define SRGB_ATTACHMENT\n" : "") + R"(
layout(set=0,binding=0) uniform sampler2D eye;
layout(location=0) in vec2 uv;
layout(location=0) out vec4 color;
void main() {
 vec2 p=uv;
#ifdef FLIP_Y
 p.y=1-p.y;
#endif
 vec4 value=texture(eye,p);
#ifndef SRGB_ATTACHMENT
 value.rgb=mix(12.92*value.rgb,1.055*pow(max(value.rgb,vec3(0)),vec3(1.0/2.4))-0.055,greaterThan(value.rgb,vec3(0.0031308)));
#endif
 color=value;
})";
    auto fragment = device.CreateShaderModule(
        ShaderCompiler::Compile(source, {.stage = ShaderStage::Fragment}));
    auto pipeline = device.CreatePipeline({.vertexShader = vertex,
                                           .fragmentShader = fragment,
                                           .colorFormats = {format},
                                           .layout = layout});
    pipelines.emplace(format, Pipeline{fragment, pipeline});
  }
  void Draw(IRenderCommandList& commands, ImageViewHandle input,
            ImageViewHandle output, ImageFormat format, FramebufferSize size,
            const Mat4& matrix, std::size_t index, bool active)
  {
    const auto binding = bindings.at(index);
    const std::array writes{
        DescriptorWrite{.binding = 0,
                        .resource = DescriptorImageInfo{input, sampler}},
        DescriptorWrite{.binding = 1,
                        .resource = DescriptorBufferInfo{binding.buffer}}};
    device.UpdateDescriptorSet(binding.set, writes);
    auto mapped = device.MapMemory(binding.buffer);
    std::memcpy(mapped.data(), &matrix, sizeof(matrix));
    device.FlushMappedMemoryRange(binding.buffer, 0, sizeof(matrix));
    device.UnmapMemory(binding.buffer);
    commands.PipelineBarrier(
        {.memoryBarriers = std::array{MemoryBarrierDesc{
             .srcStageMask = PipelineStage::ColorAttachmentOutput,
             .srcAccessMask = PipelineAccess::ColorAttachmentWrite,
             .dstStageMask = {PipelineStage::FragmentShader,
                              PipelineStage::ColorAttachmentOutput},
             .dstAccessMask = {PipelineAccess::ShaderSampledRead,
                               PipelineAccess::ColorAttachmentWrite}}}});
    commands.BeginRendering({.colorAttachment = output,
                             .clearColor = true,
                             .width = size.width,
                             .height = size.height});
    if (active)
    {
      commands.BindPipeline(pipelines.at(format).pipeline);
      commands.BindDescriptorSet(0, binding.set);
      commands.Draw(PrimitiveTopology::TriangleList, 6, 0);
    }
    commands.EndRendering();
  }
};

class XRExtendedBase final : public IApplication
{
  XRView* xr{};
  WindowView* window{};
  Renderer* renderer{};
  TechniqueRef<Renderer> technique;
  RenderFeatureView* sceneView{};
  std::unique_ptr<Scene> scene;
  std::shared_ptr<SceneRenderStore> store;
  Entity leftRig, rightLight;
  std::vector<entt::entity> helmetMeshes;
  std::shared_ptr<InputActionSet> tracking;
  std::shared_ptr<InputAction> leftGrip, rightGrip;
  std::unique_ptr<Presenter> presenter;
  unsigned submitted{};
  bool reportedTracking{};

public:
  ~XRExtendedBase() override
  {
    GetRenderer().GetRenderGraph().Drain();
    GetRenderer().GetRenderGraph().Clear();
    GetRenderer().RemoveTechnique(technique);
    if (tracking)
      GetInputSystem().RemoveActionSet(tracking);
  }
  void OnStart() override
  {
    auto& composer = GetRenderer();
    auto& device = *composer.GetRenderDevice();
    std::shared_ptr<IInputDevice> left, right;
    for (const auto& info : GetIOSystem().EnumerateInputDevices())
    {
      if (!HasCapability(info.capabilities,
                         IODeviceCapability::SpatialTracking))
        continue;
      auto opened = GetIOSystem().OpenDevice(info.id);
      if (info.role == "left_hand")
        left = std::dynamic_pointer_cast<IInputDevice>(opened);
      if (info.role == "right_hand")
        right = std::dynamic_pointer_cast<IInputDevice>(opened);
      if (!xr)
        if (auto display = std::dynamic_pointer_cast<IXRDisplayDevice>(opened))
        {
          auto handle =
              composer.CreateView<XRView>(display->CreateSession(device));
          xr = composer.GetView<XRView>(handle);
        }
    }
    if (!xr || xr->Targets().size() != 2)
      throw std::runtime_error("XRExtendedBase requires a stereo XR display");
    tracking = GetInputSystem().CreateActionSet("XR scene tracking");
    leftGrip = tracking->AddAction("Left grip", InputActionType::Pose);
    rightGrip = tracking->AddAction("Right grip", InputActionType::Pose);
    if (left)
      leftGrip->Bind(left, InputControl::Pose(XRControl::GripPose));
    if (right)
      rightGrip->Bind(right, InputControl::Pose(XRControl::GripPose));
    tracking->SetEnabled(true);
    const auto handle = composer.CreateWindowView(
        {.title = "XRExtendedBase - left eye", .width = 1100, .height = 800},
        {.vsync = false});
    window = composer.GetView<WindowView>(handle);
    scene = std::make_unique<Scene>(
        Resource::LoadScene(assets / "DamagedHelmet.gltf").GetDefaultScene());
    std::vector<entt::entity> roots;
    for (auto entity : scene->Registry().view<Transform>())
      if (!scene->Registry().get<Transform>(entity).HasParent())
        roots.push_back(entity);
    for (auto entity : scene->Registry().view<MeshRender>())
    {
      helmetMeshes.push_back(entity);
      scene->Registry().get<MeshRender>(entity).visible = false;
    }
    leftRig = scene->CreateEntity("Left controller helmet");
    leftRig.Add<Transform>().SetScale(Vec3(.15f));
    for (auto root : roots)
      scene->Registry().get<Transform>(root).SetParent(leftRig.ID());
    auto addLight =
        [&](const char* name, Vec3 rotation, Vec3 color, float intensity)
    {
      auto entity = scene->CreateEntity(name);
      entity.Add<Transform>().SetRotEuler(glm::radians(rotation));
      auto& light = entity.Add<Light>();
      light.color = color;
      light.intensity = intensity;
    };
    // Same directional lighting and environment as RenderFeatures' forward
    // scene.
    addLight("Key light", {-25, -30, 0}, {1, .92f, .82f}, 12);
    addLight("Fill light", {10, 45, 0}, {.65f, .8f, 1}, 1.5f);
    addLight("Rim light", {-15, 150, 0}, {1, .85f, .65f}, 9);
    rightLight = scene->CreateEntity("Right controller light");
    rightLight.Add<Transform>();
    auto& light = rightLight.Add<Light>();
    light.type = LightType::Point;
    light.color = {1, .95f, .85f};
    light.intensity = 1.5f;
    light.range = 3;
    light.enabled = false;
    store = std::make_shared<SceneRenderStore>(*scene);
    technique = composer.AddTechnique<Renderer>(&composer);
    renderer = composer.GetTechnique<Renderer>(technique);
    auto output = std::make_shared<GraphRenderOutput>(
        [](TechniqueBuildContext& ctx, const RenderViewFamily& family)
        {
          struct Data
          {
            std::vector<RenderGraphResource> images;
          };
          const auto& allocation = ctx.graph.AddPass<Data>(
              "XR resolved eye images",
              [&family](RenderGraph::Builder& builder, Data& data)
              {
                for (const auto& eye : family.views)
                  data.images.push_back(
                      builder.Write(builder.Create<RenderGraphImage>(
                          "XR resolved eye",
                          {.width = eye.resolution.x,
                           .height = eye.resolution.y,
                           .format = ImageFormat::RGBA8Srgb,
                           .usage = {ImageUsage::Sampled,
                                     ImageUsage::ColorAttachment}})));
              },
              [sizes = family.views](const Data& data,
                                     FrameGraphPassResources& resources,
                                     RenderGraphExecutePassContext& execute)
              {
                for (std::size_t i = 0; i < data.images.size(); ++i)
                {
                  execute.commandList->BeginRendering(
                      {.colorAttachment =
                           resources.get<RenderGraphImage>(data.images[i])
                               .viewHandle,
                       .clearColor = true,
                       .width = sizes[i].resolution.x,
                       .height = sizes[i].resolution.y});
                  execute.commandList->EndRendering();
                }
              });
          RenderOutputTargets targets;
          for (std::size_t i = 0; i < family.views.size(); ++i)
          {
            const auto& eye = family.views[i];
            targets.push_back({eye.id,
                               allocation.images[i],
                               0,
                               0,
                               {0, 0, eye.resolution.x, eye.resolution.y},
                               ImageFormat::RGBA8Srgb,
                               RenderColorEncoding::SRGB});
          }
          return targets;
        });
    sceneView = &renderer->CreateView(output);
    sceneView->SetViewSource([this] { return SampleFrame(); });
    auto& forward = sceneView->SetRenderFeature<ForwardRenderFeature>();
    forward.SetMultiviewEnabled(useMultiview);
    forward.AddProvider<SceneProvider>(store);
    forward.SetLighting<DefaultForwardLightingProvider>(store);
    auto environment = std::make_shared<HDRIEnvironment>(Resource::LoadImage(
        assets / "hayloft_2k.hdr",
        ImageLoadOptions{.mipPolicy = MipPolicy::Generate}));
    forward.SetEnvironmentProvider<EnvironmentProvider>(
        std::make_shared<HDRISkyProvider>(environment));
    HDRIIndirectLightingOptions ibl;
    ibl.mode = IrradianceMode::Compute;
    forward.SetIndirectLightingProvider<HDRIIndirectLightingProvider>(
        environment, ibl);
    /* forward.AddForwardPostProcess<Bloom>(BloomSettings{
        .Threshold = 1, .SoftKnee = .5f, .Intensity = .35f, .MipCount = 6}); */
    presenter = std::make_unique<Presenter>(
        device, GetGraphicsBackend()->Name() == "Vulkan");
    presenter->Prepare(window->GetSwapchainInfo().imageFormat);
    for (const auto& target : xr->Targets())
      presenter->Prepare(target.format);
    composer.AddLambdaTechnique([this](TechniqueBuildContext& ctx)
                                { BuildPresentation(ctx); });
    renderer->Update(0);
    composer.Compile();
    const auto graph = composer.GetRenderGraph().Dot();
    spdlog::info("XRExtendedBase: {}",
                 graph.find("Forward multiview scene geometry") !=
                         std::string::npos
                     ? "Vulkan multiview opaque geometry"
                     : "per-eye forward fallback");
  }

private:
  bool Current(const InputPose& pose) const
  {
    return pose.positionValid && pose.orientationValid &&
           pose.timestamp == xr->PredictedDisplayTime() &&
           pose.space == xr->ReferenceSpace();
  }
  RenderViewFamily SampleFrame()
  {
    GetInputSystem().Update();
    const auto projections = xr->GetProjectionViews();
    RenderViewFamily family;
    family.grouping = RenderViewGrouping::Stereo;
    family.active = projections.size() == 2;
    for (std::size_t i = 0; i < 2; ++i)
    {
      const auto& target = xr->Targets()[i];
      RenderViewData eye;
      eye.id = i + 1;
      eye.resolution = {target.width, target.height};
      eye.role = i ? RenderViewRole::RightEye : RenderViewRole::LeftEye;
      if (family.active)
      {
        const auto& p = projections[i].projection;
        eye.view = p.GetViewMatrix();
        eye.projection = p.GetProjectionMatrix(.03f, 100);
        eye.cameraPosition = p.pose.position;
      }
      family.views.push_back(eye);
    }
    const auto& left = leftGrip->GetPose();
    const bool valid = family.active && Current(left);
    for (auto entity : helmetMeshes)
      scene->Registry().get<MeshRender>(entity).visible = valid;
    if (valid)
    {
      auto& transform = leftRig.Get<Transform>();
      transform.SetPos(left.position + left.orientation * Vec3(0, .12f, -.08f));
      transform.SetRot(left.orientation);
    }
    const auto& right = rightGrip->GetPose();
    auto& light = rightLight.Get<Light>();
    light.enabled = family.active && Current(right);
    if (light.enabled)
    {
      rightLight.Get<Transform>().SetPos(right.position);
      rightLight.Get<Transform>().SetRot(right.orientation);
    }
    if (valid && light.enabled && !reportedTracking)
    {
      spdlog::info("Left helmet and right point light tracked at {}",
                   xr->PredictedDisplayTime());
      reportedTracking = true;
    }
    return family;
  }
  void BuildPresentation(TechniqueBuildContext& ctx)
  {
    struct Data
    {
      std::vector<RenderGraphResource> eyes, outputs;
      RenderGraphResource mirror;
    };
    ctx.graph.AddPass<Data>(
        "Present forward XR and left-eye mirror",
        [this](RenderGraph::Builder& builder, Data& data)
        {
          for (auto eye : sceneView->GetResult().color)
            data.eyes.push_back(builder.Read(eye.image));
          for (auto output : xr->TargetResources())
            data.outputs.push_back(builder.Write(output));
          data.mirror = builder.Write(window->GetAcquiredImageAsRGResource());
          builder.SetSideEffect();
        },
        [this](const Data& data, FrameGraphPassResources& resources,
               RenderGraphExecutePassContext& execute)
        {
          const bool active = !xr->GetProjectionViews().empty();
          for (std::size_t i = 0; i < data.outputs.size(); ++i)
          {
            const auto output =
                resources.get<ImportedOutputImage>(data.outputs[i])
                    .currentImageView;
            if (!output)
              continue;
            const auto& target = xr->Targets()[i];
            presenter->Draw(
                *execute.commandList,
                resources.get<RenderGraphImage>(data.eyes[i]).viewHandle,
                output, target.format, {target.width, target.height}, Mat4(1),
                i, active);
          }
          const auto output =
              resources.get<ImportedOutputImage>(data.mirror).currentImageView;
          const auto size = window->GetWindow()->GetFramebufferSize();
          if (!output || !size.width || !size.height)
            return;
          const auto& left = xr->Targets().front();
          const float aspect = float(left.width) / left.height,
                      windowAspect = float(size.width) / size.height;
          Vec3 scale(1);
          if (windowAspect > aspect)
            scale.x = aspect / windowAspect;
          else
            scale.y = windowAspect / aspect;
          presenter->Draw(
              *execute.commandList,
              resources.get<RenderGraphImage>(data.eyes.front()).viewHandle,
              output, window->GetSwapchainInfo().imageFormat, size,
              glm::scale(Mat4(1), scale), 2, active);
        });
  }

public:
  void OnUpdate(float dt) override
  {
    renderer->Update(dt);
    if (renderer->NeedsRebuild())
      GetRenderer().Compile();
    GetRenderer().Render();
    if (xr->LastFrameSubmitted())
    {
      ++submitted;
      if (submitted == 1)
        spdlog::info("Submitted forward stereo scene and left-eye mirror");
    }
    if (!xr->IsRunning())
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  bool ShouldClose() const override
  {
    return closeRequested || (frameLimit && submitted >= frameLimit) ||
           IApplication::ShouldClose() ||
           (xr && (xr->State() == XRSessionState::Lost ||
                   xr->State() == XRSessionState::Exiting));
  }
};
} // namespace
int main(int argc, char** argv)
{
  Config config;
  config.name = "XRExtendedBase";
  std::string api = "vulkan";
  for (int i = 1; i < argc; ++i)
  {
    const std::string arg = argv[i];
    if (arg == "--per-eye")
      useMultiview = false;
    else if (arg == "--frames" && i + 1 < argc)
      frameLimit = std::stoul(argv[++i]);
    else if (arg == "--assets" && i + 1 < argc)
      assets = argv[++i];
    else if (arg == "vulkan" || arg == "opengl")
      api = arg;
    else
    {
      std::cerr << "Usage: XRExtendedBase [vulkan|opengl] [--per-eye] "
                   "[--frames N] [--assets DIR]\n";
      return 2;
    }
  }
  config.AddIOBackend<GLFWBackend>();
  config.AddIOBackend<OpenXRBackend>();
#ifdef  LIGHTHOUSE_XR_EXTENDED_VULKAN
  if (api == "vulkan")
    config.AddRenderBackend<VulkanBackend>();
#endif
#ifdef LIGHTHOUSE_XR_EXTENDED_OPENGL
  if (api == "opengl")
    config.AddRenderBackend<OpenGLBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "Requested graphics backend was not built\n";
    return 2;
  }
  std::signal(SIGINT, [](int) { closeRequested = 1; });
  return Run<XRExtendedBase>(config);
}
