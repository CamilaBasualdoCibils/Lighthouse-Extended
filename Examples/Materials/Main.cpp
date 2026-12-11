#include <Lighthouse/Backends/IO/GLFW/GLFWBackend.hpp>
#include <Lighthouse/Engine/Engine.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#ifdef LIGHTHOUSE_MATERIALS_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_MATERIALS_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

namespace
{
using namespace Lighthouse;
namespace Graph = Extended::Materials;

ModelHandle MakeSphere()
{
  constexpr std::uint32_t rings = 48;
  constexpr std::uint32_t segments = 96;
  Mesh3D mesh;
  for (std::uint32_t ring = 0; ring <= rings; ++ring)
  {
    const auto v = float(ring) / rings;
    const auto latitude = glm::pi<float>() * v;
    const auto radius = std::sin(latitude);
    for (std::uint32_t segment = 0; segment <= segments; ++segment)
    {
      const auto u = float(segment) / segments;
      const auto longitude = glm::two_pi<float>() * u;
      const Vec3 position{radius * std::cos(longitude), std::cos(latitude), radius * std::sin(longitude)};
      mesh.vertices.push_back({position, position, {u, v}});
    }
  }
  for (std::uint32_t ring = 0; ring < rings; ++ring)
    for (std::uint32_t segment = 0; segment < segments; ++segment)
    {
      const auto first = ring * (segments + 1) + segment;
      const auto next = first + segments + 1;
      if (ring > 0)
        mesh.indices.insert(mesh.indices.end(), {first, first + 1, next});
      if (ring + 1 < rings)
        mesh.indices.insert(mesh.indices.end(), {first + 1, next + 1, next});
    }
  return ModelResource::FromData(std::move(mesh));
}

MaterialHandle MakeMaterial(const char* id, const char* name, const char* model,
                            Graph::ParameterValues properties)
{
  Graph::Material material{.id = id, .name = name,
      .domain = "lighthouse.surface", .shadingType = "lighthouse.lit", .shadingModel = model};
  for (const auto& [property, value] : properties)
  {
    material.parameters.emplace(property, Graph::MaterialParameter{Graph::TypeOf(value), value});
    material.graph.outputs.emplace(property, Graph::ParameterReference{property});
  }
  return MaterialResource::FromGraph(std::move(material)).Instantiate();
}

Scene MakeScene()
{
  Scene scene("Forward material spheres");
  const auto sphere = MakeSphere();
  const std::array materials{
      MakeMaterial("example.lambert.terracotta", "Terracotta", "lighthouse.lambert",
                   {{"Color", Vec3(.76f, .22f, .10f)}}),
      MakeMaterial("example.phong.jade", "Glazed Jade", "lighthouse.phong",
                   {{"DiffuseColor", Vec3(.045f, .35f, .19f)},
                    {"SpecularColor", Vec3(.30f, .38f, .31f)}, {"Shininess", 40.0f}}),
      MakeMaterial("example.cook_torrance.brass", "Brushed Brass", "lighthouse.cook_torrance",
                   {{"BaseColor", Vec3(.83f, .54f, .18f)}, {"Metallic", 1.0f}, {"Roughness", .36f}}),
      MakeMaterial("example.lambert.indigo", "Indigo", "lighthouse.lambert",
                   {{"Color", Vec3(.08f, .16f, .64f)}}),
      MakeMaterial("example.phong.rose", "Rose Enamel", "lighthouse.phong",
                   {{"DiffuseColor", Vec3(.59f, .10f, .23f)},
                    {"SpecularColor", Vec3(.55f, .42f, .48f)}, {"Shininess", 128.0f}}),
      MakeMaterial("example.cook_torrance.silver", "Satin Silver", "lighthouse.cook_torrance",
                   {{"BaseColor", Vec3(.64f, .72f, .80f)}, {"Metallic", 1.0f}, {"Roughness", .54f}}),
  };
  for (std::size_t i = 0; i < materials.size(); ++i)
  {
    auto sphereEntity = scene.CreateEntity(materials[i].ResolveGraph()->name);
    sphereEntity.Add<Transform>().SetPos({(float(i % 3) - 1.0f) * 2.55f, (i < 3 ? 1.2f : -1.2f), 0});
    sphereEntity.Add<MeshRender>(sphere, materials[i]);
  }

  const auto addLight = [&](const char* name, Vec3 rotation, Vec3 color, float intensity)
  {
    auto entity = scene.CreateEntity(name);
    entity.Add<Transform>().SetRotEuler(rotation);
    auto& light = entity.Add<Light>();
    light.color = color;
    light.intensity = intensity;
  };
  addLight("Key", {-.52f, -.50f, 0}, {1.0f, .93f, .82f}, 2.4f);
  addLight("Fill", {.38f, .67f, 0}, {.67f, .81f, 1.0f}, .85f);
  addLight("Rim", {-.45f, 2.1f, 0}, {.82f, .89f, 1.0f}, 1.6f);
  return scene;
}

RenderViewFamily MakeView(std::uint32_t width, std::uint32_t height)
{
  const auto aspect = float(width) / float(height);
  const Vec3 eye{0, 0, std::max(10.0f, 14.0f / aspect)};
  return {{RenderViewData{.id = 1,
      .view = glm::lookAtRH(eye, Vec3(0), Vec3(0, 1, 0)),
      .projection = glm::perspectiveRH_ZO(glm::radians(31.0f), aspect, .1f, eye.z + 20.0f),
      .cameraPosition = eye, .resolution = {width, height}}}};
}

class MaterialsExample final : public IApplicationExtended
{
public:
  void OnStartExtended() override
  {
    auto& composer = GetComposer();
    const auto handle = composer.CreateWindowView({
        .title = "Lighthouse Materials | Lambert, Phong, Cook–Torrance",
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
      context.graph.AddPass<Pass>("Present Forward materials",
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

int main()
{
  Lighthouse::Config config{.name = "Lighthouse Materials",
      .graphics = {.selection = Lighthouse::BackendSelection::FirstAvailable}};
  config.AddIOBackend<Lighthouse::GLFWBackend>();
  config.graphics.requirements.Require(Lighthouse::GraphicsFeature::BindlessResources);
#ifdef LIGHTHOUSE_MATERIALS_VULKAN
  config.AddRenderBackend<Lighthouse::VulkanBackend>();
#endif
  if (config.graphics.backends.empty())
  {
    std::cerr << "This Lighthouse Extended example requires a build with Vulkan bindless rendering.\n";
    return 2;
  }
  return Lighthouse::Run<MaterialsExample>(config);
}
