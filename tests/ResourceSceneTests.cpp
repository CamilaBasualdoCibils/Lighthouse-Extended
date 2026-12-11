#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <cmath>
#include <array>
#include <chrono>
#include <fstream>
#include <span>
#include <sstream>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>
#include <gtest/gtest.h>

using namespace Lighthouse;
namespace
{
void WriteGLB(const std::filesystem::path& path, std::string json,
              std::span<const unsigned char> binary = {})
{
  while (json.size() % 4)
    json += ' ';
  std::ofstream output(path, std::ios::binary);
  const auto word = [&](std::uint32_t value)
  {
    const std::array bytes{static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
                           static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24)};
    output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  };
  output.write("glTF", 4);
  word(2);
  const auto binarySize = static_cast<std::uint32_t>((binary.size() + 3) / 4 * 4);
  word(20 + static_cast<std::uint32_t>(json.size()) + (binary.empty() ? 0 : 8 + binarySize));
  word(static_cast<std::uint32_t>(json.size()));
  output.write("JSON", 4);
  output.write(json.data(), json.size());
  if (!binary.empty())
  {
    word(binarySize);
    output.write("BIN\0", 4);
    output.write(reinterpret_cast<const char*>(binary.data()), binary.size());
    for (auto i = binary.size(); i < binarySize; ++i)
      output.put(0);
  }
}

class ResourceSceneTest : public testing::Test
{
protected:
  std::filesystem::path directory =
      std::filesystem::temp_directory_path() /
      ("lighthouse-model-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  void SetUp() override
  {
    std::filesystem::create_directory(directory);
    std::ofstream(directory / "model.gltf") << R"({
      "asset":{"version":"2.0"}, "scene":1,
      "nodes":[{"name":"Root"}],
      "scenes":[{"name":"First","nodes":[0]}, {"name":"Second","nodes":[0]}]
    })";
    std::ofstream(directory / "bad.gltf") << "invalid gltf";
  }
  void TearDown() override
  {
    std::error_code error;
    std::filesystem::remove_all(directory, error);
  }
};
} // namespace

TEST_F(ResourceSceneTest, OwnsLoadedAssetAndPreservesScenes)
{
  const auto path = directory / "model.gltf";
  auto model = Resource::LoadScene(path);
  auto alias = model;
  auto source = std::get<Resource::GLTFScene>(model.GetSource());
  ASSERT_NE(source.asset, nullptr);
  EXPECT_EQ(source.path, path);
  ASSERT_EQ(source.asset->scenes.size(), 2u);
  EXPECT_EQ(source.asset->scenes[1].name, "Second");
  EXPECT_EQ(source.asset->defaultScene, 1u);
  EXPECT_EQ(model.GetRevision(), 1u);
  EXPECT_EQ(model, alias);
  EXPECT_NE(model.GetID(), Resource::LoadScene(path).GetID());
  const auto id = model.GetID();
  alias.UpdateGLTF(path);
  EXPECT_EQ(model.GetID(), id);
  EXPECT_EQ(model.GetRevision(), 2u);
  EXPECT_NE(source.asset,
            std::get<Resource::GLTFScene>(model.GetSource()).asset);
  std::filesystem::remove(path);
  EXPECT_EQ(source.asset->nodes[0].name, "Root");
}

TEST_F(ResourceSceneTest, LoadErrorsLeaveExistingResourceUnchanged)
{
  auto model = Resource::LoadScene(directory / "model.gltf");
  auto source = std::get<Resource::GLTFScene>(model.GetSource());
  EXPECT_THROW(Resource::LoadScene({}), std::invalid_argument);
  EXPECT_THROW(Resource::LoadScene(directory / "missing.gltf"),
               std::runtime_error);
  EXPECT_THROW(Resource::LoadScene(directory / "bad.gltf"), std::runtime_error);
  EXPECT_THROW(model.UpdateGLTF(directory / "bad.gltf"), std::runtime_error);
  EXPECT_EQ(model.GetRevision(), 1u);
  EXPECT_EQ(source.asset,
            std::get<Resource::GLTFScene>(model.GetSource()).asset);
}

#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

