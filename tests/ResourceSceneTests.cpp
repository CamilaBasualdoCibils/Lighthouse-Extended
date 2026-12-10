#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <array>
#include <chrono>
#include <fstream>
#include <gtest/gtest.h>

using namespace Lighthouse;
namespace
{
void WriteGLB(const std::filesystem::path& path, std::string json)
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
  word(20 + static_cast<std::uint32_t>(json.size()));
  word(static_cast<std::uint32_t>(json.size()));
  output.write("JSON", 4);
  output.write(json.data(), json.size());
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

#include <Lighthouse/Extended/World/Entity/Camera.hpp>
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
  EXPECT_EQ(materials[0].ResolveGraph()->shadingModel, "lighthouse.unlit.standard");
  EXPECT_EQ(std::get<Vec3>(materials[0].GetGraphInstance()->Get("Color")), Vec3(1.0f));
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
    if (scene.Registry().all_of<Camera>(entity))
    {
      ++cameras;
      EXPECT_TRUE(transform.HasParent());
      EXPECT_EQ(transform.GetPos().y, 2.0f);
      EXPECT_EQ(
          scene.Registry().get<Transform>(*transform.GetParent()).GetPos().x,
          1.0f);
      EXPECT_TRUE(scene.Registry().get<Camera>(entity).source.has_value());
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
  EXPECT_THROW(texture.Resolve(), std::runtime_error);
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
  EXPECT_EQ(texture.Resolve().GetResolution(), UVec2(2, 2));

  const auto scene = Resource::LoadScene(path);
  const auto imported = scene.GetMaterials().at(0).GetTexture("baseColor");
  EXPECT_TRUE(std::holds_alternative<GLTFEmbeddedTextureResource>(imported.GetSource()));
  EXPECT_EQ(imported.Resolve().GetResolution(), UVec2(2, 2));
  EXPECT_THROW(Resource::LoadEmbeddedTexture(path, 1).Resolve(), std::out_of_range);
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
       "pbrMetallicRoughness":{"baseColorFactor":[0.25,0.5,0.75,1],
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

  auto fallback = Resource::LoadScene(path);
  ASSERT_EQ(fallback.GetMaterials().size(), 3u);
  auto unlit = fallback.GetMaterials()[0];
  auto specular = fallback.GetMaterials()[1];
  EXPECT_EQ(unlit.ResolveGraph()->shadingModel, "lighthouse.unlit.standard");
  EXPECT_EQ(std::get<Vec3>(unlit.GetGraphInstance()->Get("Color")), Vec3(.25f, .5f, .75f));
  EXPECT_EQ(std::get<Vec3>(specular.GetGraphInstance()->Get("Color")), Vec3(0, .5f, 0));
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
  EXPECT_EQ(std::get<Vec4>(description.properties.at("baseColorFactor").value), Vec4(.25f, .5f, .75f, 1));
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
