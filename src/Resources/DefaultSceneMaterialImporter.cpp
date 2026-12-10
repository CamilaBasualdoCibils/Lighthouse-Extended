#include "SceneMaterialImport.hpp"
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

#include <algorithm>
#include <spdlog/spdlog.h>

namespace Lighthouse
{
namespace
{
namespace Graph = Extended::Materials;

const Graph::MaterialSystem& BuiltinMaterials()
{
  static const auto system = []
  {
    Graph::MaterialSystem materials;
    materials.RegisterBuiltins();
    materials.GetDefaultMaterial("lighthouse.cook_torrance");
    materials.GetDefaultMaterial("lighthouse.unlit.standard");
    return materials;
  }();
  return system;
}

template <class T>
const T* FindProperty(const ImportedMaterialDescription& description, std::string_view name)
{
  const auto property = description.properties.find(name);
  return property == description.properties.end() ? nullptr : std::get_if<T>(&property->second.value);
}

std::string_view ColorProperty(const ImportedMaterialDescription& description)
{
  if (FindProperty<Vec4>(description, "diffuseFactor"))
    return "diffuseFactor";
  if (FindProperty<Vec4>(description, "baseColorFactor"))
    return "baseColorFactor";
  return {};
}

void BindColorTexture(const ImportedMaterialDescription& description, std::string_view name,
                      MaterialHandle& material)
{
  if (const auto texture = description.textures.find(name); texture != description.textures.end())
    material.SetTexture("baseColor", texture->second.texture, texture->second.coordinates);
}

void WarnUnsupported(const ImportedMaterialDescription& description, std::string_view model,
                     const std::vector<std::string_view>& usedProperties, std::string_view usedTexture,
                     bool useLitTextures = false)
{
  std::string skipped;
  const auto add = [&](std::string_view name)
  {
    if (!skipped.empty())
      skipped += ", ";
    skipped += name;
  };
  for (const auto& [name, property] : description.properties)
  {
    if (std::ranges::find(usedProperties, name) != usedProperties.end())
      continue;
    if (name == "extensions")
    {
      if (const auto* extensions = std::get_if<ImportedMaterialProperties>(&property.value))
      {
        for (const auto& [extension, value] : *extensions)
          if (extension != "KHR_materials_unlit" || model != "Surface Unlit Standard")
            add(extension);
        continue;
      }
    }
    if (name == "alphaMode")
    {
      if (const auto* mode = std::get_if<std::string>(&property.value))
      {
        if (*mode != "OPAQUE")
          add("alphaMode (" + *mode + ")");
        continue;
      }
    }
    if (name == "alphaCutoff")
    {
      const auto* mode = FindProperty<std::string>(description, "alphaMode");
      const auto* cutoff = std::get_if<double>(&property.value);
      if ((!mode || *mode != "MASK") && cutoff && *cutoff == 0.5)
        continue;
    }
    if (name == "doubleSided" && std::get_if<bool>(&property.value) && !std::get<bool>(property.value))
      continue;
    if (name == "emissiveFactor" && std::get_if<Vec3>(&property.value) && std::get<Vec3>(property.value) == Vec3(0))
      continue;
    add(name);
  }
  for (const auto& [name, texture] : description.textures)
    if (name != usedTexture && !(useLitTextures && (name == "metallicRoughness" || name == "normal" || name == "emissive")))
      add(name + " texture");

  if (!skipped.empty())
    spdlog::warn("Scene material '{}' ({}) has fields unsupported by {}: {}",
                 description.name, description.sourceFormat, model, skipped);
}
} // namespace

namespace SceneMaterialImport
{
MaterialHandle ImportDefault(const ImportedMaterialDescription& description)
{
  Graph::ParameterValues values;
  std::vector<std::string_view> usedProperties;
  const auto colorProperty = ColorProperty(description);
  if (const auto* color = FindProperty<Vec4>(description, colorProperty))
  {
    values.emplace("BaseColor", Vec3(*color));
    values.emplace("Opacity", color->a);
    usedProperties.push_back(colorProperty);
  }
  for (const auto& [source, parameter] : {std::pair{"metallicFactor", "Metallic"}, {"roughnessFactor", "Roughness"},
                                           {"normalScale", "NormalScale"}})
    if (const auto* value = FindProperty<double>(description, source))
    {
      values.emplace(parameter, static_cast<float>(*value));
      usedProperties.push_back(source);
    }
  if (const auto* emissive = FindProperty<Vec3>(description, "emissiveFactor"))
  {
    values.emplace("Emissive", *emissive);
    usedProperties.push_back("emissiveFactor");
  }
  auto material = MaterialResource::FromGraphInstance(std::make_shared<Graph::MaterialInstance>(
      BuiltinMaterials().GetDefaultMaterial("lighthouse.cook_torrance").ResolveGraph(), std::move(values),
      std::string{}, description.name));
  const auto colorTexture = colorProperty == "diffuseFactor" ? "diffuse" : "baseColor";
  BindColorTexture(description, colorTexture, material);
  if (const auto texture = description.textures.find("metallicRoughness"); texture != description.textures.end())
  {
    material.SetTexture("metallicTexture", texture->second.texture, texture->second.coordinates);
    material.SetTexture("roughnessTexture", texture->second.texture, texture->second.coordinates);
  }
  for (const auto& [source, parameter] : {std::pair{"normal", "normalTexture"}, {"emissive", "emissiveTexture"}})
    if (const auto texture = description.textures.find(source); texture != description.textures.end())
      material.SetTexture(parameter, texture->second.texture, texture->second.coordinates);
  WarnUnsupported(description, "Cook–Torrance", usedProperties, colorTexture, true);
  return material;
}

MaterialHandle ImportUnlit(const ImportedMaterialDescription& description)
{
  const auto colorProperty = ColorProperty(description);
  const auto* color = FindProperty<Vec4>(description, colorProperty);
  const auto colorTexture = colorProperty == "diffuseFactor" ? "diffuse" : "baseColor";
  auto rgba = color ? *color : Vec4(1.0f);
  auto material = MaterialResource::FromGraphInstance(std::make_shared<Graph::MaterialInstance>(
      BuiltinMaterials().GetDefaultMaterial("lighthouse.unlit.standard").ResolveGraph(),
      Graph::ParameterValues{{"Color", Vec3(rgba)}, {"Opacity", rgba.a}}, std::string{}, description.name));
  BindColorTexture(description, colorTexture, material);
  WarnUnsupported(description, "Surface Unlit Standard", {colorProperty}, colorTexture);
  return material;
}

MaterialHandle UnassignedMaterial(bool useDefaultImporter)
{
  return BuiltinMaterials().CreateMaterialInstance(useDefaultImporter ? "lighthouse.cook_torrance" : "lighthouse.unlit.standard");
}
} // namespace SceneMaterialImport
} // namespace Lighthouse
