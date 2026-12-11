#include <Lighthouse/Extended/Resources/Scene.hpp>
#include "SceneMaterialImport.hpp"
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <spdlog/spdlog.h>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#include <optional>

namespace Lighthouse
{
namespace
{
GLTFScene LoadGLTFSource(std::filesystem::path path, const SceneLoadOptions& options)
{
  if (path.empty())
    throw std::invalid_argument("Scene resource requires a glTF path");
  auto asset = std::make_shared<const GLTFAsset>(Assets::ParseGLTF(path, {.textureOptions = options.textureOptions}));
  return {std::move(path), std::move(asset)};
}

SamplerDesc ReadTextureSampler(const GLTFAsset& asset, const TextureAsset& texture)
{
  SamplerDesc sampler;
  if (texture.sampler)
  {
    const auto& source = asset.samplers.at(*texture.sampler);
    auto address = [](std::uint16_t mode)
    {
      switch (mode)
      {
      case 10497:
        return SamplerAddressMode::Repeat;
      case 33648:
        return SamplerAddressMode::MirroredRepeat;
      case 33071:
        return SamplerAddressMode::ClampToEdge;
      default:
        throw std::invalid_argument("Invalid glTF sampler wrap mode");
      }
    };
    sampler.addressU = address(source.wrapS);
    sampler.addressV = address(source.wrapT);
    switch (source.magFilter.value_or(9729))
    {
    case 9728:
      sampler.magnification = SamplerFilter::Nearest;
      break;
    case 9729:
      sampler.magnification = SamplerFilter::Linear;
      break;
    default:
      throw std::invalid_argument("Invalid glTF magnification filter");
    }
    switch (source.minFilter.value_or(9729))
    {
    case 9728:
      sampler.minification = SamplerFilter::Nearest;
      break;
    case 9729:
      break;
    case 9984:
      sampler.minification = SamplerFilter::Nearest;
      sampler.mipmap = SamplerMipmapFilter::Nearest;
      break;
    case 9985:
      sampler.mipmap = SamplerMipmapFilter::Nearest;
      break;
    case 9986:
      sampler.minification = SamplerFilter::Nearest;
      sampler.mipmap = SamplerMipmapFilter::Linear;
      break;
    case 9987:
      sampler.mipmap = SamplerMipmapFilter::Linear;
      break;
    default:
      throw std::invalid_argument("Invalid glTF minification filter");
    }
  }
  return sampler;
}
}

struct SceneResource::Catalog
{
  std::vector<ModelResource> models;
  std::vector<MaterialResource> materials;
  std::vector<TextureResource> textures;
  std::vector<Image> images;
  MaterialResource defaultMaterial;
};

std::shared_ptr<const SceneResource::Catalog>
SceneResource::BuildCatalog(const GLTFScene& scene, const SceneLoadOptions& options)
{
  const auto& asset = scene.asset;
  auto catalog = std::make_shared<Catalog>();
  for (std::uint32_t i = 0; i < asset->images.size(); ++i)
    catalog->images.push_back(Image::FromGLTF(asset, i));
  const auto createTexture = [&](const TextureAsset& texture, std::optional<TextureColorSpace> colorSpace)
  {
    const auto sampler = ReadTextureSampler(*asset, texture);
    const auto& image = asset->images.at(texture.image);
    if (const auto* file = std::get_if<std::filesystem::path>(&image.data))
      return TextureResource::FromFile(*file, sampler, {}, asset->textureOptions, colorSpace);
    return TextureResource(
        GLTFEmbeddedTextureResource{scene.path, texture.image, sampler, asset->textureOptions, colorSpace}, asset);
  };
  for (const auto& texture : asset->textures)
    catalog->textures.push_back(createTexture(texture, texture.colorSpace));
  for (std::uint32_t i = 0; i < asset->primitives.size(); ++i)
  {
    const auto material = asset->primitives[i].material;
    if (material && *material >= asset->materials.size())
      throw std::out_of_range("glTF material index");
    if (!material && !catalog->defaultMaterial)
      catalog->defaultMaterial = SceneMaterialImport::UnassignedMaterial(!options.materialImporter);
    catalog->models.push_back(ModelResource::FromGLTF(asset, i));
  }

  std::map<std::pair<std::uint32_t, TextureColorSpace>, TextureHandle> texturesByColorSpace;
  const auto resolveTexture = [&](std::uint32_t index, TextureColorSpace colorSpace)
  {
    const auto& texture = asset->textures.at(index);
    if (!asset->textureOptions || texture.colorSpace == colorSpace)
      return catalog->textures.at(index);
    const auto key = std::pair(index, colorSpace);
    if (const auto handle = texturesByColorSpace.find(key); handle != texturesByColorSpace.end())
      return handle->second;
    return texturesByColorSpace.emplace(key, createTexture(texture, colorSpace)).first->second;
  };
  const auto descriptions = SceneMaterialImport::DescribeGLTFMaterials(scene.path, *asset, resolveTexture);
  auto defaultImporter = [](const ImportedMaterialDescription& description)
  {
    return SceneMaterialImport::ImportDefault(description);
  };
  catalog->materials.reserve(descriptions.size());
  for (const auto& description : descriptions)
  {
    auto material = options.materialImporter ? options.materialImporter(description)
                                             : defaultImporter(description);
    if (!material)
      throw std::invalid_argument("Material importer returned an empty handle for '" + description.name + "'");
    catalog->materials.push_back(std::move(material));
  }
  return catalog;
}

SceneResource SceneResource::FromGLTF(std::filesystem::path path, const SceneLoadOptions& options)
{
  auto source = LoadGLTFSource(std::move(path), options);
  auto catalog = BuildCatalog(source, options);
  return SceneResource(std::make_shared<State>(State{
      ResourceDetail::nextID.fetch_add(1, std::memory_order_relaxed), 1,
      std::move(source), std::move(catalog)}));
}

void SceneResource::UpdateGLTF(std::filesystem::path path, const SceneLoadOptions& options)
{
  if (m_state->revision == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Scene resource revision exhausted");
  auto source = LoadGLTFSource(std::move(path), options);
  auto catalog = BuildCatalog(source, options);
  static_assert(std::is_nothrow_move_assignable_v<SceneSource>);
  m_state->source = std::move(source);
  m_state->catalog = std::move(catalog);
  ++m_state->revision;
}

Scene SceneResource::GetDefaultScene() const
{
  const auto asset = std::get<GLTFScene>(m_state->source).asset;
  if (asset->scenes.empty())
    throw std::out_of_range("glTF contains no scenes");
  // glTF may omit its default scene. In that case choose the first scene.
  return GetScene(asset->defaultScene.value_or(0));
}

Scene SceneResource::GetScene(std::size_t index) const
{
  const auto asset = std::get<GLTFScene>(m_state->source).asset;
  const auto catalog = m_state->catalog;
  const auto& description = asset->scenes.at(index);
  Scene scene(description.name);
  struct Pending
  {
    std::uint32_t node;
    std::optional<EntityID> parent;
  };
  std::vector<Pending> pending;
  for (auto it = description.rootNodes.rbegin();
       it != description.rootNodes.rend(); ++it)
    pending.push_back({*it, {}});
  std::vector<bool> visited(asset->nodes.size());
  while (!pending.empty())
  {
    const auto item = pending.back();
    pending.pop_back();
    const auto& node = asset->nodes.at(item.node);
    if (visited.at(item.node))
      throw std::invalid_argument(
          "glTF scene contains a cycle or repeated node");
    visited[item.node] = true;
    auto entity = scene.CreateEntity(node.name);
    auto& transform = entity.Add<Transform>();
    transform.SetMatrix(node.localTransform);
    if (item.parent)
      transform.SetParent(*item.parent);
    if (node.camera)
      entity.Add<CameraComponent>(asset->cameras.at(*node.camera));
    if (node.light)
    {
      if (*node.light >= asset->lights.size())
        spdlog::warn("glTF node '{}' references a missing light", node.name);
      else
      {
        const auto& light = asset->lights[*node.light];
        std::optional<LightType> type;
        switch (light.type)
        {
        case LightAsset::Type::Directional: type = LightType::Directional; break;
        case LightAsset::Type::Point: type = LightType::Point; break;
        case LightAsset::Type::Spot: type = LightType::Spot; break;
        case LightAsset::Type::Unsupported: break;
        }
        if (type)
          entity.Add<Light>(Light{.type = *type, .color = light.color, .intensity = light.intensity,
              .range = light.range.value_or(std::numeric_limits<float>::infinity()),
              .innerAngle = glm::degrees(light.innerConeAngle), .outerAngle = glm::degrees(light.outerConeAngle)});
      }
    }
    if (node.skin)
      throw std::invalid_argument(
          "Skinned glTF scenes are not supported by the asset loader");
    if (node.mesh)
    {
      const auto& mesh = asset->meshes.at(*node.mesh);
      for (std::size_t part = 0; part < mesh.primitives.size(); ++part)
      {
        const auto primitive = mesh.primitives[part];
        const auto& data = asset->primitives.at(primitive);
        auto material = data.material ? catalog->materials.at(*data.material)
                                      : catalog->defaultMaterial;
        // MeshRender describes one primitive/material pair. Additional
        // primitives get identity-transform children under the glTF node.
        if (part == 0)
          entity.Add<MeshRender>(catalog->models.at(primitive), material);
        else
        {
          auto child = scene.CreateEntity(node.name + " primitive " +
                                          std::to_string(part));
          child.Add<Transform>().SetParent(entity.ID());
          child.Add<MeshRender>(catalog->models.at(primitive), material);
        }
      }
    }
    for (auto it = node.children.rbegin(); it != node.children.rend(); ++it)
      pending.push_back({*it, entity.ID()});
  }
  return scene;
}

std::vector<Scene> SceneResource::GetScenes() const
{
  const auto asset = std::get<GLTFScene>(m_state->source).asset;
  std::vector<Scene> scenes;
  scenes.reserve(asset->scenes.size());
  for (std::size_t i = 0; i < asset->scenes.size(); ++i)
    scenes.push_back(GetScene(i));
  return scenes;
}
std::vector<ModelResource> SceneResource::GetModels() const
{
  return m_state->catalog->models;
}
std::vector<MaterialResource> SceneResource::GetMaterials() const
{
  return m_state->catalog->materials;
}
std::vector<TextureResource> SceneResource::GetTextures() const
{
  return m_state->catalog->textures;
}
std::vector<Image> SceneResource::GetImages() const
{
  return m_state->catalog->images;
}
} // namespace Lighthouse
