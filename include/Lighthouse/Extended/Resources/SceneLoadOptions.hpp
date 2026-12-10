#pragma once

#include <Lighthouse/Extended/Resources/Material.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace Lighthouse
{
enum class ImportedShadingModel
{
  Unknown,
  Unlit,
  Lambert,
  Phong,
  BlinnPhong,
  MetallicRoughness,
  SpecularGlossiness,
};

using ImportedShadingModelID = std::variant<ImportedShadingModel, std::string>;

struct ImportedMaterialProperty;
using ImportedMaterialProperties = std::map<std::string, ImportedMaterialProperty, std::less<>>;

struct ImportedMaterialProperty
{
  using Array = std::vector<ImportedMaterialProperty>;
  using Value = std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double,
                             std::string, Vec2, Vec3, Vec4, Array, ImportedMaterialProperties>;
  Value value;
};

struct ImportedMaterialTexture
{
  TextureHandle texture;
  SamplerDesc sampler;
  MaterialTextureCoordinates coordinates;
};

struct ImportedMaterialDescription
{
  std::string name;
  std::string sourceFormat;
  ImportedShadingModelID shadingModel{ImportedShadingModel::Unknown};
  ImportedMaterialProperties properties;
  std::map<std::string, ImportedMaterialTexture, std::less<>> textures;
};

namespace SceneMaterialImport
{
// Opt-in importer for scenes rendered through Unlit, including base-color textures.
MaterialHandle ImportUnlit(const ImportedMaterialDescription& description);
}

struct SceneLoadOptions
{
  // Called during loading, once for each declared source material.
  std::function<MaterialHandle(const ImportedMaterialDescription&)> materialImporter;
  std::optional<TextureLoadOptions> textureOptions;
};
} // namespace Lighthouse
