#include "../Examples/SplitScreen/SplitScreenTechnique.hpp"
#ifdef LIGHTHOUSE_TEST_GLFW
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/World/Systems/XRSystem.hpp>
#include <Lighthouse/Extended/World/Entity/XRControllerComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XROriginComponent.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Deferred/DeferredRenderFeature.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <Lighthouse/Engine/Window/WindowManager.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#ifdef LIGHTHOUSE_TEST_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_TEST_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
using namespace Lighthouse;
namespace Graph = Extended::Materials;
constexpr std::uint32_t size = 64;

void Check(bool condition, std::string_view message)
{
  if (!condition)
    throw std::runtime_error(std::string(message));
}

void RunResourcePrimitives(IRenderDevice& device, bool testBindless)
{
  constexpr std::array pixels{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
  constexpr std::array stagingData{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
      pixels[0], pixels[1], pixels[2], pixels[3]};
  const auto staging = device.CreateBuffer({.size = stagingData.size(),
      .usage = BufferUsage::TransferSrc, .initialData = stagingData,
      .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
  const auto image = device.CreateImage({.format = ImageFormat::RGBA8,
      .usage = ImageUsage::Sampled | ImageUsage::TransferDestination | ImageUsage::TransferSource});
  const auto submit = [&](IRenderCommandList& commands)
  {
    const auto fence = device.CreateFence();
    device.GetQueue(0)->Submit(commands, fence);
    Check(device.WaitForFence(fence), "Resource primitive submission did not finish");
    device.DestroyFence(fence);
  };
  auto commands = device.CreateCommandList(0);
  commands->Begin();
  auto layout = device.GetImageLayout(image);
  TransitionImage(*commands, image, layout, ImageLayout::TransferDestination);
  commands->CopyBufferToImage(staging, image, {.bufferOffset = 4});
  TransitionImage(*commands, image, layout, ImageLayout::ShaderReadOnly);
  commands->End();
  submit(*commands);
  device.DestroyBuffer(staging);
  const auto readback = device.ReadImage(image);
  Check(std::ranges::equal(readback, pixels), "Staged buffer-to-image copy returned incorrect pixels");

  if (testBindless)
  {
    const auto view = device.CreateImageView({.image = image});
    const auto sampler = device.CreateSampler({});
    auto table = device.CreateBindlessTable({.sampledImages = 4, .samplers = 2});
    table->SetSampledImage(1, view);
    table->SetSampledImage(3, view);
    table->SetSampler(1, sampler);
    bool rejected = false;
    try
    {
      table->SetSampledImage(4, view);
    }
    catch (const std::runtime_error&)
    {
      rejected = true;
    }
    Check(rejected, "Bindless table did not enforce its capacity");

    const auto output = device.CreateBuffer({.size = 2 * sizeof(std::uint32_t), .usage = BufferUsage::Storage,
        .memory = {.requiredAccess = MemoryAccess::CPURead | MemoryAccess::GPUWrite}});
    const auto outputLayout = device.CreateDescriptorSetLayout({.bindings = {
        {.binding = 0, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Compute}}});
    const auto set = device.CreateDescriptorSet({outputLayout});
    const DescriptorWrite write{.binding = 0, .resource = DescriptorBufferInfo{output}};
    device.UpdateDescriptorSet(set, std::span(&write, 1));
    const auto pipelineLayout = device.CreatePipelineLayout({.sets = {outputLayout, table->GetLayout()}});
    const auto module = device.CreateShaderModule(Extended::CompileSlang({"bindless_smoke", R"(
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> result;
[[vk::binding(0, 1)]] Texture2D<float4> images[];
[[vk::binding(1, 1)]] SamplerState samplers[];
[shader("compute")]
[numthreads(2, 1, 1)]
void BindlessSmoke(uint3 tid : SV_DispatchThreadID)
{
    uint slot = NonUniformResourceIndex(1 + tid.x * 2);
    result[tid.x] = uint(images[slot].SampleLevel(samplers[1], float2(0.5), 0).g * 255.0);
}
)"}, ShaderStage::Compute, "BindlessSmoke"));
    const auto pipeline = device.CreatePipeline({.layout = pipelineLayout, .computeShader = module});
    commands = device.CreateCommandList(0);
    commands->Begin();
    commands->BindPipeline(pipeline);
    commands->BindDescriptorSet(0, set);
    commands->BindDescriptorSet(1, table->GetSet());
    commands->Dispatch(1, 1, 1);
    commands->End();
    submit(*commands);
    device.InvalidateMappedMemoryRange(output, 0, 2 * sizeof(std::uint32_t));
    const auto bytes = device.MapMemory(output);
    std::array<std::uint32_t, 2> values{};
    std::memcpy(values.data(), bytes.data(), sizeof(values));
    device.UnmapMemory(output);
    Check(values == std::array<std::uint32_t, 2>{255, 255}, "Bindless shader sampled incorrect pixels");
    device.DestroyPipeline(pipeline);
    device.DestroyModule(module);
    device.DestroyPipelineLayout(pipelineLayout);
    device.DestroyDescriptorSet(set);
    device.DestroyDescriptorSetLayout(outputLayout);
    device.DestroyBuffer(output);
    table.reset();
    device.DestroySampler(sampler);
    device.DestroyImageView(view);
  }
  device.DestroyImage(image);
}

Entity TestCamera(Scene& scene)
{
  auto camera = scene.CreateEntity("Test camera");
  camera.Add<Transform>().SetPos({0, 0, 2});
  camera.Add<CameraComponent>().projection = CameraAsset::Orthographic{
      .xmag = 1, .ymag = 1, .zfar = 10, .znear = 0.1f};
  return camera;
}

class TestXRSession final : public IXRSession
{
public:
  TestXRSession()
  {
    for (std::size_t i = 0; i < views.size(); ++i)
    {
      targets[i] = {64 + static_cast<std::uint32_t>(i), 48, ImageFormat::RGBA8};
      auto& projection = views[i].projection;
      projection.pose.position = {float(i) * 0.025f, 0, 0};
      projection.pose.orientation = glm::angleAxis(float(i) * 0.1f, Vec3(0, 1, 0));
      projection.angleLeft = -0.7f;
      projection.angleRight = 0.8f;
      projection.angleUp = 0.9f;
      projection.angleDown = -0.6f;
    }
  }

  ~TestXRSession() override
  {
    if (!device)
      return;
    for (const auto& view : views)
    {
      if (view.image.view)
        device->DestroyImageView(view.image.view);
      if (view.image.image)
        device->DestroyImage(view.image.image);
    }
  }

  void CreateImages(IRenderDevice& renderDevice)
  {
    device = &renderDevice;
    for (std::size_t i = 0; i < targets.size(); ++i)
    {
      const auto& target = targets[i];
      auto& acquired = views[i].image;
      acquired.image = device->CreateImage({
          .width = target.width, .height = target.height, .format = target.format,
          .usage = ImageUsage::ColorAttachment | ImageUsage::TransferDestination});
      acquired.view = device->CreateImageView({.image = acquired.image, .format = target.format});
    }
  }

  std::optional<InputPose> TrackingPose(XRControl control, std::uint32_t hand) const override
  {
    if (!active)
      return {};
    return InputPose{.position = trackingOffset + Vec3(float(hand), float(control == XRControl::AimPose), 1),
        .orientation = glm::angleAxis(.3f, Vec3(0, 1, 0)), .positionValid = true, .orientationValid = true};
  }

  std::span<const XRProjectionTarget> Targets() const noexcept override { return targets; }
  std::span<const XRProjectionView> Views() const noexcept override
  {
    return active ? std::span<const XRProjectionView>(views) : std::span<const XRProjectionView>{};
  }
  XRSessionState State() const noexcept override { return XRSessionState::Focused; }
  bool IsRunning() const noexcept override { return true; }
  std::chrono::nanoseconds PredictedDisplayPeriod() const noexcept override { return {}; }
  void BeginFrame() override
  {
    active = tracking;
    if (active)
      for (auto& view : views)
        if (view.image.image)
          view.image.layout = device->GetImageLayout(view.image.image);
  }
  void EndFrame(bool) override { active = false; }

  std::array<XRProjectionTarget, 3> targets;
  std::array<XRProjectionView, 3> views;
  Vec3 trackingOffset{0};
  bool tracking{true};
  bool active{};

private:
  IRenderDevice* device{};
};

enum LifecycleEvent { Gameplay = 30, PreRender, RenderGraphExecuted, PostRender };

struct LifecycleLog
{
  std::vector<int> calls;
};

template<int ID>
class ProbeSystem final : public IApplicationSystem
{
public:
  explicit ProbeSystem(std::shared_ptr<LifecycleLog> log) : m_log(std::move(log)) {}
  void Initialize(IApplicationExtended&) override { m_log->calls.push_back(ID); }
  void Update(float) override { m_log->calls.push_back(ID + 10); }
  void Shutdown() noexcept override { m_log->calls.push_back(ID + 20); }
private:
  std::shared_ptr<LifecycleLog> m_log;
};

class TrackingApplication final : public IApplicationExtended
{
public:
  static inline auto log = std::make_shared<LifecycleLog>();
  bool ShouldClose() const override { return step == 4; }

private:
  Scene scene{"XR tracking integrity"};
  Entity origin, headset, rightAim, attachment, invalid;
  TestXRSession* first{};
  RenderViewHandle replacement;
  int step{};

  void OnStartExtended() override
  {
    auto& composer = GetRenderer();
    auto session = std::make_unique<TestXRSession>();
    first = session.get();
    first->trackingOffset = {0, 3, 0};
    origin = scene.CreateEntity("Origin");
    origin.Add<XROriginComponent>().xrView = composer.CreateXRView(std::move(session));
    auto& originTransform = origin.Add<Transform>();
    originTransform.SetPos({10, 2, 3});
    originTransform.SetRot(glm::angleAxis(.7f, Vec3(0, 1, 0)));
    auto second = std::make_unique<TestXRSession>();
    second->trackingOffset = {0, 6, 0};
    replacement = composer.CreateXRView(std::move(second));

    headset = scene.CreateEntity("Headset");
    headset.Add<Transform>().SetParent(origin.ID());
    headset.Add<XRCameraComponent>();
    rightAim = scene.CreateEntity("Right aim");
    rightAim.Add<Transform>().SetParent(origin.ID());
    auto& controller = rightAim.Add<XRControllerComponent>();
    controller.hand = XRHand::Right;
    controller.poseType = XRPoseType::Aim;
    attachment = scene.CreateEntity("Controller attachment");
    attachment.Add<Transform>().SetParent(rightAim.ID());
    attachment.Get<Transform>().SetPos({0, 0, .2f});
    invalid = scene.CreateEntity("Missing origin");
    invalid.Add<XRCameraComponent>();
    invalid.Add<Transform>().SetPos({20, 21, 22});

    auto* xr = GetSystem<XRSystem>();
    Check(xr != nullptr, "Application did not register XRSystem");
    xr->AddScene(scene);
    RegisterSystem<ProbeSystem<1>>(log);
    RegisterSystem<ProbeSystem<2>>(log);
    Check(GetSystem<ProbeSystem<2>>() != nullptr, "Registered application system was unavailable");
    GetRenderer().AddPostTechnique<LambdaTechnique>([](TechniqueBuildContext& context)
    {
      context.graph.AddPass<int>("Lifecycle probe",
          [](RenderGraph::Builder& builder, int&) { builder.SetSideEffect(); },
          [](int, FrameGraphPassResources&, RenderGraphExecutePassContext&) {
            log->calls.push_back(RenderGraphExecuted);
          });
    });
  }

  void OnUpdateExtended(float) override
  {
    Check(log->calls.back() == 12, "Systems did not run before gameplay");
    log->calls.push_back(Gameplay);
    Check(invalid.Get<Transform>().GetPos() == Vec3(20, 21, 22), "Invalid hierarchy changed tracking transform");
    const auto head = headset.Get<Transform>().GetPos();
    const auto aim = rightAim.Get<Transform>().GetPos();
    if (step == 0)
    {
      Check(head == Vec3(0, 3, 1) && aim == Vec3(1, 4, 1), "System did not apply head and right aim poses");
      const auto expected = origin.Get<Transform>().GetMatrix() * rightAim.Get<Transform>().GetMatrix() *
                            attachment.Get<Transform>().GetMatrix();
      const auto actual = SceneWorldMatrix(scene.Registry(), attachment.ID());
      for (int column = 0; column < 4; ++column)
        Check(glm::length(actual[column] - expected[column]) < .00001f, "Attachment did not inherit tracking");
      const auto handle = origin.Get<XROriginComponent>().xrView;
      Check(GetRenderer().GetView<XRView>(handle)->HasOpenFrame(), "Gameplay ran outside the acquired XR frame");
      first->tracking = false;
    }
    else if (step == 1)
    {
      Check(head == Vec3(0, 3, 1) && aim == Vec3(1, 4, 1), "Tracking loss overwrote a transform");
      origin.Get<XROriginComponent>().xrView = replacement;
    }
    else if (step == 2)
    {
      Check(head == Vec3(0, 6, 1) && aim == Vec3(1, 7, 1), "Tracking stayed bound to the previous XR view");
      rightAim.Get<Transform>().SetParent(headset.ID());
    }
    else
      Check(aim == Vec3(1, 7, 1), "Invalid reparenting overwrote the tracked pose");
    ++step;
  }

  void OnPreRender() override
  {
    log->calls.push_back(PreRender);
  }

  void OnPostRender() override
  {
    log->calls.push_back(PostRender);
    Check(!GetRenderer().GetView<XRView>(replacement)->HasOpenFrame(),
          "Post-render ran before the Composer finished the XR frame");
  }
};

class CameraProbeProvider final : public BasicSceneProvider
{
public:
  using BasicSceneProvider::BasicSceneProvider;
  std::size_t CameraCount() const { return ActiveCameraViews().size(); }
};

void RunCameraBindings(std::unique_ptr<IRenderDevice> device, bool useWindow)
{
  auto windows = useWindow ? std::make_unique<WindowManager>() : nullptr;
  RenderGraphComposer composer(std::move(device), windows.get());
  auto session = std::make_unique<TestXRSession>();
  session->CreateImages(*composer.GetRenderDevice());
  auto* xr = session.get();
  const auto output = composer.CreateView<XRView>(std::move(session));
  Scene scene("Camera bindings");
  auto originEntity = scene.CreateEntity("Tracking origin");
  originEntity.Add<XROriginComponent>().xrView = output;
  originEntity.Add<Transform>();
  auto headset = scene.CreateEntity("Headset");
  headset.Add<Transform>().SetParent(originEntity.ID());
  headset.Get<Transform>().SetPos({99, 99, 99});
  auto& headsetProjection = headset.Add<XRCameraComponent>();
  headsetProjection.nearPlane = .2f;
  headsetProjection.farPlane = 100.f;
  auto camera = TestCamera(scene);
  camera.Get<CameraComponent>().projection = CameraAsset::Perspective{
      .yfov = glm::radians(60.0f), .zfar = 100, .znear = .2f};
  auto second = TestCamera(scene);

  auto provider = std::make_shared<CameraProbeProvider>(scene);
  auto& renderer = *composer.GetTechnique(composer.AddTechnique<Renderer>(composer));
  renderer.SetSceneProvider(provider);
  auto& xrRoute = renderer.CreateView(output);
  xrRoute.SetRenderFeature<UnlitRenderFeature>();
  renderer.BindCamera(headset, xrRoute);
  const auto mirrorOutput = useWindow
      ? renderer.CreateWindowView({.title = "Lighthouse camera test", .width = 128,
                                   .height = 64, .visible = false})
      : renderer.CreateGraphView(UVec2(128, 64));
  auto& mirror = renderer.CreateView(mirrorOutput);
  auto& secondRoute = renderer.CreateView(renderer.CreateGraphView(UVec2(64)));
  mirror.SetRenderFeature<UnlitRenderFeature>();
  renderer.BindCamera(camera, mirror);
  renderer.BindCamera(camera, secondRoute);
  bool rejected = false;
  try { renderer.BindCamera(camera, xrRoute); }
  catch (const std::invalid_argument&) { rejected = true; }
  Check(rejected, "A regular camera was accepted for an XR output");
  renderer.Compile();

  const Vec3 origin(1, 2, 3);
  const auto orientation = glm::angleAxis(0.2f, Vec3(0, 1, 0));
  originEntity.Get<Transform>().SetPos(origin);
  originEntity.Get<Transform>().SetRot(orientation);
  camera.Get<Transform>().SetPos(origin);
  camera.Get<Transform>().SetRot(orientation);
  renderer.Render();
  Check(composer.GetView<XRView>(output)->LastFrameSubmitted(), "XR did not submit every rendered view");
  const auto tracked = xrRoute.CameraViews();
  const auto flat = mirror.CameraViews();
  const auto world = glm::translate(Mat4(1), origin) * glm::mat4_cast(orientation);
  Check(provider->CameraCount() == 3 && camera.Get<CameraComponent>().EffectiveViews().size() == 2,
        "Provider did not discover all active bindings");
  Check(tracked->active && tracked->views.size() == 3 && flat->active && flat->views.size() == 1,
        "XR binding did not preserve the three-view layout alongside the flat output");
  for (std::size_t i = 0; i < xr->views.size(); ++i)
  {
    const auto& eye = xr->views[i].projection;
    const auto& view = tracked->views[i];
    const auto expected = eye.GetViewMatrix() * glm::inverse(world);
    for (int column = 0; column < 4; ++column)
      Check(glm::length(view.view[column] - expected[column]) < .00001f, "Incorrect XR eye view matrix");
    Check(view.projection == eye.GetProjectionMatrix(.2f, 100) &&
          glm::length(view.cameraPosition - Vec3(world * Vec4(eye.pose.position, 1))) < .00001f,
          "XR view did not apply the camera tracking origin or asymmetric projection");
  }
  Check(flat->views.front().cameraPosition == origin &&
        flat->views.front().projection[1][1] == 2 * flat->views.front().projection[0][0],
        "Flat view did not update camera motion and output aspect");
#ifdef LIGHTHOUSE_TEST_GLFW
  if (useWindow)
  {
    auto* window = renderer.GetView<WindowView>(mirrorOutput)->GetWindow();
    glfwSetWindowSize(static_cast<GLFWwindow*>(window->NativeHandle()), 160, 80);
    for (int attempt = 0; attempt < 50 && window->GetFramebufferSize().width == 128; ++attempt)
    {
      windows->PollEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const auto size = window->GetFramebufferSize();
    Check(size.width != 128 && size.height != 64, "Test window did not resize");
    renderer.Render();
    Check(mirror.CameraViews()->views.front().resolution == UVec2(size.width, size.height),
          "Renderer did not automatically rebuild for the resized window");
  }
#endif
  xr->tracking = false;
  renderer.Render();
  Check(!composer.GetView<XRView>(output)->LastFrameSubmitted() &&
        !xrRoute.CameraViews()->active && mirror.CameraViews()->active && provider->CameraCount() == 2,
        "Temporarily unavailable XR tracking affected another output");
  renderer.UnbindCamera(xrRoute);
  renderer.BindCamera(second, secondRoute);
  renderer.Compile();
  renderer.Render();
  Check(camera.Get<CameraComponent>().EffectiveViews().size() == 1 &&
        mirror.CameraViews()->active && secondRoute.CameraViews()->active &&
        headset.Get<XRCameraComponent>().EffectiveViews().empty(),
        "Unbinding invalidated an unrelated camera output");
}

void RunSplitScreen(std::unique_ptr<IRenderDevice> device)
{
  WindowManager windows;
  RenderGraphComposer composer(std::move(device), &windows);
  auto& renderer = *composer.GetTechnique(composer.AddTechnique<Renderer>(composer));
  const auto window = renderer.CreateWindowView({.title = "Split screen test", .width = 128,
                                                  .height = 64, .visible = false});
  const auto left = renderer.CreateGraphView({64, 64});
  const auto right = renderer.CreateGraphView({64, 64});
  Scene scene("Split screen");
  const auto a = TestCamera(scene);
  const auto b = TestCamera(scene);
  renderer.SetSceneProvider(std::make_shared<BasicSceneProvider>(scene));
  auto& first = renderer.CreateView(left);
  first.SetRenderFeature<DeferredRenderFeature>();
  renderer.BindCamera(a, first);
  auto& second = renderer.CreateView(right);
  second.SetRenderFeature<ForwardRenderFeature>();
  renderer.BindCamera(b, second);
  const auto post = renderer.AddPostTechnique<Examples::SplitScreenTechnique>(renderer, left, right, window);
  renderer.Render();
  Check(renderer.GetPostTechnique(post) != nullptr, "Renderer did not expose its post technique");
  for (const auto output : {left, right})
  {
    const auto& color = renderer.GetView<GraphView>(output)->GetResult().outputs.at(RenderFeatureResult::ColorOutput);
    Check(color.size() == 1 && color.front().image != kInvalidGraphResource,
          "Graph view did not expose its feature color image");
  }
  Check(renderer.RemovePostTechnique(post.handle), "Renderer did not remove its post technique");
}

void RunProviderUploads(std::unique_ptr<IRenderDevice> device)
{
  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto resolver = std::make_shared<BasicSceneProvider>(Scene{"Upload test"});
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context) { resolver->BuildGraph(context); });
  composer.Compile();
  const auto path = std::filesystem::path(LIGHTHOUSE_FILE_TEXTURE_FIXTURE);
  const auto texture = TextureResource::FromFile(path);
  auto first = resolver->Resolve(texture);
  auto second = std::async(std::launch::async, [&] { return resolver->Resolve(texture); }).get();
  auto failed = resolver->Resolve(TextureResource::FromFile(path.string() + ".missing"));
  Check(first.wait_for(std::chrono::seconds(0)) == std::future_status::timeout,
        "Texture completed before an upload could be submitted");
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  do
  {
    composer.Render();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while ((first.wait_for(std::chrono::seconds(0)) != std::future_status::ready ||
            failed.wait_for(std::chrono::seconds(0)) != std::future_status::ready) &&
           std::chrono::steady_clock::now() < deadline);
  Check(first.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
        second.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
        failed.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "Resolver did not finish");

  const auto& a = first.get();
  const auto& b = second.get();
  Check(a.image && a.image == b.image && a.imageView == b.imageView && a.imageIndex == b.imageIndex,
        "Pending requests did not reuse the resolved texture");
  Check(!gpu.ReadImage(a.image).empty(), "Resolved image is not readable");
  bool rejected = false;
  try { failed.get(); }
  catch (const std::exception&) { rejected = true; }
  Check(rejected, "Texture load failure was lost");
  const auto stats = resolver->GetStatistics();
  Check(stats.cacheHits == 1 && stats.cacheMisses == 2 && stats.textureUploads == 1 &&
        stats.pending == 0 && stats.failures == 1, "Unexpected texture resolver statistics");

  Graph::MaterialSystem materials;
  materials.RegisterBuiltins();
  auto lit = materials.CreateMaterialInstance("lighthouse.cook_torrance");
  lit.SetTexture("baseColor", texture);
  auto converted = materials.GetUnlitMaterialInstance(lit);
  Check(converted.ResolveGraph()->textureParameters.size() == 1,
        "Unlit conversion kept disconnected Lit texture parameters");
  const auto colorTexture = resolver->Resolve(texture, true);
  auto materialFirst = resolver->Resolve(converted);
  auto materialSecond = resolver->Resolve(converted);
  Check(materialFirst.wait_for(std::chrono::seconds(0)) != std::future_status::ready,
        "Material completed before its upload");
  const auto pump = [&](const auto& future)
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready &&
           std::chrono::steady_clock::now() < deadline)
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "GPU material upload timed out");
  };
  pump(materialFirst);
  const auto& old = materialFirst.get();
  Check(old.buffer && old.size == 5 * 16 && old.offset == materialSecond.get().offset &&
        old.textures.size() == 1 && old.textures.front().image == colorTexture.get().image,
        "Material resolution did not reuse the cached texture and GPU parameter storage");

  lit.SetParameter("BaseColor", Vec3(.25f, .5f, .75f));
  lit.RemoveTexture("baseColor");
  auto updated = resolver->Resolve(converted);
  pump(updated);
  const auto& replacement = updated.get();
  Check(replacement.buffer == old.buffer && replacement.offset != old.offset &&
        replacement.textures.front().image != old.textures.front().image,
        "Material revision did not allocate new data and substitute its fallback");

  const auto readback = gpu.CreateBuffer({.size = sizeof(Vec4), .usage = BufferUsage::Storage,
      .memory = {.requiredAccess = MemoryAccess::CPURead | MemoryAccess::GPUWrite}});
  auto evaluation = materials.Compile(*converted.ResolveGraph());
  const auto text = "import lighthouse_surface;\nimport " + evaluation.evaluation.name + ";\n"
      "#define MATERIAL_SLOT " + std::to_string(replacement.offset / 16) + R"(
[[vk::binding(0, 0)]] StructuredBuffer<uint4> materialStorage;
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> result;
[[vk::binding(0, 1)]] Texture2D<float4> images[];
[[vk::binding(1, 1)]] SamplerState samplers[];

struct GpuResources : IMaterialGpuResources
{
    uint4 ReadSlot(uint index) { return materialStorage[index]; }
    float4 SampleTexture(uint2 reference, float2 uv)
    {
        return images[NonUniformResourceIndex(reference.x)]
            .SampleLevel(samplers[NonUniformResourceIndex(reference.y)], uv, 0);
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void Evaluate()
{
    GpuResources resources;
    SurfaceContext context;
    context.Position = float3(0);
    context.UV = float2(0.5);
    result[0] = EvaluateMaterial(context, ReadGpuMaterialParameters(resources, MATERIAL_SLOT, float4(0.5))).RGBA;
}
)";
  evaluation.dependencies.push_back(std::move(evaluation.evaluation));
  const auto shader = gpu.CreateShaderModule(Extended::CompileSlang(
      {"materials_from_storage", text}, ShaderStage::Compute, "Evaluate", evaluation.dependencies));
  const auto slots = gpu.CreateDescriptorSetLayout({.bindings = {
      {.binding = 0, .type = DescriptorType::StorageBuffer, .stages = ShaderStage::Compute},
      {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStage::Compute}}});
  const auto set = gpu.CreateDescriptorSet({slots});
  const std::array writes{
      DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{replacement.buffer}},
      DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{readback}}};
  gpu.UpdateDescriptorSet(set, writes);
  const auto& textures = resolver->GetTable().GetNativeTable();
  const auto layout = gpu.CreatePipelineLayout({.sets = {slots, textures.GetLayout()}});
  const auto pipeline = gpu.CreatePipeline({.layout = layout, .computeShader = shader});
  auto commands = gpu.CreateCommandList(0);
  commands->Begin();
  commands->BindPipeline(pipeline);
  commands->BindDescriptorSet(0, set);
  commands->BindDescriptorSet(1, textures.GetSet());
  commands->Dispatch(1, 1, 1);
  const MemoryBarrier hostRead{.srcStageMask = PipelineStage::ComputeShader,
      .srcAccessMask = PipelineAccess::ShaderStorageWrite,
      .dstStageMask = PipelineStage::Host, .dstAccessMask = PipelineAccess::HostRead};
  commands->PipelineBarrier({.memoryBarriers = std::span(&hostRead, 1)});
  commands->End();
  const auto fence = gpu.CreateFence();
  gpu.GetQueue(0)->Submit(*commands, fence);
  Check(gpu.WaitForFence(fence), "Material evaluation did not finish");
  gpu.DestroyFence(fence);
  gpu.InvalidateMappedMemoryRange(readback, 0, sizeof(Vec4));
  const auto bytes = gpu.MapMemory(readback);
  std::array<float, 4> color{};
  std::memcpy(color.data(), bytes.data(), sizeof(color));
  gpu.UnmapMemory(readback);
  gpu.DestroyPipeline(pipeline);
  gpu.DestroyModule(shader);
  gpu.DestroyPipelineLayout(layout);
  gpu.DestroyDescriptorSet(set);
  gpu.DestroyDescriptorSetLayout(slots);
  gpu.DestroyBuffer(readback);
  Check(color == std::array<float, 4>{.25f, .5f, .75f, 1}, "Unexpected material evaluation from GPU storage");
  const auto freedOffset = old.offset;
  materialFirst = {};
  materialSecond = {};
  lit.SetParameter("BaseColor", Vec3(.125f, .5f, .75f));
  auto obsolete = resolver->Resolve(converted);
  lit.SetParameter("BaseColor", Vec3(.5f, .5f, .75f));
  auto latest = resolver->Resolve(converted);
  pump(latest);
  bool invalidated = false;
  try { (void)obsolete.get(); }
  catch (const std::runtime_error&) { invalidated = true; }
  Check(invalidated && latest.get().offset == freedOffset,
        "Superseded material published or retired material slots were not reused");
  Check(resolver->GetStatistics().materialUploads == 3, "Unexpected material upload count");

  Mesh3D triangle;
  triangle.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                       {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                       {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
  const auto model = ModelResource::FromData(std::move(triangle));
  auto solid = resolver->Resolve(model);
  auto duplicate = resolver->Resolve(model);
  pump(solid);
  const auto& base = solid.get();
  Check(base.vertices && base.indices && base.vertexCount == 3 && base.indexCount == 3 &&
        duplicate.get().indices == base.indices, "Geometry resolution duplicated shared mesh buffers");
  Check(base.bounds.valid && base.bounds.min == Vec3(0) && base.bounds.max == Vec3(1, 1, 0),
        "Mesh upload lost the local bounds");
  Check(resolver->GetStatistics().meshUploads == 1, "Expected one shared mesh upload");
}

void Run(std::unique_ptr<IRenderDevice> device)
{
  auto materials = std::make_shared<Graph::MaterialSystem>();
  materials->RegisterBuiltins();
  auto red = materials->LoadMaterial(
      std::filesystem::path(LIGHTHOUSE_MATERIALS_ASSETS) / "Materials/Red.material.yaml");
  const auto fileTexture = TextureResource::FromFile(LIGHTHOUSE_FILE_TEXTURE_FIXTURE);
  red->SetTexture("detail", fileTexture, MaterialTextureCoordinates{.channel = 2});
  auto paint = red->Instantiate({{"Color", Vec3{1, 0, 0}}});

  Check(paint->GetTexture("detail") == fileTexture, "Instance lost its material's texture reference");
  auto yamlPaint = materials->LoadMaterialInstance(
      std::filesystem::path(LIGHTHOUSE_MATERIALS_ASSETS) / "Materials/Red.instance.yaml", red);
  Check(yamlPaint->GetTexture("detail") == fileTexture, "YAML instance lost its material's texture reference");
  const auto yamlCoordinates = yamlPaint->GetTextureCoordinates("detail");
  Check(yamlCoordinates && yamlCoordinates->channel == 2, "YAML instance lost its material's UV channel");

  const auto directory = std::filesystem::temp_directory_path() /
      ("lighthouse-import-draw-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directory(directory);
  struct Cleanup
  {
    std::filesystem::path directory;
    ~Cleanup() { std::error_code error; std::filesystem::remove_all(directory, error); }
  } cleanup{directory};
  std::filesystem::copy_file(LIGHTHOUSE_FILE_TEXTURE_FIXTURE, directory / "color.png");
  const auto assetPath = directory / "material.gltf";
  std::ofstream(assetPath) << R"({
    "asset":{"version":"2.0"},
    "images":[{"uri":"color.png"}],
    "samplers":[{"minFilter":9987}],
    "textures":[{"source":0,"sampler":0}],
    "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}]
  })";
  auto texturedMaterial = Resource::LoadScene(assetPath).GetMaterials().at(0);
  Check(texturedMaterial.ResolveGraph()->shadingModel == "lighthouse.cook_torrance",
        "Expected the default glTF importer to create a Cook–Torrance material");
  const auto converted = materials->GetUnlitMaterialInstance(texturedMaterial);
  Check(converted.GetTexture("baseColor") == texturedMaterial.GetTexture("baseColor"),
        "Unlit conversion did not share the imported texture");

  Mesh3D quad;
  quad.vertices = {{{-.32f, -.65f, .5f}, {0, 0, 1}, {0, 0}},
                   {{.32f, -.65f, .5f}, {0, 0, 1}, {1, 0}},
                   {{.32f, .65f, .5f}, {0, 0, 1}, {1, 1}},
                   {{-.32f, .65f, .5f}, {0, 0, 1}, {0, 1}}};
  quad.indices = {0, 1, 2, 0, 2, 3};
  auto model = ModelResource::FromData(quad);
  // The repeated texture must sample a lower mip even at the center.
  for (auto& vertex : quad.vertices)
    vertex.uv *= 128.0f;
  const auto texturedModel = ModelResource::FromData(std::move(quad));
  Scene scene("Graph material on MeshRender");
  auto graphEntity = scene.CreateEntity("Graph Unlit");
  graphEntity.Add<Transform>().SetPos({.55f, 0, 0});
  graphEntity.Add<MeshRender>(model, paint);
  auto texturedEntity = scene.CreateEntity("Textured Unlit");
  texturedEntity.Add<Transform>().SetPos({-.55f, 0, 0});
  texturedEntity.Add<MeshRender>(texturedModel, texturedMaterial);
  auto solidEntity = scene.CreateEntity("Solid Unlit");
  solidEntity.Add<Transform>();
  solidEntity.Add<MeshRender>(model, MaterialResource::FromData({.baseColorFactor = {0, 0, 1, 1}}));

  for (std::size_t i = 3; i < 405; ++i)
  {
    auto instance = scene.CreateEntity("Shared scene draw");
    instance.Add<Transform>().SetPos({4, 0, 0});
    instance.Add<MeshRender>(texturedModel, texturedMaterial);
  }

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto camera = TestCamera(scene);
  auto provider = std::make_shared<BasicSceneProvider>(scene, materials);
  const auto technique = composer.AddTechnique<Renderer>(composer);
  auto& renderer = *composer.GetTechnique(technique);
  renderer.SetSceneProvider(provider);

  auto& view = renderer.CreateView(renderer.CreateGraphView(UVec2(size)));
  renderer.BindCamera(camera, view);
  view.SetRenderFeature<UnlitRenderFeature>();

  auto& secondUnlit = renderer.CreateView(renderer.CreateGraphView(UVec2(size)));
  renderer.BindCamera(camera, secondUnlit);
  secondUnlit.SetRenderFeature<UnlitRenderFeature>();

  auto& wireView = renderer.CreateView(renderer.CreateGraphView(UVec2(size)));
  renderer.BindCamera(camera, wireView);
  wireView.SetRenderFeature<WireframeRenderFeature>();

  auto& forwardView = renderer.CreateView(renderer.CreateGraphView(UVec2(size)));
  renderer.BindCamera(TestCamera(scene), forwardView);
  forwardView.SetRenderFeature<ForwardRenderFeature>();

  ImageHandle rendered{}, wireframe{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    struct Readback { RenderGraphResource color, edges; };
    const auto color = view.GetResult().outputs.at(UnlitRenderFeature::ColorOutput).front().image;
    const auto edges = wireView.GetResult().outputs.at(WireframeRenderFeature::ColorOutput).front().image;
    context.graph.AddPass<Readback>("Readback Unlit material",
        [color, edges, &secondUnlit, &forwardView](RenderGraph::Builder& builder, Readback& pass)
        {
          pass.color = builder.Read(color);
          pass.edges = builder.Read(edges);
          builder.Read(secondUnlit.GetResult().outputs.at(UnlitRenderFeature::ColorOutput).front().image);
          for (const auto& eye : forwardView.GetResult().outputs.at(ForwardRenderFeature::ColorOutput))
            builder.Read(eye.image);
          builder.SetSideEffect();
        },
        [&](const Readback& pass, FrameGraphPassResources& resources,
            RenderGraphExecutePassContext&)
        {
          rendered = resources.get<RenderGraphImage>(pass.color).handle;
          wireframe = resources.get<RenderGraphImage>(pass.edges).handle;
        });
  });
  composer.Compile();

  auto resolver = provider;
  const auto pixel = [&](std::uint32_t x)
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    do
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
    Check(!resolver->GetStatistics().pending, "Multi-view material upload timed out");
    gpu.WaitIdle();
    Check(bool(rendered), "Unlit feature did not produce an output image");
    const auto pixels = gpu.ReadImage(rendered);
    Check(pixels.size() == size * size * 4, "Expected an RGBA8 output image");
    const auto index = (size / 2 * size + x) * 4;
    return std::array{std::to_integer<unsigned>(pixels[index]),
                      std::to_integer<unsigned>(pixels[index + 1]),
                      std::to_integer<unsigned>(pixels[index + 2]),
                      std::to_integer<unsigned>(pixels[index + 3])};
  };
  Check(pixel(50) == std::array{255u, 0u, 0u, 255u}, "Expected opaque red graph material");
  const auto shared = resolver->GetStatistics();
  Check(shared.meshUploads == 2, "Forward, Unlit and Wireframe should share the two mesh uploads");
  Check(shared.textureUploads == 3 && shared.bindlessUsage.sampledImages == 3,
        "The two features and eyes should share the color texture and both distinct fallback pixels");
  const auto textured = pixel(18);
  const auto near = [&textured](std::array<int, 3> expected)
  {
    for (std::size_t channel = 0; channel < expected.size(); ++channel)
      if (std::abs(int(textured[channel]) - expected[channel]) > 1)
        return false;
    return true;
  };
  Check(near({64, 128, 192}) && textured[3] == 255u,
        "Expected Unlit to sample a generated mip and encode to sRGB, got (" +
            std::to_string(textured[0]) + ", " + std::to_string(textured[1]) + ", " +
            std::to_string(textured[2]) + ", " + std::to_string(textured[3]) + ")");
  Check(pixel(32) == std::array{0u, 0u, 255u, 255u}, "Expected an untextured blue material");
  paint->SetParameter("Color", Vec3(0, 1, 0));
  Check(pixel(50) == std::array{0u, 255u, 0u, 255u}, "Expected green after changing the instance");
  texturedMaterial.SetParameter("BaseColor", Vec3(0, 1, 0));
  const auto tinted = pixel(18);
  Check(tinted[0] == 0 && std::abs(int(tinted[1]) - 128) <= 1 && tinted[2] == 0 && tinted[3] == 255,
        "Unlit render did not pick up the converted material's source tint");
  const auto originalTexture = texturedMaterial.GetTexture("baseColor");
  texturedMaterial.RemoveTexture("baseColor");
  Check(pixel(18) == std::array{0u, 255u, 0u, 255u}, "Unlit did not use the neutral texture fallback");
  texturedMaterial.SetTexture("baseColor", originalTexture);
  Check(pixel(18) == tinted, "Unlit did not bind the replacement texture");
  Check(!view.NeedsRebuild(), "Changing a material parameter invalidated the pipeline");
  Check(converted == materials->GetUnlitMaterialInstance(texturedMaterial) &&
        texturedMaterial.ResolveGraph()->shadingModel == "lighthouse.cook_torrance",
        "Rendering changed the source material or regenerated its Unlit instance");
  const auto wirePixels = gpu.ReadImage(wireframe);
  Check(wirePixels.size() == size * size * 4, "Wireframe did not produce an RGBA8 image");
  bool foundEdge = false;
  for (std::size_t offset = 0; offset < wirePixels.size(); offset += 4)
    foundEdge |= std::to_integer<unsigned>(wirePixels[offset + 2]) > 230;
  Check(foundEdge, "Wireframe did not draw the mesh with its own shader");
}
void RunImportedStereo(std::unique_ptr<IRenderDevice> device, const std::filesystem::path& asset)
{
  auto scene = Resource::LoadScene(asset,
      SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 64}}).GetDefaultScene();
  auto light = scene.CreateEntity("Regression light");
  light.Add<Transform>();
  light.Add<Light>().intensity = 1.0f;
  const auto drawCount = scene.Registry().view<MeshRender>().size();

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto camera = TestCamera(scene);
  auto provider = std::make_shared<BasicSceneProvider>(scene);
  const auto rendererHandle = composer.AddTechnique<Renderer>(composer);
  auto& renderer = *composer.GetTechnique(rendererHandle);
  renderer.SetSceneProvider(provider);
  auto& unlit = renderer.CreateView(renderer.CreateGraphView(UVec2(32)));
  renderer.BindCamera(camera, unlit);
  unlit.SetRenderFeature<UnlitRenderFeature>();
  auto& forward = renderer.CreateView(renderer.CreateGraphView(UVec2(32)));
  renderer.BindCamera(TestCamera(scene), forward);
  forward.SetRenderFeature<ForwardRenderFeature>();
  std::uint32_t outputCount = 0;
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    context.graph.AddPass<int>("Consume both camera outputs",
        [&](RenderGraph::Builder& builder, int&)
        {
          for (const auto& image : unlit.GetResult().outputs.at(UnlitRenderFeature::ColorOutput))
            builder.Read(image.image);
          for (const auto& image : forward.GetResult().outputs.at(ForwardRenderFeature::ColorOutput))
            builder.Read(image.image);
          builder.SetSideEffect();
        },
        [&](int, FrameGraphPassResources&, RenderGraphExecutePassContext&) { outputCount += 2; });
  });
  auto resolver = provider;
  composer.Compile();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
  do
  {
    composer.Render();
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
  const auto statistics = resolver->GetStatistics();
  Check(statistics.pending == 0 && statistics.failures == 0 && statistics.textureUploads != 0 &&
        statistics.meshUploads != 0 && statistics.bindlessUsage.sampledImages == statistics.textureUploads &&
        outputCount >= 2 && !unlit.NeedsRebuild() && !forward.NeedsRebuild(), "Imported multi-camera rendering failed");
  std::cout << drawCount << " draw primitives, " << outputCount << " camera pass outputs, "
            << statistics.textureUploads << " shared texture uploads, "
            << statistics.materialUploads << " material uploads, "
            << statistics.meshUploads << " mesh uploads, "
            << statistics.bindlessUsage.sampledImages << '/' << statistics.bindlessCapacity.sampledImages
            << " bindless image slots, " << statistics.bindlessUsage.samplers << '/'
            << statistics.bindlessCapacity.samplers << " sampler slots\n";
}

