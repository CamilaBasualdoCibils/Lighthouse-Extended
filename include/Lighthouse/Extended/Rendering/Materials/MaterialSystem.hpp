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
  Material CreateMaterial(std::string_view shadingModel, std::string id, std::string name = {}) const;
  Lighthouse::MaterialHandle CreateMaterialInstance(std::string_view shadingModel,
      ParameterValues overrides = {}) const;
  Lighthouse::MaterialHandle CreateMaterialInstance(const Lighthouse::MaterialHandle& material,
      ParameterValues overrides = {}) const;
  const Lighthouse::MaterialHandle& GetDefaultMaterial(std::string_view shadingModel) const;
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

  // Both graph definitions and instances use MaterialHandle. Derived handles
  // read their source's parameters and texture bindings.
  Lighthouse::MaterialHandle GetUnlitMaterial(const Lighthouse::MaterialHandle& material) const
  {
    return GetUnlitMaterialInstance(material);
  }
  Lighthouse::MaterialHandle GetUnlitMaterialInstance(const Lighthouse::MaterialHandle& material) const;

private:
  std::map<std::string, ShaderNode, std::less<>> nodes_;
  std::map<std::string, MaterialDomain, std::less<>> domains_;
  std::map<std::string, ShadingType, std::less<>> types_;
  std::map<std::string, ShadingModel, std::less<>> models_;

  struct UnlitInstance
  {
    std::weak_ptr<const Material> sourceGraph;
    std::weak_ptr<Lighthouse::MaterialResource::State> derived;
  };
  mutable std::map<std::weak_ptr<const Material>, std::weak_ptr<const Material>, std::owner_less<>> unlitGraphs_;
  mutable std::map<std::uint64_t, UnlitInstance> unlitInstances_;
  mutable unsigned conversionsSinceCleanup_{};
  mutable std::map<std::string, Lighthouse::MaterialHandle, std::less<>> defaultMaterials_;
};
}
