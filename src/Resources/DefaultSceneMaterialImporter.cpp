#include "SceneMaterialImport.hpp"

#include <spdlog/spdlog.h>

namespace Lighthouse::SceneMaterialImport
{
namespace
{
namespace Graph = Extended::Materials;

const std::shared_ptr<const Graph::Material>& PreviewDefinition()
{
  static const auto definition = []
  {
    Graph::Material material{.id = "lighthouse.imported.unlit",
        .name = "Imported Surface Unlit",
        .domain = "lighthouse.surface", .shadingType = "lighthouse.unlit",
        .shadingModel = "lighthouse.unlit.standard",
        .parameters = {{"Color", {Graph::ValueType::Float3, Vec3(1.0f)}},
                       {"Opacity", {Graph::ValueType::Float, 1.0f}}}};
    material.graph.outputs["Color"] = Graph::ParameterReference{"Color"};
    material.graph.outputs["Opacity"] = Graph::ParameterReference{"Opacity"};
    return std::make_shared<const Graph::Material>(std::move(material));
  }();
  return definition;
}

template <class T>
const T* FindProperty(const ImportedMaterialDescription& description, std::string_view name)
{
  const auto property = description.properties.find(name);
  return property == description.properties.end() ? nullptr : std::get_if<T>(&property->second.value);
}

std::string_view ShadingModelName(const ImportedShadingModelID& model)
{
  if (const auto* name = std::get_if<std::string>(&model))
    return *name;
  switch (std::get<ImportedShadingModel>(model))
  {
  case ImportedShadingModel::Unlit: return "Unlit";
  case ImportedShadingModel::Lambert: return "Lambert";
  case ImportedShadingModel::Phong: return "Phong";
  case ImportedShadingModel::BlinnPhong: return "Blinn–Phong";
  case ImportedShadingModel::MetallicRoughness: return "Metallic–Roughness";
  case ImportedShadingModel::SpecularGlossiness: return "Specular–Glossiness";
  case ImportedShadingModel::Unknown: return "Unknown";
  }
  return "Unknown";
}

void WarnUnsupported(const ImportedMaterialDescription& description, std::string_view colorTexture)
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
    if (name == "extensions")
    {
      if (const auto* extensions = std::get_if<ImportedMaterialProperties>(&property.value))
        for (const auto& [extension, value] : *extensions)
          if (extension != "KHR_materials_unlit")
            add(extension);
    }
    else if (name == "alphaMode")
    {
      if (const auto* mode = std::get_if<std::string>(&property.value); mode && *mode != "OPAQUE")
        add("alpha mode " + *mode);
    }
    else if (name == "doubleSided")
    {
      if (const auto* enabled = std::get_if<bool>(&property.value); enabled && *enabled)
        add(name);
    }
    else if (name == "emissiveFactor")
    {
      if (const auto* emissive = std::get_if<Vec3>(&property.value); emissive && *emissive != Vec3(0))
        add(name);
    }
    else if (name != "baseColorFactor" && name != "diffuseFactor" && name != "alphaCutoff" && name != "extras")
      add(name);
  }
  for (const auto& [name, texture] : description.textures)
    if (name != colorTexture)
      add(name + " texture");

  if (!skipped.empty())
    spdlog::warn("Scene material '{}' ({}) has properties unused by Surface Unlit Standard: {}",
                 description.name, description.sourceFormat, skipped);
}
} // namespace

MaterialHandle ImportDefault(const ImportedMaterialDescription& description)
{
  if (description.shadingModel != ImportedShadingModelID{ImportedShadingModel::Unlit})
    spdlog::warn("Scene material '{}' ({}) uses unsupported shading model '{}'; using a Surface Unlit Standard preview",
                 description.name, description.sourceFormat, ShadingModelName(description.shadingModel));

  const auto* color = FindProperty<Vec4>(description, "diffuseFactor");
  const auto colorTexture = color ? "diffuse" : "baseColor";
  if (!color)
    color = FindProperty<Vec4>(description, "baseColorFactor");
  const auto rgba = color ? *color : Vec4(1.0f);
  auto material = MaterialResource::FromGraphInstance(std::make_shared<Graph::MaterialInstance>(
      PreviewDefinition(), Graph::ParameterValues{{"Color", Vec3(rgba)}, {"Opacity", rgba.a}},
      std::string{}, description.name));
  if (const auto texture = description.textures.find(colorTexture); texture != description.textures.end())
    material.SetTexture("baseColor", texture->second.texture, texture->second.coordinates);
  WarnUnsupported(description, colorTexture);
  return material;
}

MaterialHandle UnassignedMaterial()
{
  return MaterialResource::FromGraphInstance(std::make_shared<Graph::MaterialInstance>(PreviewDefinition()));
}
} // namespace Lighthouse::SceneMaterialImport