TEST_F(ResourceSceneTest, CreatesIndependentScenesAndSharedPartHandles)
{
  std::ofstream(directory / "parts.gltf") << R"({
    "asset":{"version":"2.0"}, "scene":1,
    "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
    "images":[{"uri":"not-decoded.png"}],
    "samplers":[{"magFilter":9728,"minFilter":9986,"wrapS":33071,"wrapT":33648}],
    "textures":[{"source":0,"sampler":0}],
    "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0},{"attributes":{"POSITION":0},"material":0}]}],
    "cameras":[{"type":"perspective","perspective":{"yfov":1.0,"znear":0.1}}],
    "nodes":[{"name":"Root","translation":[1,0,0],"children":[1]},
             {"name":"Child","mesh":0,"camera":0,"translation":[0,2,0]}],
    "scenes":[{"name":"First","nodes":[0]},{"name":"Second","nodes":[0]}]
  })";
  auto resource = Resource::LoadScene(directory / "parts.gltf");
  auto scene = resource.GetDefaultScene();
  auto other = resource.GetScene(1);
  EXPECT_EQ(scene.Name(), "Second");
  EXPECT_NE(&scene.Registry(), &other.Registry());
  EXPECT_EQ(resource.GetScenes().size(), 2u);
  EXPECT_THROW(resource.GetScene(2), std::out_of_range);
  auto models = resource.GetModels();
  auto materials = resource.GetMaterials();
  ASSERT_EQ(models.size(), 2u);
  ASSERT_EQ(materials.size(), 1u);
  EXPECT_EQ(models[0], resource.GetModels()[0]);
  const auto gltf = std::get<Resource::GLTFScene>(resource.GetSource()).asset;
  EXPECT_EQ(std::get<Resource::GLTFModel>(models[0].GetSource()).asset, gltf);
  EXPECT_EQ(materials[0].ResolveGraph()->shadingModel, "lighthouse.cook_torrance");
  EXPECT_EQ(std::get<Vec3>(materials[0].GetGraphInstance()->Get("BaseColor")), Vec3(1.0f));
  ASSERT_EQ(resource.GetTextures().size(), 1u);
  ASSERT_EQ(resource.GetImages().size(), 1u);
  auto texture = resource.GetTextures()[0];
  EXPECT_EQ(materials[0].GetTexture("baseColor"), texture);
  EXPECT_EQ(texture.GetSampler().magnification, SamplerFilter::Nearest);
  EXPECT_EQ(texture.GetSampler().minification, SamplerFilter::Nearest);
  EXPECT_EQ(texture.GetSampler().mipmap, SamplerMipmapFilter::Linear);
  EXPECT_EQ(texture.GetSampler().addressU, SamplerAddressMode::ClampToEdge);
  EXPECT_EQ(texture.GetSampler().addressV, SamplerAddressMode::MirroredRepeat);
  EXPECT_EQ(std::get<FileTextureResource>(texture.GetSource()).file.path.filename(),
            "not-decoded.png");
  int transforms = 0, meshes = 0, cameras = 0;
  for (auto entity : scene.Registry().view<Transform>())
  {
    ++transforms;
    const auto& transform = scene.Registry().get<Transform>(entity);
    if (scene.Registry().all_of<CameraComponent>(entity))
    {
      ++cameras;
      EXPECT_TRUE(transform.HasParent());
      EXPECT_EQ(transform.GetPos().y, 2.0f);
      EXPECT_EQ(
          scene.Registry().get<Transform>(*transform.GetParent()).GetPos().x,
          1.0f);
      EXPECT_TRUE(scene.Registry().get<CameraComponent>(entity).source.has_value());
    }
    if (scene.Registry().all_of<MeshRender>(entity))
    {
      ++meshes;
      const auto& render = scene.Registry().get<MeshRender>(entity);
      EXPECT_TRUE(bool(render.mesh));
      EXPECT_EQ(render.material, materials[0]);
    }
  }
  EXPECT_EQ(transforms, 3);
  EXPECT_EQ(meshes, 2);
  EXPECT_EQ(cameras, 1);
  scene.Registry().clear();
  EXPECT_EQ(other.Registry().view<Transform>().size(), 3u);
}

TEST_F(ResourceSceneTest, HandlesDefaultSceneAndMalformedHierarchy)
{
  std::ofstream(directory / "no-default.gltf")
      << R"({"asset":{"version":"2.0"},"nodes":[{}],"scenes":[{"name":"Only","nodes":[0]}]})";
  EXPECT_EQ(Resource::LoadScene(directory / "no-default.gltf")
                .GetDefaultScene()
                .Name(),
            "Only");
  std::ofstream(directory / "empty.gltf") << R"({"asset":{"version":"2.0"}})";
  auto empty = Resource::LoadScene(directory / "empty.gltf");
  EXPECT_TRUE(empty.GetScenes().empty());
  EXPECT_THROW(empty.GetDefaultScene(), std::out_of_range);
  std::ofstream(directory / "cycle.gltf")
      << R"({"asset":{"version":"2.0"},"nodes":[{"children":[0]}],"scenes":[{"nodes":[0]}]})";
  EXPECT_THROW(Resource::LoadScene(directory / "cycle.gltf").GetDefaultScene(),
               std::invalid_argument);
}

