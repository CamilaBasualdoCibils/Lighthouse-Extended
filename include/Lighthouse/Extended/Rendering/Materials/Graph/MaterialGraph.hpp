#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialParameter.hpp>

namespace Lighthouse::Extended::Materials
{
struct ParameterReference { std::string name; };
struct NodeOutput { std::string node, pin; };
using Binding = std::variant<Value, ParameterReference, NodeOutput>;
using Bindings = std::map<std::string, Binding, std::less<>>;

struct GraphNode
{
  std::string definition;
  Bindings inputs;
  ParameterValues configuration;
  std::optional<std::string> textureParameter;
};

class MaterialGraph
{
public:
  GraphNode& AddNode(std::string id, GraphNode node);
  bool RemoveNode(std::string_view id);
  const auto& Nodes() const { return nodes_; }
  Bindings outputs;

private:
  std::map<std::string, GraphNode, std::less<>> nodes_;
};
}
