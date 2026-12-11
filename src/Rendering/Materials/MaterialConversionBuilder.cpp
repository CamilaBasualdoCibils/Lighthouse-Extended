#include <Lighthouse/Extended/Rendering/Materials/MaterialConversionBuilder.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <set>

namespace Lighthouse::Extended::Materials
{
MaterialConversionBuilder::MaterialConversionBuilder(const MaterialSystem& system, const Material& source,
    const ShadingModel& sourceModel, const ShadingModel& destinationModel)
    : m_system(system), m_source(source), m_sourceModel(sourceModel),
      m_destinationModel(destinationModel), m_material(source)
{
  m_material.id += ".unlit";
  m_material.shadingType = destinationModel.shadingType;
  m_material.shadingModel = destinationModel.id;
  m_material.graph.outputs.clear();
}

void MaterialConversionBuilder::MapOutput(std::string_view source, std::string_view destination)
{
  const auto sourcePin = m_sourceModel.inputs.find(source);
  if (sourcePin == m_sourceModel.inputs.end())
    throw std::invalid_argument("Unknown source material output '" + std::string(source) + "'");
  const auto destinationPin = m_destinationModel.inputs.find(destination);
  if (destinationPin == m_destinationModel.inputs.end())
    throw std::invalid_argument("Unknown Unlit output '" + std::string(destination) + "'");
  if (sourcePin->second.type != destinationPin->second.type)
    throw std::invalid_argument("Cannot map source output '" + std::string(source) + "' to Unlit output '" +
                                std::string(destination) + "' with a different type");

  if (const auto binding = m_source.graph.outputs.find(source); binding != m_source.graph.outputs.end())
    SetOutput(destination, binding->second);
  else if (sourcePin->second.defaultValue)
    SetOutput(destination, *sourcePin->second.defaultValue);
  else
    throw std::invalid_argument("Source material output '" + std::string(source) + "' has no binding or default");
}

void MaterialConversionBuilder::SetOutput(std::string_view destination, Binding binding)
{
  const auto pin = m_destinationModel.inputs.find(destination);
  if (pin == m_destinationModel.inputs.end())
    throw std::invalid_argument("Unknown Unlit output '" + std::string(destination) + "'");
  if (pin->second.type != BindingType(binding))
    throw std::invalid_argument("Wrong binding type for Unlit output '" + std::string(destination) + "'");
  m_material.graph.outputs.insert_or_assign(std::string(destination), std::move(binding));
}

GraphNode& MaterialConversionBuilder::AddNode(std::string id, GraphNode node)
{
  m_system.GetNode(node.definition);
  return m_material.graph.AddNode(std::move(id), std::move(node));
}

ValueType MaterialConversionBuilder::BindingType(const Binding& binding) const
{
  if (const auto* value = std::get_if<Value>(&binding))
    return TypeOf(*value);
  if (const auto* reference = std::get_if<ParameterReference>(&binding))
  {
    const auto parameter = m_material.parameters.find(reference->name);
    if (parameter == m_material.parameters.end())
      throw std::invalid_argument("Unknown material parameter '" + reference->name + "'");
    return parameter->second.type;
  }

  const auto& reference = std::get<NodeOutput>(binding);
  const auto node = m_material.graph.Nodes().find(reference.node);
  if (node == m_material.graph.Nodes().end())
    throw std::invalid_argument("Unknown graph node '" + reference.node + "'");
  const auto& definition = m_system.GetNode(node->second.definition);
  const auto output = definition.outputs.find(reference.pin);
  if (output == definition.outputs.end())
    throw std::invalid_argument("Unknown graph node output '" + reference.node + "." + reference.pin + "'");
  return output->second.type;
}

Material MaterialConversionBuilder::Build() &&
{
  for (const auto& [name, pin] : m_destinationModel.inputs)
    if (!pin.defaultValue && !m_material.graph.outputs.contains(name))
      throw std::invalid_argument("Missing required Unlit output '" + name + "'");
  std::set<std::string_view> usedNodes, usedParameters, usedTextures;
  const auto visit = [&](const auto& self, const Binding& binding) -> void
  {
    if (const auto* parameter = std::get_if<ParameterReference>(&binding))
      usedParameters.insert(parameter->name);
    if (const auto* output = std::get_if<NodeOutput>(&binding))
    {
      const auto& node = m_material.graph.Nodes().at(output->node);
      if (!usedNodes.insert(output->node).second)
        return;
      if (node.textureParameter)
        usedTextures.insert(*node.textureParameter);
      for (const auto& [name, input] : node.inputs)
        self(self, input);
    }
  };
  for (const auto& [name, binding] : m_material.graph.outputs)
    visit(visit, binding);

  // Keep the graph entries referenced by the new output bindings, including
  // every dependency of a reachable node.
  std::erase_if(m_material.parameters, [&](const auto& entry) { return !usedParameters.contains(entry.first); });
  std::erase_if(m_material.textureParameters, [&](const auto& entry) { return !usedTextures.contains(entry.first); });
  std::vector<std::string> unused;
  for (const auto& [id, node] : m_material.graph.Nodes())
    if (!usedNodes.contains(id))
      unused.push_back(id);
  for (const auto& id : unused)
    m_material.graph.RemoveNode(id);
  return std::move(m_material);
}
} // namespace Lighthouse::Extended::Materials