TEST(ResourceHandles, TextureBindingsAreSharedAndCpuOnly)
{
  auto texture = Resource::LoadTexture(
      "missing.png", {.magnification = SamplerFilter::Nearest});
  auto material = Resource::Material::FromData();
  auto alias = material;
  material.SetTexture("baseColor", texture);
  EXPECT_EQ(alias.GetTexture("baseColor"), texture);
  EXPECT_EQ(alias.GetRevision(), 2u);
  EXPECT_EQ(texture.GetSampler().magnification, SamplerFilter::Nearest);
  EXPECT_EQ(std::get<FileTextureResource>(texture.GetSource()).file.path, "missing.png");
  EXPECT_THROW(texture.Decode(), std::runtime_error);
  EXPECT_THROW(material.SetTexture("bad", {}), std::invalid_argument);
  EXPECT_EQ(material.GetRevision(), 2u);
  auto model = Resource::Model::FromData(Mesh3D{});
  EXPECT_TRUE(std::holds_alternative<OwnedModel>(model.GetSource()));
  EXPECT_NE(model.GetID(), material.GetID());
  EXPECT_NE(texture.GetID(), material.GetID());
}

TEST(ResourceHandles, EmbeddedTextureLoadsItsGltfOnlyWhenResolved)
{
  static constexpr auto data = "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAEklEQVR4nGN0aDjAwMDAxAAGABGqAYSDRjw3AAAAAElFTkSuQmCC";
  const auto directory = std::filesystem::temp_directory_path() /
      ("lighthouse-embedded-texture-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(directory);
  struct Cleanup
  {
    std::filesystem::path directory;
    ~Cleanup() { std::error_code error; std::filesystem::remove_all(directory, error); }
  } cleanup{directory};

  const auto path = directory / "texture.gltf";
  auto texture = Resource::LoadEmbeddedTexture(path, 0);
  const auto embedded = std::get<GLTFEmbeddedTextureResource>(texture.GetSource());
  EXPECT_EQ(embedded.path, path);
  EXPECT_EQ(embedded.imageIndex, 0u);

  std::ofstream(path)
      << R"({"asset":{"version":"2.0"},"images":[{"uri":"data:image/png;base64,)"
      << data << R"("}],"textures":[{"source":0}],
                   "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}]})";
  EXPECT_EQ(texture.Decode().GetResolution(), UVec2(2, 2));

  const auto scene = Resource::LoadScene(path, {.materialImporter = SceneMaterialImport::ImportUnlit});
  const auto imported = scene.GetMaterials().at(0).GetTexture("baseColor");
  EXPECT_TRUE(std::holds_alternative<GLTFEmbeddedTextureResource>(imported.GetSource()));
  EXPECT_EQ(imported.Decode().GetResolution(), UVec2(2, 2));
  EXPECT_THROW(Resource::LoadEmbeddedTexture(path, 1).Decode(), std::out_of_range);
}

