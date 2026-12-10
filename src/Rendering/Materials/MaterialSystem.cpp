#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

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
  for (const auto& [name, pin] : model.inputs)
    if (pin.defaultValue && TypeOf(*pin.defaultValue) != pin.type)
      throw std::invalid_argument("Incompatible default for shading model '" + model.id + "' input '" + name + "'");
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

MaterialModule MaterialSystem::Compile(const Material& material) const
{
  return MaterialCompiler::Compile(*this, material);
}
}
