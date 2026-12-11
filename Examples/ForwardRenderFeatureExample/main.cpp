#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Engine/Engine.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace
{
using namespace Lighthouse;

std::filesystem::path assetPath;

Scene MakeScene()
{
  auto scene = Scene::LoadScene(assetPath);
  const auto addLight = [&](const char* name, Vec3 rotation, Vec3 color, float intensity)
  {
    auto entity = scene.CreateEntity(name);
    entity.Add<Transform>().SetRotEuler(rotation);
    auto& light = entity.Add<Light>();
    light.color = color;
    light.intensity = intensity;
  };
  addLight("Key", {-.32f, -.32f, 0}, {1.0f, .94f, .86f}, 3.0f);
  addLight("Fill", {.32f, .70f, 0}, {.72f, .83f, 1.0f}, 1.6f);
  addLight("Rim", {-.25f, 2.24f, 0}, {.8f, .88f, 1.0f}, 2.0f);
  return scene;
}

RenderViewFamily MakeView(std::uint32_t width, std::uint32_t height)
{
  const auto aspect = float(width) / float(height);
  const Vec3 eye{.45f, .20f, std::max(4.7f, 4.7f / aspect)};
  return {{RenderViewData{.id = 1,
      .view = glm::lookAtRH(eye, Vec3(0), Vec3(0, 1, 0)),
      .projection = glm::perspectiveRH_ZO(glm::radians(31.0f), aspect, .1f, eye.z + 20.0f),
      .cameraPosition = eye, .resolution = {width, height}}}};
}

class ForwardRenderFeatureExample final : public IApplicationExtended
{
public:
  void OnStartExtended() override
  {
    auto& composer = GetComposer();
    const auto handle = composer.CreateWindowView({
        .title = "Forward Render Feature | Damaged Helmet",
        .width = 1200, .height = 780});
    m_window = composer.GetView<WindowView>(handle);
    const auto size = m_window->GetWindow()->GetFramebufferSize();
    m_resolution = {std::max(size.width, 1u), std::max(size.height, 1u)};

    auto provider = std::make_shared<SceneProvider>(*composer.GetRenderDevice());
    provider->AddProvider<SceneMeshView>();
    provider->AddProvider<SceneLightView>();
    provider->SetScene(MakeScene());
    m_view = &GetRenderer().CreateGraphOutputView();
    m_view->SetViewFamily(MakeView(m_resolution.x, m_resolution.y));
    m_view->SetRenderFeature<ForwardRenderFeature>(std::move(provider));

    composer.AddLambdaTechnique([this](TechniqueBuildContext& context)
    {
      const auto& color = m_view->GetResult().outputs.at(ForwardRenderFeature::ColorOutput).front();
      struct Pass
      {
        RenderGraphResource source, window;
        UVec2 size;
      };
      context.graph.AddPass<Pass>("Present Forward helmet",
          [&](RenderGraph::Builder& builder, Pass& pass)
          {
            pass.source = builder.Read(color.image);
            pass.window = builder.Write(m_window->GetAcquiredImageAsRGResource());
            pass.size = {color.viewport.width, color.viewport.height};
            builder.SetSideEffect();
          },
          [](const Pass& pass, FrameGraphPassResources& resources, RenderGraphExecutePassContext& execute)
          {
            const auto& source = resources.get<RenderGraphImage>(pass.source);
            const auto& window = resources.get<ImportedOutputImage>(pass.window);
            if (!window.currentImage)
              return;
            auto& commands = *execute.commandList;
            TransitionImage(commands, source.handle, source.layout, ImageLayout::TransferSource, source.subresource);
            TransitionImage(commands, window.currentImage, window.layout, ImageLayout::TransferDestination);
            commands.BlitImage(source.handle, window.currentImage,
                {.srcOffsets = {UVec3(0), UVec3(pass.size, 1)},
                 .dstOffsets = {UVec3(0), UVec3(pass.size, 1)}}, ImageFilter::Nearest);
          });
    });
    composer.Compile();
  }

  void OnUpdate(float) override
  {
    const auto size = m_window->GetWindow()->GetFramebufferSize();
    if (size.width == 0 || size.height == 0)
      return;
    if (m_resolution != UVec2(size.width, size.height))
    {
      m_resolution = {size.width, size.height};
      m_view->SetViewFamily(MakeView(m_resolution.x, m_resolution.y));
      GetComposer().GetRenderDevice()->WaitIdle();
      GetComposer().Compile();
    }
    GetComposer().Render();
  }

private:
  WindowView* m_window{};
  GraphOutputView* m_view{};
  UVec2 m_resolution{};
};
} // namespace

int main(int argc, char** argv)
{
  if (argc > 2)
  {
    std::cerr << "Usage: ForwardRenderFeatureExample [model.gltf|model.glb]\n";
    return 2;
  }
  assetPath = argc == 2 ? std::filesystem::path(argv[1])
                       : std::filesystem::path(LIGHTHOUSE_FORWARD_EXAMPLE_ASSETS) / "DamagedHelmet.gltf";
  Lighthouse::Config config{.name = "Forward Render Feature Example",
      .graphics = {.selection = Lighthouse::BackendSelection::FirstAvailable}};
  config.AddIOBackend<Lighthouse::GLFWBackend>();
  config.graphics.requirements.Require(Lighthouse::GraphicsFeature::BindlessResources);
#ifdef LIGHTHOUSE_FORWARD_EXAMPLE_VULKAN
  config.AddRenderBackend<Lighthouse::VulkanBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "This Lighthouse Extended example requires a build with Vulkan bindless rendering.\n";
    return 2;
  }
  return Lighthouse::Run<ForwardRenderFeatureExample>(config);
}
