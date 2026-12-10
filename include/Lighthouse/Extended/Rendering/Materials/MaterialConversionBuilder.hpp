#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Material.hpp>

namespace Lighthouse::Extended::Materials
{
class MaterialSystem;
struct ShadingModel;

class MaterialConversionBuilder
{
public:
  void MapOutput(std::string_view source, std::string_view destination);
  void SetOutput(std::string_view destination, Binding binding);
  GraphNode& AddNode(std::string id, GraphNode node);

private:
  friend class MaterialSystem;
  MaterialConversionBuilder(const MaterialSystem& system, const Material& source,
                            const ShadingModel& sourceModel, const ShadingModel& destinationModel);
  Material Build() &&;
  ValueType BindingType(const Binding& binding) const;

  const MaterialSystem& m_system;
  const Material& m_source;
  const ShadingModel& m_sourceModel;
  const ShadingModel& m_destinationModel;
  Material m_material;
};
} // namespace Lighthouse::Extended::Materials
