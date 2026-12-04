#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#include <Lighthouse/Extended/Rendering/Bloom.hpp>
#include <Lighthouse/Extended/Rendering/EnvironmentProviders.hpp>
#include <Lighthouse/Extended/Rendering/ForwardRendering.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/SceneProvider.hpp>
#include <Lighthouse/Extended/Resources/Resources.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#include <cstring>
#include <iostream>

using namespace Lighthouse;
void Check(bool value, const char* message)
{
  if (!value)
    throw std::runtime_error(message);
}
int main(int argc, char** argv)
{
  try
  {
    const bool gl = argc > 1 && std::string_view(argv[1]) == "--opengl";
    std::unique_ptr<IGraphicsBackend> backend;
    if (gl)
      backend = std::make_unique<OpenGLBackend>();
    else
      backend = std::make_unique<VulkanBackend>();
    std::string diagnostic;
    if (!backend->Initialize(diagnostic))
      throw std::runtime_error(diagnostic);
    {
      auto native = backend->CreateDevice(
          {.applicationName = "Forward stereo test",
           .queues = {{.capabilities = RenderQueueCapability::Graphics |
                                       RenderQueueCapability::Compute |
                                       RenderQueueCapability::Transfer,
                       .minCount = 1}}});
      const bool multiview = native->GetCapabilities().multiView;
      RenderGraphComposer composer(std::move(native));
      auto& gpu = *composer.GetRenderDevice();
      Scene scene("Stereo test");
      Mesh3D triangle;
      triangle.vertices = {{{-.6f, -.5f, 0}, {0, 0, 1}, {0, 0}},
                           {{.6f, -.5f, 0}, {0, 0, 1}, {1, 0}},
                           {{0, .6f, 0}, {0, 0, 1}, {.5f, 1}}};
      triangle.indices = {0, 1, 2};
      auto entity = scene.CreateEntity("Triangle");
      entity.Add<Transform>();
      auto& mesh = entity.Add<MeshRender>();
      mesh.mesh = ModelResource::FromData(std::move(triangle));
      MaterialAsset red;
      red.baseColorFactor = {1, .04f, .02f, 1};
      red.emissiveFactor = {1, .01f, .01f};
      mesh.material = MaterialResource::FromData(red);
      auto store = std::make_shared<SceneRenderStore>(scene);
      std::array<ImageHandle, 2> images;
      std::array<ImageViewHandle, 2> imageViews;
      for (int i = 0; i < 2; ++i)
      {
        images[i] = gpu.CreateImage({.width = 128,
                                     .height = 128,
                                     .format = ImageFormat::RGBA8,
                                     .usage = {ImageUsage::ColorAttachment,
                                               ImageUsage::TransferSource}});
        imageViews[i] = gpu.CreateImageView({.image = images[i]});
      }
      auto ref = composer.AddTechnique<Renderer>(&composer);
      auto* renderer = composer.GetTechnique<Renderer>(ref);
      auto& view = renderer->CreateView(std::make_shared<GraphRenderOutput>(
          [&](TechniqueBuildContext& ctx, const RenderViewFamily& family)
          {
            RenderOutputTargets targets;
            for (int i = 0; i < 2; ++i)
            {
              auto image = ctx.graph.Import(
                  "Stereo output",
                  ImportedRenderGraphImage::Desc{
                      128, 128, ImageFormat::RGBA8,
                      ImageUsage::ColorAttachment | ImageUsage::TransferSource},
                  ImportedRenderGraphImage{imageViews[i],
                                           images[i],
                                           {},
                                           gpu.GetImageLayout(images[i])});
              targets.push_back({family.views[i].id,
                                 image,
                                 0,
                                 0,
                                 {0, 0, 128, 128},
                                 ImageFormat::RGBA8,
                                 RenderColorEncoding::SRGB,
                                 RenderTargetKind::ImportedImage});
            }
            return targets;
          }));
      auto& feature = view.SetRenderFeature<ForwardRenderFeature>();
      feature.AddProvider<SceneProvider>(store);
      feature.SetMultiviewEnabled(false);
      // A tiny synthetic environment exercises per-layer sky writes without
      // external assets.
      std::vector<std::byte> sky(4 * 2 * 4 * sizeof(float));
      for (std::size_t i = 0; i < sky.size() / sizeof(float); ++i)
      {
        float value = i % 4 == 3 ? 1.f : .08f;
        std::memcpy(sky.data() + i * sizeof(float), &value, sizeof(value));
      }
      auto environment = std::make_shared<HDRIEnvironment>(Image::FromData(
          ImageData({4, 2}, ImageFormat::RGBA32f, std::move(sky))));
      feature.SetEnvironmentProvider<EnvironmentProvider>(
          std::make_shared<HDRISkyProvider>(environment));
      RenderViewFamily family;
      family.grouping = RenderViewGrouping::Stereo;
      for (int i = 0; i < 2; ++i)
      {
        RenderViewData eye;
        eye.id = 101 + i;
        eye.role = i ? RenderViewRole::RightEye : RenderViewRole::LeftEye;
        eye.resolution = {128, 128};
        eye.cameraPosition = {i ? .1f : -.1f, 0, 2};
        eye.view = glm::translate(Mat4(1), -eye.cameraPosition);
        eye.projection = glm::frustumRH_ZO(i ? -.13f : -.1f, i ? .1f : .13f,
                                           -.12f, .12f, .1f, 10.f);
        family.views.push_back(eye);
      }
      view.SetViewSource([&] { return family; });
      renderer->Update(0);
      composer.Compile();
      composer.Render();
      gpu.WaitIdle();
      std::array<std::vector<std::byte>, 2> baseline{gpu.ReadImage(images[0]),
                                                     gpu.ReadImage(images[1])};
      Check(baseline[0] != baseline[1],
            "Stereo eyes ignored their different views/projections");
      auto redPixels = [](const auto& pixels)
      {
        int red = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
          if (std::to_integer<int>(pixels[i]) > 100 &&
              std::to_integer<int>(pixels[i]) >
                  2 * std::to_integer<int>(pixels[i + 1]))
            ++red;
        return red;
      };
      Check(redPixels(baseline[0]) > 20 && redPixels(baseline[1]) > 20,
            "Forward stereo geometry was not visible in both eyes");
      // Refresh after output acquisition, without a CPU Update or graph
      // rebuild.
      const auto original = family.views[0].view;
      family.views[0].view = glm::translate(original, Vec3(.5f, 0, 0));
      composer.Render();
      gpu.WaitIdle();
      Check(gpu.ReadImage(images[0]) != baseline[0],
            "Frame preparation used stale eye matrices");
      family.views[0].view = original;
      feature.SetMultiviewEnabled(true);
      composer.Compile();
      const auto dot = composer.GetRenderGraph().Dot();
      Check((dot.find("Forward multiview scene geometry") !=
             std::string::npos) == multiview,
            "Incorrect multiview capability fallback");
      composer.Render();
      gpu.WaitIdle();
      for (int eye = 0; eye < 2; ++eye)
      {
        const auto pixels = gpu.ReadImage(images[eye]);
        std::uint64_t difference = 0;
        for (std::size_t i = 0; i < pixels.size(); ++i)
          difference += std::abs(std::to_integer<int>(pixels[i]) -
                                 std::to_integer<int>(baseline[eye][i]));
        Check(double(difference) / pixels.size() < .2,
              "Multiview output differs from per-eye reference");
      }
      // Layer-aware bloom must remain isolated and accept the shared HDR array.
      feature.AddForwardPostProcess<Bloom>(BloomSettings{
          .Threshold = .2f, .SoftKnee = .5f, .Intensity = .3f, .MipCount = 3});
      composer.Compile();
      composer.Render();
      gpu.WaitIdle();
      for (int eye = 0; eye < 2; ++eye)
        Check(redPixels(gpu.ReadImage(images[eye])) > 20,
              "Bloom lost a stereo layer");
      // Per-entity visibility must hide a lost tracked object without
      // recompilation.
      scene.Registry().get<MeshRender>(entity.ID()).visible = false;
      composer.Render();
      gpu.WaitIdle();
      for (auto image : images)
        Check(redPixels(gpu.ReadImage(image)) == 0,
              "Hidden tracked object still rendered");
      composer.GetRenderGraph().Clear();
      composer.RemoveTechnique(ref);
      store.reset();
      for (int i = 0; i < 2; ++i)
      {
        gpu.DestroyImageView(imageViews[i]);
        gpu.DestroyImage(images[i]);
      }
      std::cout << "Forward stereo, late matrices, multiview equivalence, sky "
                   "layers, bloom and visibility passed ("
                << (gl ? "OpenGL" : "Vulkan") << ")\n";
    }
    backend->Shutdown();
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