TEST_F(ResourceSceneTest, CustomImporterReceivesGLBMetadataAndSharesReturnedHandles)
{
  const auto path = directory / "override.glb";
  WriteGLB(path, R"({
    "asset":{"version":"2.0"},
    "extensionsUsed":["KHR_materials_unlit","KHR_texture_transform","KHR_materials_pbrSpecularGlossiness","VENDOR_values"],
    "extensionsRequired":["KHR_materials_unlit","KHR_texture_transform"],
    "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
    "images":[{"uri":"lazy.png"}],
    "samplers":[{"magFilter":9728,"minFilter":9986,"wrapS":33071,"wrapT":33648}],
    "textures":[{"source":0,"sampler":0}],
    "materials":[
      {"name":"Unlit","alphaMode":"MASK","alphaCutoff":0.25,"doubleSided":true,
       "pbrMetallicRoughness":{"baseColorFactor":[0.25,0.5,0.75,0.8],
         "baseColorTexture":{"index":0,"texCoord":1,"extensions":{"KHR_texture_transform":
           {"offset":[0.25,0.5],"rotation":0.5,"scale":[2,3],"texCoord":2}}}},
       "extensions":{"KHR_materials_unlit":{},"VENDOR_values":{"amount":0.5,"values":[true,7,null]}}},
      {"name":"Specular","extensions":{"KHR_materials_pbrSpecularGlossiness":
         {"diffuseFactor":[0,0.5,0,1],"diffuseTexture":{"index":0},"specularGlossinessTexture":{"index":0}}}},
      {"name":"Metal","pbrMetallicRoughness":{"metallicFactor":0.75,"roughnessFactor":0.5,
         "metallicRoughnessTexture":{"index":0}},
       "normalTexture":{"index":0,"scale":0.5},"occlusionTexture":{"index":0,"strength":0.25},
       "emissiveFactor":[0,0,1],"emissiveTexture":{"index":0}}
    ],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0},
                             {"attributes":{"POSITION":0},"material":0},
                             {"attributes":{"POSITION":0}},{"attributes":{"POSITION":0}}]}],
    "nodes":[{"name":"Mesh","mesh":0}],"scenes":[{"name":"Imported","nodes":[0]}]
  })");

  std::ostringstream warnings;
  auto fallback = [&]
  {
    struct RestoreLogger
    {
      std::shared_ptr<spdlog::logger> saved = spdlog::default_logger();
      ~RestoreLogger() { spdlog::set_default_logger(std::move(saved)); }
    } restoreLogger;
    spdlog::set_default_logger(std::make_shared<spdlog::logger>(
        "scene-import-test", std::make_shared<spdlog::sinks::ostream_sink_mt>(warnings)));
    return Resource::LoadScene(path);
  }();
  const auto log = warnings.str();
  for (const auto* field : {"alphaMode (MASK)", "alphaCutoff",
                            "doubleSided", "occlusion texture",
                            "KHR_materials_pbrSpecularGlossiness", "VENDOR_values"})
    EXPECT_NE(log.find(field), std::string::npos) << log;
  EXPECT_EQ(log.find("metallicFactor"), std::string::npos) << log;
  EXPECT_EQ(log.find("roughnessFactor"), std::string::npos) << log;
  EXPECT_EQ(log.find("baseColor texture"), std::string::npos) << log;
  EXPECT_EQ(log.find("metallicRoughness texture"), std::string::npos) << log;
  for (const auto* field : {"normalScale", "normal texture", "emissiveFactor", "emissive texture"})
    EXPECT_EQ(log.find(field), std::string::npos) << log;
  ASSERT_EQ(fallback.GetMaterials().size(), 3u);
  const auto lit = fallback.GetMaterials()[0];
  const auto specular = fallback.GetMaterials()[1];
  const auto metalInstance = fallback.GetMaterials()[2].GetGraphInstance();
  EXPECT_EQ(lit.ResolveGraph()->shadingModel, "lighthouse.cook_torrance");
  EXPECT_EQ(std::get<Vec3>(lit.GetGraphInstance()->Get("BaseColor")), Vec3(.25f, .5f, .75f));
  EXPECT_EQ(std::get<Vec3>(specular.GetGraphInstance()->Get("BaseColor")), Vec3(0, .5f, 0));
  EXPECT_EQ(std::get<float>(metalInstance->Get("Metallic")), .75f);
  EXPECT_EQ(std::get<float>(metalInstance->Get("Roughness")), .5f);
  EXPECT_EQ(std::get<float>(metalInstance->Get("MetallicChannel")), 2.0f);
  EXPECT_EQ(std::get<float>(metalInstance->Get("RoughnessChannel")), 1.0f);
  EXPECT_EQ(fallback.GetMaterials()[2].GetTexture("metallicTexture"), fallback.GetTextures()[0]);
  EXPECT_EQ(fallback.GetMaterials()[2].GetTexture("roughnessTexture"), fallback.GetTextures()[0]);
  EXPECT_EQ(std::get<float>(metalInstance->Get("NormalScale")), .5f);
  EXPECT_EQ(std::get<Vec3>(metalInstance->Get("Emissive")), Vec3(0, 0, 1));
  EXPECT_TRUE(fallback.GetMaterials()[2].GetTexture("normalTexture"));
  EXPECT_TRUE(fallback.GetMaterials()[2].GetTexture("emissiveTexture"));
  EXPECT_EQ(lit.ResolveGraph(), specular.ResolveGraph());
  EXPECT_EQ(std::get<float>(lit.GetGraphInstance()->Get("Opacity")), .8f);
  EXPECT_EQ(lit.GetTexture("baseColor"), fallback.GetTextures()[0]);
  const auto litUV = lit.GetTextureCoordinates("baseColor");
  ASSERT_TRUE(litUV && litUV->transform);
  EXPECT_EQ(litUV->transform->channel, 2u);
  const auto defaultWorld = fallback.GetDefaultScene();
  for (const auto entity : defaultWorld.Registry().view<MeshRender>())
    EXPECT_EQ(defaultWorld.Registry().get<MeshRender>(entity).material.ResolveGraph()->shadingModel,
              "lighthouse.cook_torrance");
  auto unlit = Resource::LoadScene(path, {.materialImporter = SceneMaterialImport::ImportUnlit}).GetMaterials()[0];
  EXPECT_EQ(unlit.ResolveGraph()->shadingModel, "lighthouse.unlit.standard");
  const auto importedUV = unlit.GetTextureCoordinates("baseColor");
  ASSERT_TRUE(importedUV && importedUV->transform);
  EXPECT_EQ(importedUV->transform->channel, 2u);
  auto override = unlit.Instantiate({{"Color", Vec3(1, 0, 1)}});
  const auto instanceUV = override.GetTextureCoordinates("baseColor");
  ASSERT_TRUE(instanceUV);
  EXPECT_EQ(instanceUV->channel, 1u);
  // Leave the source texture unbound on the returned instance.
  const auto custom = MaterialResource::FromGraphInstance(std::make_shared<Extended::Materials::MaterialInstance>(
      override.ResolveGraph(), Extended::Materials::ParameterValues{{"Color", Vec3(1, 0, 1)}}));
  std::vector<ImportedMaterialDescription> descriptions;
  SceneLoadOptions options{.materialImporter = [&](const ImportedMaterialDescription& description)
  {
    descriptions.push_back(description);
    return custom;
  }};

  auto world = Scene::LoadScene(path, options);
  EXPECT_EQ(world.Name(), "Imported");
  ASSERT_EQ(descriptions.size(), 3u);
  const auto& description = descriptions[0];
  EXPECT_EQ(description.name, "Unlit");
  EXPECT_EQ(description.sourceFormat, "gltf");
  EXPECT_EQ(description.shadingModel, ImportedShadingModelID(ImportedShadingModel::Unlit));
  EXPECT_EQ(descriptions[1].shadingModel, ImportedShadingModelID(ImportedShadingModel::SpecularGlossiness));
  EXPECT_TRUE(descriptions[1].textures.contains("KHR_materials_pbrSpecularGlossiness.specularGlossinessTexture"));
  const auto& metal = descriptions[2];
  EXPECT_EQ(metal.shadingModel, ImportedShadingModelID(ImportedShadingModel::MetallicRoughness));
  EXPECT_EQ(std::get<double>(metal.properties.at("metallicFactor").value), .75);
  EXPECT_EQ(std::get<double>(metal.properties.at("roughnessFactor").value), .5);
  EXPECT_EQ(std::get<double>(metal.properties.at("normalScale").value), .5);
  EXPECT_EQ(std::get<double>(metal.properties.at("occlusionStrength").value), .25);
  EXPECT_EQ(std::get<Vec3>(metal.properties.at("emissiveFactor").value), Vec3(0, 0, 1));
  for (const auto* name : {"metallicRoughness", "normal", "occlusion", "emissive"})
    EXPECT_TRUE(metal.textures.contains(name));
  EXPECT_EQ(std::get<Vec4>(description.properties.at("baseColorFactor").value), Vec4(.25f, .5f, .75f, .8f));
  EXPECT_EQ(std::get<std::string>(description.properties.at("alphaMode").value), "MASK");
  EXPECT_EQ(std::get<double>(description.properties.at("alphaCutoff").value), .25);
  EXPECT_TRUE(std::get<bool>(description.properties.at("doubleSided").value));
  const auto& extensions = std::get<ImportedMaterialProperties>(description.properties.at("extensions").value);
  const auto& values = std::get<ImportedMaterialProperties>(extensions.at("VENDOR_values").value);
  EXPECT_EQ(std::get<double>(values.at("amount").value), .5);
  const auto& array = std::get<ImportedMaterialProperty::Array>(values.at("values").value);
  ASSERT_EQ(array.size(), 3u);
  EXPECT_TRUE(std::get<bool>(array[0].value));
  EXPECT_EQ(std::get<std::uint64_t>(array[1].value), 7u);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(array[2].value));

  const auto& color = description.textures.at("baseColor");
  EXPECT_EQ(color.sampler.magnification, SamplerFilter::Nearest);
  EXPECT_EQ(color.sampler.minification, SamplerFilter::Nearest);
  EXPECT_EQ(color.sampler.mipmap, SamplerMipmapFilter::Linear);
  EXPECT_EQ(color.sampler.addressU, SamplerAddressMode::ClampToEdge);
  EXPECT_EQ(color.sampler.addressV, SamplerAddressMode::MirroredRepeat);
  EXPECT_EQ(color.coordinates.channel, 1u);
  ASSERT_TRUE(color.coordinates.transform);
  EXPECT_EQ(color.coordinates.transform->channel, 2u);
  EXPECT_EQ(color.coordinates.transform->offset, Vec2(.25f, .5f));
  EXPECT_EQ(color.coordinates.transform->scale, Vec2(2, 3));
  EXPECT_EQ(color.coordinates.transform->rotation, .5f);

  MaterialHandle unassigned;
  int customDraws = 0, unassignedDraws = 0;
  for (auto entity : world.Registry().view<MeshRender>())
  {
    const auto& mesh = world.Registry().get<MeshRender>(entity);
    if (mesh.material == custom)
    {
      ++customDraws;
      EXPECT_TRUE(mesh.material.GetTextures().empty());
    }
    else
    {
      if (!unassigned)
        unassigned = mesh.material;
      EXPECT_EQ(unassigned, mesh.material);
      ++unassignedDraws;
    }
  }
  EXPECT_EQ(customDraws, 2);
  EXPECT_EQ(unassignedDraws, 2);
  ASSERT_TRUE(unassigned);
  EXPECT_EQ(std::get<Vec3>(unassigned.GetGraphInstance()->Get("Color")), Vec3(1));

  const auto materialBeforeReload = fallback.GetMaterials()[0];
  EXPECT_THROW(fallback.UpdateGLTF(path, {.materialImporter = [](const auto&) { return MaterialHandle{}; }}),
               std::invalid_argument);
  EXPECT_EQ(fallback.GetRevision(), 1u);
  EXPECT_EQ(fallback.GetMaterials()[0], materialBeforeReload);
}

