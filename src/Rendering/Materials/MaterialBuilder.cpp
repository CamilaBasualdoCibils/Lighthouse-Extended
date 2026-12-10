#include <Lighthouse/Extended/Rendering/Materials/MaterialBuilder.hpp>
#include <stdexcept>

namespace Lighthouse::Extended::Materials
{
ParameterReference MaterialBuilder::AddParameter(std::string name, Value defaultValue)
{
  if (m_material.textureParameters.contains(name) ||
      !m_material.parameters.emplace(name, MaterialParameter{TypeOf(defaultValue), defaultValue}).second)
    throw std::invalid_argument("Duplicate material parameter '" + name + "'");
  return {std::move(name)};
}

void MaterialBuilder::AddTextureParameter(std::string name, std::optional<Float4> fallback)
{
  if (m_material.parameters.contains(name) ||
      !m_material.textureParameters.emplace(name, TextureParameter{fallback}).second)
    throw std::invalid_argument("Duplicate material parameter '" + name + "'");
}

NodeOutput MaterialBuilder::SampleTexture(std::string node, std::string parameter)
{
  if (!m_material.textureParameters.contains(parameter))
    throw std::invalid_argument("Unknown material texture parameter '" + parameter + "'");
  AddNode(node, {.definition = "lighthouse.texture.sample2d", .textureParameter = std::move(parameter)});
  return {std::move(node), "Result"};
}

GraphNode& MaterialBuilder::AddNode(std::string id, GraphNode node)
{
  return m_material.graph.AddNode(std::move(id), std::move(node));
}

void MaterialBuilder::AddTexturedColor(std::string parameter, std::string output)
{
  auto factor = AddParameter(std::move(parameter), Float3(1));
  AddTextureParameter("baseColor", Float4(1));
  auto sample = SampleTexture("albedoSample", "baseColor");
  AddNode("albedoColor", {.definition = "lighthouse.texture.color",
      .inputs = {{"Factor", std::move(factor)}, {"Sample", std::move(sample)}}});
  MapOutput(std::move(output), NodeOutput{"albedoColor", "Result"});
}

void MaterialBuilder::AddTexturedFactor(std::string parameter, float defaultValue, NodeOutput sample,
                                       float channel, std::string output)
{
  auto factor = AddParameter(parameter, defaultValue);
  auto selection = AddParameter(parameter + "Channel", channel);
  auto id = parameter + "Sample";
  AddNode(id, {.definition = "lighthouse.texture.channel",
      .inputs = {{"Channel", std::move(selection)}, {"Factor", std::move(factor)}, {"Sample", std::move(sample)}}});
  MapOutput(std::move(output), NodeOutput{std::move(id), "Result"});
}

void MaterialBuilder::MapOutput(std::string name, Binding value)
{
  m_material.graph.outputs.insert_or_assign(std::move(name), std::move(value));
}
}
