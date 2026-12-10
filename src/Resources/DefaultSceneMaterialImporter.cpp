#include "SceneMaterialImport.hpp"

#include <algorithm>
#include <spdlog/spdlog.h>

namespace Lighthouse
{
namespace
{
namespace Graph = Extended::Materials;

std::shared_ptr<const Graph::Material> MakeDefinition(
    std::string id, std::string name, std::string type, std::string model, Graph::ParameterDefinitions parameters)
{
  Graph::Material material{.id = std::move(id), .name = std::move(name), .domain = "lighthouse.surface",
      .shadingType = std::move(type), .shadingModel = std::move(model), .parameters = std::move(parameters)};
  for (const auto& [parameter, definition] : material.parameters)
    material.graph.outputs.emplace(parameter, Graph::ParameterReference{parameter});
  return std::make_shared<const Graph::Material>(std::move(material));
}

const std::shared_ptr<const Graph::Material>& CookTorranceDefinition()
{
  static const auto definition = MakeDefinition(
      "lighthouse.imported.cook_torrance", "Imported Cook–Torrance", "lighthouse.lit", "lighthouse.cook_torrance",
      {{"BaseColor", {Graph::ValueType::Float3, Vec3(1.0f)}},
       {"Metallic", {Graph::ValueType::Float, 0.0f}},
       {"Roughness", {Graph::ValueType::Float, 0.5f}},
       {"Opacity", {Graph::ValueType::Float, 1.0f}}});
  return definition;
}

const std::shared_ptr<const Graph::Material>& UnlitDefinition()
{
  static const auto definition = MakeDefinition(
      "lighthouse.imported.unlit", "Imported Surface Unlit", "lighthouse.unlit", "lighthouse.unlit.standard",
      {{"Color", {Graph::ValueType::Float3, Vec3(1.0f)}},
       {"Opacity", {Graph::ValueType::Float, 1.0f}}});
  return definition;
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

MaterialHandle MakeInstance(const std::shared_ptr<const Graph::Material>& definition,
                            Graph::ParameterValues values, const std::string& name = {})
{
  return MaterialResource::FromGraphInstance(std::make_shared<Graph::MaterialInstance>(
      definition, std::move(values), std::string{}, name));
}

void BindColorTexture(const ImportedMaterialDescription& description, std::string_view name,
                      MaterialHandle& material)
{
  if (const auto texture = description.textures.find(name); texture != description.textures.end())
    material.SetTexture("baseColor", texture->second.texture, texture->second.coordinates);
}

void WarnUnsupported(const ImportedMaterialDescription& description, std::string_view model,
                     const std::vector<std::string_view>& usedProperties, std::string_view usedTexture,
                     std::string_view unsupportedAlpha = {})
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
    if (name != usedTexture)
      add(name + " texture");
  if (!unsupportedAlpha.empty())
    add(unsupportedAlpha);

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
  std::string unsupportedAlpha;
  const auto colorProperty = ColorProperty(description);
  if (const auto* color = FindProperty<Vec4>(description, colorProperty))
  {
    values.emplace("BaseColor", Vec3(*color));
    values.emplace("Opacity", color->a);
    usedProperties.push_back(colorProperty);
    if (color->a != 1.0f)
      unsupportedAlpha = std::string(colorProperty) + ".a";
  }
  for (const auto& [source, parameter] : {std::pair{"metallicFactor", "Metallic"}, {"roughnessFactor", "Roughness"}})
    if (const auto* value = FindProperty<double>(description, source))
    {
      values.emplace(parameter, static_cast<float>(*value));
      usedProperties.push_back(source);
    }
  auto material = MakeInstance(CookTorranceDefinition(), std::move(values), description.name);
  BindColorTexture(description, colorProperty == "diffuseFactor" ? "diffuse" : "baseColor", material);
  WarnUnsupported(description, "Cook–Torrance", usedProperties, {}, unsupportedAlpha);
  return material;
}

MaterialHandle ImportUnlit(const ImportedMaterialDescription& description)
{
  const auto colorProperty = ColorProperty(description);
  const auto* color = FindProperty<Vec4>(description, colorProperty);
  const auto colorTexture = colorProperty == "diffuseFactor" ? "diffuse" : "baseColor";
  auto rgba = color ? *color : Vec4(1.0f);
  auto material = MakeInstance(UnlitDefinition(), {{"Color", Vec3(rgba)}, {"Opacity", rgba.a}}, description.name);
  BindColorTexture(description, colorTexture, material);
  WarnUnsupported(description, "Surface Unlit Standard", {colorProperty}, colorTexture);
  return material;
}

MaterialHandle UnassignedMaterial(bool useDefaultImporter)
{
  return MakeInstance(useDefaultImporter ? CookTorranceDefinition() : UnlitDefinition(), {});
}
} // namespace SceneMaterialImport
} // namespace Lighthouse