template <class Feature>
void RunLitMaterials(std::unique_ptr<IRenderDevice> device)
{
  const auto paint = [](std::string_view model, std::string_view outputs)
  {
    auto yaml = "version: 1\nid: test." + std::string(model) + "\nname: Test Paint\n"
        "domain: lighthouse.surface\nshadingType: lighthouse.lit\nshadingModel: " + std::string(model) +
        "\noutputs:\n" + std::string(outputs);
    return MaterialResource::FromGraph(Graph::ParseMaterialYaml(YAML::Load(yaml))).Instantiate();
  };
  auto lambert = MaterialResource::FromGraph(Graph::ParseMaterialYaml(YAML::Load(R"(
version: 1
id: test.lambert
name: Lambert Paint
domain: lighthouse.surface
shadingType: lighthouse.lit
shadingModel: lighthouse.lambert
parameters:
  Tint: {type: float3, default: [1, 0, 0]}
outputs:
  Color: {parameter: Tint}
)"))).Instantiate();
  const auto phong = paint("lighthouse.phong",
      "  DiffuseColor: {value: [0, 0, 0]}\n  SpecularColor: {value: [0, 0.5, 0]}\n");
  const auto path = std::filesystem::temp_directory_path() /
      ("lighthouse-cook-torrance-draw-" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".gltf");
  struct RemoveFixture
  {
    std::filesystem::path path;
    ~RemoveFixture() { std::error_code error; std::filesystem::remove(path, error); }
  } cleanup{path};
  std::ofstream(path) << R"({
    "asset":{"version":"2.0"},
    "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1],
                  "metallicFactor":1,"roughnessFactor":0.7}}]
  })";
  auto cookTorrance = Resource::LoadScene(path).GetMaterials().at(0);

  Mesh3D quad;
  quad.vertices = {{{-.24f, -.5f, .5f}, {0, 0, 1}, {0, 0}},
                   {{.24f, -.5f, .5f}, {0, 0, 1}, {1, 0}},
                   {{.24f, .5f, .5f}, {0, 0, 1}, {1, 1}},
                   {{-.24f, .5f, .5f}, {0, 0, 1}, {0, 1}}};
  quad.indices = {0, 1, 2, 0, 2, 3};
  auto mesh = ModelResource::FromData(quad);
  for (auto& vertex : quad.vertices)
    if (vertex.position.x > 0)
      vertex.normal = Vec3(1.0f, 0.0f, 0.0f);
  const auto smoothMesh = ModelResource::FromData(std::move(quad));
  Scene scene("Forward materials");
  const auto addObject = [&](const char* name, float x, MaterialHandle material, const ModelHandle& model)
  {
    auto entity = scene.CreateEntity(name);
    entity.Add<Transform>().SetPos({x, 0, 0});
    entity.Add<MeshRender>(model, material);
  };
  addObject("Lambert", -.6f, lambert, smoothMesh);
  if constexpr (std::is_same_v<Feature, DeferredRenderFeature>)
  {
    auto unlit = scene.CreateEntity("Unlit behind the lit surfaces");
    unlit.Add<Transform>().SetPos({.78f, 0, -.1f});
    unlit.Add<MeshRender>(mesh, MaterialResource::FromData({.baseColorFactor = {1, 0, 0, 1}}));
  }
  else
    addObject("Ignored unlit", 0, MaterialResource::FromData(), mesh);
  addObject("Phong", 0, phong, mesh);
  addObject("Cook-Torrance", .6f, cookTorrance, mesh);
  auto light = scene.CreateEntity("Key light");
  light.Add<Transform>();
  light.Add<Light>().intensity = 1.5f;
  scene.CreateEntity("Disabled light").Add<Light>().enabled = false;

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto camera = TestCamera(scene);
  auto provider = std::make_shared<BasicSceneProvider>(scene);
  const auto technique = composer.AddTechnique<Renderer>(composer);
  auto& renderer = *composer.GetTechnique(technique);
  renderer.SetSceneProvider(provider);
  auto& view = renderer.CreateView(renderer.CreateGraphView(UVec2(size)));
  renderer.BindCamera(camera, view);
  view.SetRenderFeature<Feature>();
  ImageHandle rendered{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    const auto color = view.GetResult().outputs.at(Feature::ColorOutput).front().image;
    context.graph.AddPass<RenderGraphResource>("Readback Forward materials",
        [color](RenderGraph::Builder& builder, RenderGraphResource& image)
        {
          image = builder.Read(color);
          builder.SetSideEffect();
        },
        [&](RenderGraphResource image, FrameGraphPassResources& resources, RenderGraphExecutePassContext&)
        {
          rendered = resources.get<RenderGraphImage>(image).handle;
        });
  });
  auto resolver = provider;
  const auto renderFrame = [&]
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
    Check(resolver->GetStatistics().pending == 0, "Forward material upload timed out");
  };
  const auto render = [&]
  {
    composer.Compile();
    renderFrame();
    gpu.WaitIdle();
    return gpu.ReadImage(rendered);
  };
  const auto lit = render();
  const auto channel = [](const auto& pixels, std::size_t x, std::size_t component)
  {
    return std::to_integer<unsigned>(pixels.at((size / 2 * size + x) * 4 + component));
  };
  if constexpr (std::is_same_v<Feature, DeferredRenderFeature>)
    Check(channel(lit, 63, 0) > 240 && channel(lit, 63, 2) < 10,
          "The Unlit fullscreen draw should affect only its own stencil pixels");
  Check(channel(lit, 13, 0) > 40 && channel(lit, 13, 1) < 10, "Lambert did not shade the red object");
  Check(channel(lit, 8, 0) > channel(lit, 18, 0) + 20, "Forward did not interpolate the Lambert vertex normals");
  Check(channel(lit, 32, 1) > 40 && channel(lit, 32, 0) < 10, "Phong did not produce the green highlight");
  Check(channel(lit, 51, 2) > 40 && channel(lit, 51, 0) < 10, "Cook–Torrance did not shade the blue metal");

  lambert.SetParameter("Tint", Vec3(0, 1, 0));
  renderFrame();
  gpu.WaitIdle();
  const auto updated = gpu.ReadImage(rendered);
  Check(channel(updated, 13, 1) > 40 && channel(updated, 13, 0) < 10 && !view.NeedsRebuild(),
        "Forward should update a material instance without rebuilding the graph");

  const auto packedSample = [&](std::byte green, std::byte blue)
  {
    const auto texture = TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
        {std::byte{0}, green, blue, std::byte{255}}));
    cookTorrance.SetTexture("metallicTexture", texture);
    cookTorrance.SetTexture("roughnessTexture", texture);
    renderFrame();
    gpu.WaitIdle();
    return gpu.ReadImage(rendered);
  };
  const auto rough = packedSample(std::byte{255}, std::byte{255});
  Check(channel(rough, 51, 2) == channel(lit, 51, 2),
        "The red channel should not affect either packed factor");
  const auto smooth = packedSample(std::byte{128}, std::byte{255});
  Check(std::abs(int(channel(smooth, 51, 2)) - int(channel(rough, 51, 2))) > 5,
        "The packed green channel did not affect roughness");
  const auto dielectric = packedSample(std::byte{128}, std::byte{0});
  Check(channel(dielectric, 51, 0) > channel(smooth, 51, 0) + 5 && !view.NeedsRebuild(),
        "The packed blue channel did not affect metallic without a rebuild");

  const auto normalTexture = TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
      {std::byte{255}, std::byte{128}, std::byte{128}, std::byte{255}}));
  cookTorrance.SetTexture("normalTexture", normalTexture);
  renderFrame();
  gpu.WaitIdle();
  const auto mapped = gpu.ReadImage(rendered);
  Check(channel(mapped, 51, 2) < channel(dielectric, 51, 2) && !view.NeedsRebuild(),
        "A grazing normal map should reduce direct lighting without a rebuild");

  light.Get<Transform>().SetRotEuler({glm::pi<float>(), 0, 0});
  renderFrame();
  gpu.WaitIdle();
  const auto rotated = gpu.ReadImage(rendered);
  Check(channel(rotated, 13, 1) == 0 && !view.NeedsRebuild(),
        "Rotating the light away should update lighting without a rebuild");

  light.Get<Transform>().SetRotEuler(Vec3(0));
  light.Get<Light>().enabled = false;
  renderFrame();
  gpu.WaitIdle();
  const auto dark = gpu.ReadImage(rendered);
  Check(channel(dark, 13, 0) == 0 && channel(dark, 32, 1) == 0 && channel(dark, 51, 2) == 0,
        "Lit materials should be dark after disabling the light without a rebuild");
  light.Get<Light>().enabled = true;
  renderFrame();
  gpu.WaitIdle();
  Check(channel(gpu.ReadImage(rendered), 13, 1) > 40 && !view.NeedsRebuild(),
        "Re-enabling the light should restore illumination without a rebuild");
  light.Get<Light>().enabled = false;
  cookTorrance.SetParameter("Emissive", Vec3(1, 1, 1));
  cookTorrance.SetTexture("emissiveTexture", TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
      {std::byte{0}, std::byte{128}, std::byte{0}, std::byte{255}})));
  renderFrame();
  gpu.WaitIdle();
  const auto emissive = gpu.ReadImage(rendered);
  Check(channel(emissive, 51, 1) > 50 && channel(emissive, 51, 0) == 0 && !view.NeedsRebuild(),
        "Emission must use the texture and remain visible with no enabled lights");
}

}