TEST_F(ResourceSceneTest, MissingMaterialSkipsCustomImporter)
{
  const auto path = directory / "unassigned.gltf";
  std::ofstream(path) << R"({
    "asset":{"version":"2.0"},
    "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],
    "nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}]
  })";
  auto resource = Resource::LoadScene(path, {.materialImporter = [](const auto&) -> MaterialHandle
  {
    throw std::logic_error("No source materials to import");
  }});
  EXPECT_TRUE(resource.GetMaterials().empty());
  const auto world = resource.GetDefaultScene();
  const auto view = world.Registry().view<MeshRender>();
  ASSERT_EQ(view.size(), 1u);
  EXPECT_EQ(std::get<Vec3>(view.get<MeshRender>(*view.begin()).material.GetGraphInstance()->Get("Color")), Vec3(1));
}

TEST_F(ResourceSceneTest, LoadMaterialDefersReadingYaml)
{
  const auto path = directory / "late.material.yaml";
  auto material = Resource::LoadMaterial(path);
  ASSERT_TRUE(material);
  EXPECT_FALSE(std::filesystem::exists(path));
  std::ofstream(path) << R"(version: 1
id: test.lazy
name: Lazy
domain: lighthouse.surface
shadingType: lighthouse.unlit
shadingModel: lighthouse.unlit.standard
)";
  EXPECT_EQ(material.ResolveGraph()->id, "test.lazy");
}

