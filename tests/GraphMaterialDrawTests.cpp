#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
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
#include <fstream>
#include <iostream>
#include <stdexcept>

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

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto provider = std::make_shared<SceneProvider>(gpu);
  provider->AddProvider<SceneMeshView>(true);
  provider->SetScene(std::move(scene));
  const auto technique = composer.AddTechnique<Renderer>();
  auto& view = composer.GetTechnique(technique)->CreateGraphOutputView();
  view.SetViewFamily(RenderViewFamily{{RenderViewData{.id = 1, .resolution = {size, size}}}});
  view.SetRenderFeature<UnlitRenderFeature>(provider, materials);

  auto& wireView = composer.GetTechnique(technique)->CreateGraphOutputView();
  wireView.SetViewFamily(RenderViewFamily{{RenderViewData{.id = 2, .resolution = {size, size}}}});
  wireView.SetRenderFeature<WireframeRenderFeature>(provider);

  ImageHandle rendered{}, wireframe{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    struct Readback { RenderGraphResource color, edges; };
    const auto color = view.GetResult().outputs.at(UnlitRenderFeature::ColorOutput).front().image;
    const auto edges = wireView.GetResult().outputs.at(WireframeRenderFeature::ColorOutput).front().image;
    context.graph.AddPass<Readback>("Readback Unlit material",
        [color, edges](RenderGraph::Builder& builder, Readback& pass)
        {
          pass.color = builder.Read(color);
          pass.edges = builder.Read(edges);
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

  const auto pixel = [&](std::uint32_t x)
  {
    composer.Render();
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
void RunForward(std::unique_ptr<IRenderDevice> device)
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
  addObject("Ignored unlit", 0, MaterialResource::FromData(), mesh);
  addObject("Phong", 0, phong, mesh);
  addObject("Cook-Torrance", .6f, cookTorrance, mesh);
  auto light = scene.CreateEntity("Key light");
  light.Add<Transform>();
  light.Add<Light>().intensity = 1.5f;
  scene.CreateEntity("Disabled light").Add<Light>().enabled = false;

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto provider = std::make_shared<SceneProvider>(gpu);
  provider->AddProvider<SceneMeshView>();
  provider->SetScene(scene);
  provider->AddProvider<SceneLightView>();

  const auto technique = composer.AddTechnique<Renderer>();
  auto& view = composer.GetTechnique(technique)->CreateGraphOutputView();
  view.SetViewFamily({{RenderViewData{.id = 1, .cameraPosition = {0, 0, 2}, .resolution = {size, size}}}});
  view.SetRenderFeature<ForwardRenderFeature>(provider);
  ImageHandle rendered{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    const auto color = view.GetResult().outputs.at(ForwardRenderFeature::ColorOutput).front().image;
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
  const auto render = [&]
  {
    composer.Compile();
    composer.Render();
    gpu.WaitIdle();
    return gpu.ReadImage(rendered);
  };
  const auto lit = render();
  const auto channel = [](const auto& pixels, std::size_t x, std::size_t component)
  {
    return std::to_integer<unsigned>(pixels.at((size / 2 * size + x) * 4 + component));
  };
  Check(channel(lit, 13, 0) > 40 && channel(lit, 13, 1) < 10, "Lambert did not shade the red object");
  Check(channel(lit, 8, 0) > channel(lit, 18, 0) + 20, "Forward did not interpolate the Lambert vertex normals");
  Check(channel(lit, 32, 1) > 40 && channel(lit, 32, 0) < 10, "Phong did not produce the green highlight");
  Check(channel(lit, 51, 2) > 40 && channel(lit, 51, 0) < 10, "Cook–Torrance did not shade the blue metal");

  lambert.SetParameter("Tint", Vec3(0, 1, 0));
  composer.Render();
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
    composer.Render();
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
  composer.Render();
  gpu.WaitIdle();
  const auto mapped = gpu.ReadImage(rendered);
  Check(channel(mapped, 51, 2) < channel(dielectric, 51, 2) && !view.NeedsRebuild(),
        "A grazing normal map should reduce direct lighting without a rebuild");

  scene.Registry().get<Light>(light.ID()).enabled = false;
  provider->SetScene(scene);
  const auto dark = render();
  Check(channel(dark, 13, 0) == 0 && channel(dark, 32, 1) == 0 && channel(dark, 51, 2) == 0,
        "Forward materials should be dark with no enabled lights");
  cookTorrance.SetParameter("Emissive", Vec3(1, 1, 1));
  cookTorrance.SetTexture("emissiveTexture", TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
      {std::byte{0}, std::byte{128}, std::byte{0}, std::byte{255}})));
  composer.Render();
  gpu.WaitIdle();
  const auto emissive = gpu.ReadImage(rendered);
  Check(channel(emissive, 51, 1) > 50 && channel(emissive, 51, 0) == 0 && !view.NeedsRebuild(),
        "Emission must use the texture and remain visible with no enabled lights");
}

}

int main(int argc, char** argv)
try
{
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
  if (argc > 2 && std::string_view(argv[2]) == "Forward")
    RunForward(std::move(device));
  else
    Run(std::move(device));
  backend->Shutdown();
  return 0;
}
catch (const std::exception& error)
{
  std::cerr << error.what() << '\n';
  return 1;
}