int main(int argc, char** argv)
try
{
#ifdef LIGHTHOUSE_TEST_VULKAN
  if (argc > 2 && std::string_view(argv[2]) == "TrackingSystems")
  {
    Config config;
    config.AddRenderBackend<VulkanBackend>();
    const auto result = Run<TrackingApplication>(config);
    if (result)
      return result;
    std::vector<int> expected{1, 2};
    const std::array<int, 6> frame{11, 12, Gameplay, PreRender, RenderGraphExecuted, PostRender};
    for (int i = 0; i < 4; ++i)
      expected.insert(expected.end(), frame.begin(), frame.end());
    expected.insert(expected.end(), {22, 21});
    Check(TrackingApplication::log->calls == expected,
          "Application lifecycle order was incorrect or rendered more than once");
    return 0;
  }
#endif
  const auto name = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
  std::unique_ptr<Lighthouse::IGraphicsBackend> backend;
#ifdef LIGHTHOUSE_TEST_OPENGL
  if (name == "OpenGL")
    backend = std::make_unique<Lighthouse::OpenGLBackend>();
#endif
#ifdef LIGHTHOUSE_TEST_VULKAN
  if (name == "Vulkan")
    backend = std::make_unique<Lighthouse::VulkanBackend>();
#endif
  Check(bool(backend), "Requested graphics backend was not compiled");
  std::string diagnostic;
  if (!backend->Initialize(diagnostic))
    throw std::runtime_error(diagnostic);
  auto device = backend->CreateDevice({.applicationName = "Lighthouse graph material test",
      .queues = {{.capabilities = Lighthouse::RenderQueueCapability::Graphics |
                                  Lighthouse::RenderQueueCapability::Transfer,
                  .minCount = 1}}});
  const auto mode = argc > 2 ? std::string_view(argv[2]) : std::string_view{};
  if (mode == "ResourcePrimitives")
    RunResourcePrimitives(*device, name == "Vulkan");
  else if (mode == "RejectExtended")
  {
    RenderGraphComposer composer(std::move(device));
    auto handle = composer.AddTechnique<Renderer>(composer);
    composer.GetTechnique(handle)->SetSceneProvider(std::make_shared<BasicSceneProvider>(Scene{"Unsupported device"}));
    bool rejected = false;
    try { composer.Compile(); }
    catch (const std::runtime_error& error)
    {
      rejected = std::string_view(error.what()).find("requires bindless rendering") !=
          std::string_view::npos;
    }
    Check(rejected, "Expected an actionable Extended error for a device without bindless rendering");
  }
  else if (mode == "CameraBindings" || mode == "WindowCameraBindings")
    RunCameraBindings(std::move(device), mode == "WindowCameraBindings");
  else if (mode == "SplitScreen")
    RunSplitScreen(std::move(device));
  else if (mode == "ProviderUploads")
    RunProviderUploads(std::move(device));
  else if (mode == "ImportedStereo" && argc > 3)
    RunImportedStereo(std::move(device), argv[3]);
  else if (mode == "Forward")
    RunLitMaterials<ForwardRenderFeature>(std::move(device));
  else if (mode == "Deferred")
    RunLitMaterials<DeferredRenderFeature>(std::move(device));
  else
    Run(std::move(device));
  device.reset();
  backend->Shutdown();
  return 0;
}
catch (const std::exception& error)
{
  std::cerr << error.what() << '\n';
  return 1;
}
