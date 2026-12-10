#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialModule.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Domains/MaterialDomain.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialInstance.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Nodes/ShaderNode.hpp>
#include <Lighthouse/Extended/Rendering/Materials/ShadingModels/ShadingModel.hpp>
#include <Lighthouse/Extended/Rendering/Materials/ShadingTypes/ShadingType.hpp>

#include <Lighthouse/Extended/Resources/Material.hpp>

namespace Lighthouse::Extended::Materials
{
class MaterialSystem
{
public:
  void RegisterBuiltins();
  void Register(ShaderNode node);
  void Register(MaterialDomain domain);
  void Register(ShadingType type);
  void Register(ShadingModel model);
  const ShaderNode& GetNode(std::string_view id) const;
  const MaterialDomain& GetDomain(std::string_view id) const;
  const ShadingType& GetShadingType(std::string_view id) const;
  const ShadingModel& GetShadingModel(std::string_view id) const;

  Lighthouse::MaterialResource LoadMaterial(const std::filesystem::path& path) const;
  Lighthouse::MaterialResource LoadMaterialInstance(
      const std::filesystem::path& path, const Lighthouse::MaterialResource& parent) const;
  void LoadShaderNode(const std::filesystem::path& path);
  MaterialModule Compile(const Material& material) const;

private:
  std::map<std::string, ShaderNode, std::less<>> nodes_;
  std::map<std::string, MaterialDomain, std::less<>> domains_;
  std::map<std::string, ShadingType, std::less<>> types_;
  std::map<std::string, ShadingModel, std::less<>> models_;
};
}
