#include <Lighthouse/Extended/Rendering/Materials/Graph/MaterialGraph.hpp>

#include <stdexcept>

namespace Lighthouse::Extended::Materials
{
GraphNode& MaterialGraph::AddNode(std::string id, GraphNode node)
{
  if (id.empty())
    throw std::invalid_argument("Graph node ID cannot be empty");
  const auto [position, inserted] = nodes_.try_emplace(id, std::move(node));
  if (!inserted)
    throw std::invalid_argument("Duplicate graph node ID '" + id + "'");
  return position->second;
}

bool MaterialGraph::RemoveNode(std::string_view id)
{
  const auto position = nodes_.find(id);
  if (position == nodes_.end())
    return false;
  // Own the ID across erasure, including when the caller passed a map key.
  const auto removed = position->first;
  nodes_.erase(position);
  const auto usesNode = [&removed](const auto& entry)
  {
    const auto* output = std::get_if<NodeOutput>(&entry.second);
    return output && output->node == removed;
  };
  for (auto& [name, node] : nodes_)
    std::erase_if(node.inputs, usesNode);
  std::erase_if(outputs, usesNode);
  return true;
}
}
