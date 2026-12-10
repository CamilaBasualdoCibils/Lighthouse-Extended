#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialBuilder.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialConversionBuilder.hpp>

#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialCompiler.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>

#include <stdexcept>

namespace Lighthouse::Extended::Materials
{
void RegisterBuiltinNodes(MaterialSystem&);
void RegisterSurface(MaterialSystem&);
void RegisterSurfaceUnlitType(MaterialSystem&);
void RegisterSurfaceLitType(MaterialSystem&);
void RegisterSurfaceLitModels(MaterialSystem&);
void RegisterSurfaceUnlitModel(MaterialSystem&);

namespace
{
template <class Registry, class Definition>
void RegisterDefinition(Registry& registry, Definition definition)
{
  const auto id = definition.id;
  if (id.empty() || !registry.try_emplace(id, std::move(definition)).second)
    throw std::invalid_argument("Empty or duplicate material definition ID '" + id + "'");
}

template <class Registry>
const auto& Find(const Registry& registry, std::string_view id, std::string_view kind)
{
  const auto entry = registry.find(id);
  if (entry == registry.end())
    throw std::invalid_argument("Unknown " + std::string(kind) + " '" + std::string(id) + "'");
  return entry->second;
}
}

void MaterialSystem::RegisterBuiltins()
{
  RegisterSurface(*this);
  RegisterSurfaceUnlitType(*this);
  RegisterSurfaceUnlitModel(*this);
  RegisterSurfaceLitType(*this);
  RegisterSurfaceLitModels(*this);
  RegisterBuiltinNodes(*this);
}

void MaterialSystem::Register(ShaderNode node) { RegisterDefinition(nodes_, std::move(node)); }
void MaterialSystem::Register(MaterialDomain domain) { RegisterDefinition(domains_, std::move(domain)); }

void MaterialSystem::Register(ShadingType type)
{
  GetDomain(type.domain);
  RegisterDefinition(types_, std::move(type));
}

void MaterialSystem::Register(ShadingModel model)
{
  if (GetShadingType(model.shadingType).domain != model.domain)
    throw std::invalid_argument("Incompatible domain for shading model '" + model.id + "'");
  if (model.domain == "lighthouse.surface" && !model.convertToUnlit)
    throw std::invalid_argument("Surface shading model '" + model.id + "' requires ConvertToUnlit");
  for (const auto& [name, pin] : model.inputs)
    if (pin.defaultValue && TypeOf(*pin.defaultValue) != pin.type)
      throw std::invalid_argument("Incompatible default for shading model '" + model.id + "' input '" + name + "'");
  if (!model.buildDefaultMaterial)
    throw std::invalid_argument("Shading model '" + model.id + "' requires BuildDefaultMaterial");
  RegisterDefinition(models_, std::move(model));
}

const ShaderNode& MaterialSystem::GetNode(std::string_view id) const
{
  return Find(nodes_, id, "shader node");
}
const MaterialDomain& MaterialSystem::GetDomain(std::string_view id) const
{
  return Find(domains_, id, "material domain");
}
const ShadingType& MaterialSystem::GetShadingType(std::string_view id) const
{
  return Find(types_, id, "shading type");
}
const ShadingModel& MaterialSystem::GetShadingModel(std::string_view id) const
{
  return Find(models_, id, "shading model");
}

Lighthouse::MaterialResource MaterialSystem::LoadMaterial(
    const std::filesystem::path& path) const
{
  return Lighthouse::MaterialResource::FromGraph(path);
}

Lighthouse::MaterialResource MaterialSystem::LoadMaterialInstance(
    const std::filesystem::path& path, const Lighthouse::MaterialResource& parent) const
{
  auto instance = Lighthouse::MaterialResource::FromGraphInstance(
      ReadMaterialInstanceYaml(path, parent.ResolveGraph()));
  for (const auto& [name, texture] : parent.GetTextures())
    instance.SetTexture(name, texture, parent.GetTextureCoordinates(name));
  return instance;
}

void MaterialSystem::LoadShaderNode(const std::filesystem::path& path)
{
  Register(ReadShaderNodeYaml(path));
}

Lighthouse::MaterialHandle MaterialSystem::GetUnlitMaterialInstance(
    const Lighthouse::MaterialHandle& material) const
{
  const auto source = material.GetGraphInstance();
  if (!source)
    return material;

  const auto& graph = source->GetMaterial();
  const auto& model = GetShadingModel(graph->shadingModel);
  if (model.domain != "lighthouse.surface" || graph->domain != model.domain ||
      graph->shadingType != model.shadingType)
    throw std::invalid_argument("Material '" + graph->id + "' requires a compatible Surface shading model for Unlit");
  if (model.shadingType == "lighthouse.unlit")
    return material;

  const auto id = material.GetID();
  if (const auto entry = unlitInstances_.find(id); entry != unlitInstances_.end() &&
      entry->second.sourceGraph.lock() == graph)
    if (auto derived = entry->second.derived.lock())
      return Lighthouse::MaterialResource::ReuseDerived(material, std::move(derived));

  // The cache holds no resources alive after the scene and its draws release them.
  if (++conversionsSinceCleanup_ == 64)
  {
    std::erase_if(unlitGraphs_, [](const auto& entry) { return entry.second.expired(); });
    std::erase_if(unlitInstances_, [](const auto& entry) { return entry.second.derived.expired(); });
    conversionsSinceCleanup_ = 0;
  }

  std::shared_ptr<const Material> derivedGraph;
  if (const auto entry = unlitGraphs_.find(graph); entry != unlitGraphs_.end())
    derivedGraph = entry->second.lock();
  if (!derivedGraph)
  {
    try
    {
      MaterialConversionBuilder builder(*this, *graph, model, GetShadingModel("lighthouse.unlit.standard"));
      model.convertToUnlit(builder);
      derivedGraph = std::make_shared<const Material>(std::move(builder).Build());
    }
    catch (const std::exception& error)
    {
      throw std::runtime_error("Material '" + graph->id + "' [" + model.id + "] to Unlit: " + error.what());
    }
    unlitGraphs_.insert_or_assign(graph, derivedGraph);
  }

  auto derived = Lighthouse::MaterialResource::FromGraphInstance(std::make_shared<MaterialInstance>(
      std::move(derivedGraph), ParameterValues{}, source->GetId(), source->GetName(), source));
  unlitInstances_.insert_or_assign(id, UnlitInstance{graph, derived.state});
  return Lighthouse::MaterialResource::ReuseDerived(material, std::move(derived.state));
}

Material MaterialSystem::CreateMaterial(std::string_view shadingModel, std::string id, std::string name) const
{
  const auto& model = GetShadingModel(shadingModel);
  if (id.empty())
    throw std::invalid_argument("Material ID cannot be empty");
  return {.id = std::move(id), .name = std::move(name), .domain = model.domain,
          .shadingType = model.shadingType, .shadingModel = model.id};
}

const Lighthouse::MaterialHandle& MaterialSystem::GetDefaultMaterial(std::string_view shadingModel) const
{
  if (const auto cached = defaultMaterials_.find(shadingModel); cached != defaultMaterials_.end())
    return cached->second;
  const auto& model = GetShadingModel(shadingModel);
  MaterialBuilder builder(CreateMaterial(shadingModel, model.id + ".default", model.id));
  model.buildDefaultMaterial(builder);
  return defaultMaterials_.emplace(model.id, Lighthouse::MaterialResource::FromGraph(std::move(builder).Build()))
      .first->second;
}

Lighthouse::MaterialHandle MaterialSystem::CreateMaterialInstance(
    std::string_view shadingModel, ParameterValues overrides) const
{
  return CreateMaterialInstance(GetDefaultMaterial(shadingModel), std::move(overrides));
}

Lighthouse::MaterialHandle MaterialSystem::CreateMaterialInstance(
    const Lighthouse::MaterialHandle& material, ParameterValues overrides) const
{
  return material.Instantiate(std::move(overrides));
}

MaterialModule MaterialSystem::Compile(const Material& material) const
{
  return MaterialCompiler::Compile(*this, material);
}
}