TEST_F(ResourceSceneTest, ForwardsTextureResolutionOptionsAndSeparatesColorUses)
{
  constexpr unsigned char png[] = {
      137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,4,0,0,0,2,8,6,0,0,0,127,168,125,99,
      0,0,0,21,73,68,65,84,120,156,99,96,96,96,96,248,255,255,255,127,100,26,69,0,0,239,50,15,241,
      21,113,254,20,0,0,0,0,73,69,78,68,174,66,96,130};
  static_assert(sizeof(png) == 78);
  const auto scenePath = directory / "textures.glb";
  WriteGLB(scenePath, R"({
    "asset":{"version":"2.0"},
    "buffers":[{"byteLength":78}],
    "bufferViews":[{"buffer":0,"byteLength":78}],
    "images":[{"uri":"external.png"},{"bufferView":0,"mimeType":"image/png"}],
    "textures":[{"source":0},{"source":1}],
    "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":1},
                  "metallicRoughnessTexture":{"index":1}},"emissiveTexture":{"index":1}}],
    "nodes":[{"name":"Root"}],
    "scenes":[{"name":"Texture options","nodes":[0]}]
  })", png);
  const auto original = Resource::LoadScene(scenePath);
  MaterialHandle imported;
  TextureHandle color, data, emissive;
  SceneLoadOptions options{
      .materialImporter = [&](const ImportedMaterialDescription& source)
      {
        color = source.textures.at("baseColor").texture;
        data = source.textures.at("metallicRoughness").texture;
        emissive = source.textures.at("emissive").texture;
        imported = MaterialResource::FromData();
        imported.SetTexture("baseColor", color);
        return imported;
      },
      .textureOptions = TextureLoadOptions{.resolutionDivisor = 2}};
  const auto scene = Resource::LoadScene(scenePath, options);
  const auto world = Scene::LoadScene(scenePath, options);
  EXPECT_EQ(world.Name(), "Texture options");
  EXPECT_EQ(original.GetTextures().at(1).Decode().GetResolution(), UVec2(4, 2));
  EXPECT_EQ(scene.GetTextures().at(1).Decode().GetResolution(), UVec2(2, 1));
  EXPECT_NE(original.GetTextures().at(1), scene.GetTextures().at(1));

  // Repeated uses of one encoded texture share a handle within each color space.
  EXPECT_EQ(color, emissive);
  EXPECT_NE(color, data);
  EXPECT_EQ(color.Decode().GetData()[0], std::byte{188});
  EXPECT_EQ(data.Decode().GetData()[0], std::byte{128});

  std::filesystem::copy_file(std::filesystem::path(LIGHTHOUSE_TEST_SOURCE_DIR) / "tests/Fixtures/Decoder.png",
                             directory / "external.png");
  EXPECT_EQ(original.GetTextures().at(0).Decode().GetResolution(), UVec2(2, 2));
  EXPECT_EQ(scene.GetTextures().at(0).Decode().GetResolution(), UVec2(1, 1));
  const auto standalone = Resource::LoadTexture(directory / "external.png", {},
      {.mipPolicy = MipPolicy::None}, TextureLoadOptions{.minResolution = 4});
  const auto resized = standalone.Decode();
  EXPECT_EQ(resized.GetResolution(), UVec2(4, 4));
  EXPECT_FALSE(resized.generateMipmaps);
  const auto embedded = Resource::LoadEmbeddedTexture(scenePath, 1, {}, TextureLoadOptions{.minResolution = 8});
  EXPECT_EQ(embedded.Decode().GetResolution(), UVec2(8, 4));
}

