#include "SceneMaterialImport.hpp"

#include <array>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

namespace Lighthouse::SceneMaterialImport
{
namespace
{
using Json = nlohmann::json;

Json ReadDocument(const std::filesystem::path& path)
{
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("Failed to read glTF material metadata");

  std::array<unsigned char, 20> header{};
  input.read(reinterpret_cast<char*>(header.data()), header.size());
  if (std::string_view(reinterpret_cast<const char*>(header.data()), 4) != "glTF")
  {
    input.clear();
    input.seekg(0);
    return Json::parse(input);
  }

  const auto word = [&](std::size_t offset)
  {
    return std::uint32_t(header[offset]) | std::uint32_t(header[offset + 1]) << 8 |
           std::uint32_t(header[offset + 2]) << 16 | std::uint32_t(header[offset + 3]) << 24;
  };
  const auto chunkSize = word(12);
  const auto fileSize = std::filesystem::file_size(path);
  if (!input || word(4) != 2 || word(8) != fileSize || word(16) != 0x4E4F534A ||
      chunkSize > fileSize - header.size())
    throw std::runtime_error("Invalid GLB JSON chunk");

  std::string json(chunkSize, '\0');
  if (!input.read(json.data(), json.size()))
    throw std::runtime_error("Truncated GLB JSON chunk");
  return Json::parse(json);
}

ImportedMaterialProperty ReadProperty(const Json& json)
{
  if (json.is_object())
  {
    ImportedMaterialProperties properties;
    for (const auto& [name, value] : json.items())
      properties.emplace(name, ReadProperty(value));
    return {std::move(properties)};
  }
  if (json.is_array())
  {
    ImportedMaterialProperty::Array values;
    values.reserve(json.size());
    for (const auto& value : json)
      values.push_back(ReadProperty(value));
    return {std::move(values)};
  }
  if (json.is_boolean()) return {json.get<bool>()};
  if (json.is_number_unsigned()) return {json.get<std::uint64_t>()};
  if (json.is_number_integer()) return {json.get<std::int64_t>()};
  if (json.is_number_float()) return {json.get<double>()};
  if (json.is_string()) return {json.get<std::string>()};
  return {};
}

Vec2 ReadVec2(const Json& entry)
{
  const auto values = entry.get<std::array<float, 2>>();
  return {values[0], values[1]};
}

Vec4 ReadVec4(const Json& entry)
{
  const auto values = entry.get<std::array<float, 4>>();
  return {values[0], values[1], values[2], values[3]};
}

std::uint32_t ReadIndex(const Json& entry)
{
  if (!entry.is_number_unsigned() || entry.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
    throw std::out_of_range("Invalid glTF material texture or UV channel index");
  return entry.get<std::uint32_t>();
}

void AddTexture(ImportedMaterialDescription& result, const std::string& name,
                const Json& owner, const char* property, const GLTFTextureResolver& resolveTexture,
                TextureColorSpace colorSpace = TextureColorSpace::Linear)
{
  const auto entry = owner.find(property);
  if (entry == owner.end())
    return;
  const auto index = ReadIndex(entry->at("index"));
  const auto texture = resolveTexture(index, colorSpace);
  MaterialTextureCoordinates coordinates;
  if (const auto channel = entry->find("texCoord"); channel != entry->end())
    coordinates.channel = ReadIndex(*channel);
  if (const auto extensions = entry->find("extensions"); extensions != entry->end())
  {
    if (const auto transform = extensions->find("KHR_texture_transform"); transform != extensions->end())
    {
      auto& uv = coordinates.transform.emplace();
      if (const auto offset = transform->find("offset"); offset != transform->end())
        uv.offset = ReadVec2(*offset);
      if (const auto scale = transform->find("scale"); scale != transform->end())
        uv.scale = ReadVec2(*scale);
      uv.rotation = transform->value("rotation", 0.0f);
      if (const auto channel = transform->find("texCoord"); channel != transform->end())
        uv.channel = ReadIndex(*channel);
    }
    auto otherExtensions = *extensions;
    otherExtensions.erase("KHR_texture_transform");
    if (!otherExtensions.empty())
      result.properties.emplace(name + ".extensions", ReadProperty(otherExtensions));
  }
  result.textures.emplace(name, ImportedMaterialTexture{texture, texture.GetSampler(), coordinates});
}

ImportedMaterialDescription Describe(const MaterialAsset& material, const Json& json,
                                     const GLTFTextureResolver& resolveTexture)
{
  const auto pbr = json.value("pbrMetallicRoughness", Json::object());
  const auto extensions = json.value("extensions", Json::object());
  ImportedMaterialDescription result{.name = material.name, .sourceFormat = "gltf",
      .shadingModel = ImportedShadingModel::MetallicRoughness,
      .properties = {{"baseColorFactor", {material.baseColorFactor}},
                     {"alphaMode", {json.value("alphaMode", std::string("OPAQUE"))}},
                     {"alphaCutoff", {double(material.alphaCutoff)}},
                     {"doubleSided", {material.doubleSided}}}};
  if (extensions.contains("KHR_materials_unlit"))
    result.shadingModel = ImportedShadingModel::Unlit;
  else if (const auto legacy = extensions.find("KHR_materials_pbrSpecularGlossiness");
           legacy != extensions.end())
  {
    result.shadingModel = ImportedShadingModel::SpecularGlossiness;
    result.properties.emplace("diffuseFactor", ImportedMaterialProperty{
        legacy->contains("diffuseFactor") ? ReadVec4(legacy->at("diffuseFactor")) : Vec4(1.0f)});
    AddTexture(result, "diffuse", *legacy, "diffuseTexture", resolveTexture, TextureColorSpace::SRGB);
  }

  const bool metallicRoughness = result.shadingModel == ImportedShadingModelID{ImportedShadingModel::MetallicRoughness};
  if (metallicRoughness || pbr.contains("metallicFactor"))
    result.properties.emplace("metallicFactor", ImportedMaterialProperty{double(material.metallicFactor)});
  if (metallicRoughness || pbr.contains("roughnessFactor"))
    result.properties.emplace("roughnessFactor", ImportedMaterialProperty{double(material.roughnessFactor)});
  if (result.shadingModel != ImportedShadingModelID{ImportedShadingModel::Unlit} || json.contains("emissiveFactor"))
    result.properties.emplace("emissiveFactor", ImportedMaterialProperty{material.emissiveFactor});
  if (material.normalTexture)
    result.properties.emplace("normalScale", ImportedMaterialProperty{double(material.normalTexture->scale)});
  if (material.occlusionTexture)
    result.properties.emplace("occlusionStrength",
                              ImportedMaterialProperty{double(material.occlusionTexture->strength)});

  AddTexture(result, "baseColor", pbr, "baseColorTexture", resolveTexture, TextureColorSpace::SRGB);
  AddTexture(result, "metallicRoughness", pbr, "metallicRoughnessTexture", resolveTexture);
  AddTexture(result, "normal", json, "normalTexture", resolveTexture);
  AddTexture(result, "occlusion", json, "occlusionTexture", resolveTexture);
  AddTexture(result, "emissive", json, "emissiveTexture", resolveTexture, TextureColorSpace::SRGB);
  if (json.contains("extras"))
    result.properties.emplace("extras", ReadProperty(json.at("extras")));

  // Extension payloads keep their original names and structure. Resolve known
  // texture fields alongside the payload so importers have lazy handles.
  struct ExtensionTexture
  {
    const char* extension;
    const char* property;
    TextureColorSpace colorSpace = TextureColorSpace::Linear;
  };
  constexpr ExtensionTexture extensionTextures[] = {
      {"KHR_materials_anisotropy", "anisotropyTexture"},
      {"KHR_materials_clearcoat", "clearcoatTexture"},
      {"KHR_materials_clearcoat", "clearcoatRoughnessTexture"},
      {"KHR_materials_clearcoat", "clearcoatNormalTexture"},
      {"KHR_materials_diffuse_transmission", "diffuseTransmissionTexture"},
      {"KHR_materials_diffuse_transmission", "diffuseTransmissionColorTexture", TextureColorSpace::SRGB},
      {"KHR_materials_iridescence", "iridescenceTexture"},
      {"KHR_materials_iridescence", "iridescenceThicknessTexture"},
      {"KHR_materials_pbrSpecularGlossiness", "specularGlossinessTexture", TextureColorSpace::SRGB},
      {"KHR_materials_sheen", "sheenColorTexture", TextureColorSpace::SRGB},
      {"KHR_materials_sheen", "sheenRoughnessTexture"},
      {"KHR_materials_specular", "specularTexture"},
      {"KHR_materials_specular", "specularColorTexture", TextureColorSpace::SRGB},
      {"KHR_materials_transmission", "transmissionTexture"},
      {"KHR_materials_volume", "thicknessTexture"},
  };
  if (!extensions.empty())
    result.properties.emplace("extensions", ReadProperty(extensions));
  for (const auto& [extension, property, colorSpace] : extensionTextures)
    if (const auto entry = extensions.find(extension); entry != extensions.end())
      AddTexture(result, std::string(extension) + "." + property, *entry, property, resolveTexture, colorSpace);
  return result;
}
} // namespace

std::vector<ImportedMaterialDescription> DescribeGLTFMaterials(
    const std::filesystem::path& path, const GLTFAsset& asset,
    const GLTFTextureResolver& resolveTexture)
{
  std::vector<ImportedMaterialDescription> result;
  if (asset.materials.empty())
    return result;
  try
  {
    const auto json = ReadDocument(path);
    const auto& materials = json.at("materials");
    if (!materials.is_array() || materials.size() != asset.materials.size())
      throw std::runtime_error("glTF material catalog does not match its document");
    result.reserve(materials.size());
    for (std::size_t i = 0; i < materials.size(); ++i)
      result.push_back(Describe(asset.materials[i], materials[i], resolveTexture));
  }
  catch (const std::exception& error)
  {
    throw std::runtime_error("glTF material metadata in '" + path.string() + "': " + error.what());
  }
  return result;
}
} // namespace Lighthouse::SceneMaterialImport
