#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Material.hpp>

namespace Lighthouse::Extended::Materials
{
class MaterialBuilder
{
public:
  explicit MaterialBuilder(Material material) : m_material(std::move(material)) {}
  ParameterReference AddParameter(std::string name, Value defaultValue);
  void AddTextureParameter(std::string name, std::optional<Float4> fallback = {});
  NodeOutput SampleTexture(std::string node, std::string parameter);
  GraphNode& AddNode(std::string id, GraphNode node);
  void MapOutput(std::string name, Binding value);
  void AddTexturedColor(std::string parameter, std::string output);
  void AddTexturedFactor(std::string parameter, float defaultValue, NodeOutput sample,
                         float channel, std::string output);
  Material Build() && { return std::move(m_material); }

private:
  Material m_material;
};
}