TEST_F(ResourceSceneTest, ImportsPunctualLightsOnTheirSceneNodes)
{
  const auto path = directory / "lights.gltf";
  std::ofstream(path) << R"({
    "asset":{"version":"2.0"},
    "extensionsUsed":["KHR_lights_punctual","EXT_lights_area"],
    "extensionsRequired":["KHR_lights_punctual"],
    "extensions":{"KHR_lights_punctual":{"lights":[
      {"type":"directional","intensity":2},
      {"type":"point","color":[1,0.5,0.25],"intensity":4},
      {"type":"spot","range":12,"spot":{"innerConeAngle":0.2,"outerConeAngle":0.4}}
    ]}},
    "nodes":[
      {"translation":[1,2,3],"children":[1,2],"extensions":{"KHR_lights_punctual":{"light":0}}},
      {"extensions":{"KHR_lights_punctual":{"light":1}}},
      {"extensions":{"KHR_lights_punctual":{"light":2}}}
    ],
    "scenes":[{"nodes":[0]}]
  })";
  const auto scene = Scene::LoadScene(path);
  const auto view = scene.Registry().view<Light, Transform>();
  unsigned count = 0;
  for (const auto entity : view)
  {
    ++count;
    const auto& light = view.get<Light>(entity);
    const auto& transform = view.get<Transform>(entity);
    switch (light.type)
    {
    case LightType::Directional:
      EXPECT_EQ(light.intensity, 2.0f);
      EXPECT_EQ(transform.GetPos(), Vec3(1, 2, 3));
      break;
    case LightType::Point:
      EXPECT_TRUE(std::isinf(light.range));
      EXPECT_EQ(light.color, Vec3(1, .5f, .25f));
      EXPECT_TRUE(transform.HasParent());
      break;
    case LightType::Spot:
      EXPECT_EQ(light.range, 12.0f);
      EXPECT_NEAR(light.innerAngle, glm::degrees(.2f), .0001f);
      EXPECT_NEAR(light.outerAngle, glm::degrees(.4f), .0001f);
      EXPECT_TRUE(transform.HasParent());
      break;
    }
  }
  EXPECT_EQ(count, 3u);
}

TEST_F(ResourceSceneTest, ImportsGLTFSceneMoreThanOnceWithSharedResources)
{
  const auto path = directory / "helmet.gltf";
  std::ofstream(path) << R"({
    "asset":{"version":"2.0"},
    "extensionsUsed":["KHR_lights_punctual"],
    "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","intensity":4}]}},
    "buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}],
    "bufferViews":[{"buffer":0,"byteLength":36}],
    "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],
    "images":[{"uri":"keep-lazy.png"}],
    "textures":[{"source":0}],
    "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
    "cameras":[{"type":"perspective","perspective":{"yfov":1.0,"znear":0.1}}],
    "nodes":[{"name":"Helmet root","translation":[1,0,0],"children":[1]},
             {"name":"Helmet mesh","translation":[0,2,0],"mesh":0,"camera":0,
              "extensions":{"KHR_lights_punctual":{"light":0}}}],
    "scenes":[{"nodes":[0]}]
  })";

  auto destination = Scene::LoadScene(directory / "model.gltf");
  const auto source = Scene::LoadScene(path);
  auto& target = destination.Registry();
  const auto& original = source.Registry();
  const auto anchor = target.view<EntityName>().front();
  const auto sourceMesh = original.view<MeshRender>().front();
  const auto sourceRoot = *original.get<Transform>(sourceMesh).GetParent();
  const auto sourceRootMatrix = original.get<Transform>(sourceRoot).GetMatrix();
  const auto sourceMeshMatrix = original.get<Transform>(sourceMesh).GetMatrix();

  SceneImportOptions attached{.parent = anchor};
  attached.transform.SetPos(Vec3(5, 0, 0));
  const auto first = destination.Import(source, attached);
  SceneImportOptions detached;
  detached.transform.SetScale(Vec3(2, 3, 4));
  detached.transform.SetPos(Vec3(0, 8, 0));
  const auto second = destination.Import(source, detached);

  ASSERT_EQ(first.rootEntities.size(), 1u);
  ASSERT_EQ(second.rootEntities.size(), 1u);
  ASSERT_EQ(first.entityMapping.size(), 2u);
  ASSERT_EQ(second.entityMapping.size(), 2u);
  const auto firstRoot = first.entityMapping.at(sourceRoot);
  const auto secondRoot = second.entityMapping.at(sourceRoot);
  ASSERT_EQ(first.rootEntities.front(), firstRoot);
  ASSERT_EQ(second.rootEntities.front(), secondRoot);
  EXPECT_NE(firstRoot, secondRoot);
  EXPECT_EQ(target.get<EntityName>(anchor).value, "Root");
  EXPECT_EQ(target.get<Transform>(firstRoot).GetParent(), anchor);
  EXPECT_FALSE(target.get<Transform>(secondRoot).HasParent());
  EXPECT_EQ(target.get<Transform>(firstRoot).GetMatrix(), attached.transform.GetMatrix() * sourceRootMatrix);
  EXPECT_EQ(target.get<Transform>(secondRoot).GetMatrix(), detached.transform.GetMatrix() * sourceRootMatrix);

  for (const auto* result : {&first, &second})
  {
    const auto imported = result->entityMapping.at(sourceMesh);
    EXPECT_EQ(target.get<EntityName>(imported).value, "Helmet mesh");
    EXPECT_EQ(target.get<Transform>(imported).GetParent(), result->rootEntities.front());
    EXPECT_EQ(target.get<Transform>(imported).GetMatrix(), sourceMeshMatrix);
    ASSERT_TRUE(target.all_of<CameraComponent>(imported));
    EXPECT_EQ(target.get<Light>(imported).intensity, 4.0f);

    const auto& mesh = target.get<MeshRender>(imported);
    const auto& sourceMeshRender = original.get<MeshRender>(sourceMesh);
    EXPECT_EQ(mesh.mesh, sourceMeshRender.mesh);
    EXPECT_EQ(mesh.material, sourceMeshRender.material);
    EXPECT_EQ(mesh.material.GetGraphInstance(), sourceMeshRender.material.GetGraphInstance());
    EXPECT_EQ(mesh.material.GetTexture("baseColor"), sourceMeshRender.material.GetTexture("baseColor"));
  }

  EXPECT_EQ(target.storage<EntityID>().free_list(), 5u);
  EXPECT_EQ(original.storage<EntityID>()->free_list(), 2u);
  EXPECT_FALSE(original.get<Transform>(sourceRoot).HasParent());
  EXPECT_EQ(original.get<Transform>(sourceMesh).GetParent(), sourceRoot);
  EXPECT_EQ(original.get<Transform>(sourceRoot).GetMatrix(), sourceRootMatrix);
  EXPECT_EQ(original.get<Transform>(sourceMesh).GetMatrix(), sourceMeshMatrix);
}
