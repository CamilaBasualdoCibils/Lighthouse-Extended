#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>

#include <Lighthouse/Engine/Assets/YAML.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <set>
#include <type_traits>

namespace Lighthouse::Extended::Materials
{
namespace
{
std::string Scalar(const YAML::Node& node)
{
  if (!node.IsScalar() || node.Scalar().empty())
    throw std::invalid_argument("Expected a nonempty scalar");
  return node.Scalar();
}

void Map(const YAML::Node& node, std::initializer_list<std::string_view> fields = {})
{
  if (!node.IsMap())
    throw std::invalid_argument("Expected a map");
  std::set<std::string> keys;
  for (const auto& entry : node)
  {
    const auto key = Scalar(entry.first);
    if (!keys.insert(key).second)
      throw std::invalid_argument("Duplicate YAML key '" + key + "'");
    if (fields.size() && std::find(fields.begin(), fields.end(), key) == fields.end())
      throw std::invalid_argument("Unknown YAML field '" + key + "'");
  }
}

void Version(const YAML::Node& root)
{
  if (Scalar(root["version"]) != "1")
    throw std::invalid_argument("Expected YAML format version 1");
}

ValueType ReadType(const YAML::Node& node)
{
  const auto name = Scalar(node);
  for (const auto type : {ValueType::Float, ValueType::Float2, ValueType::Float3, ValueType::Float4})
    if (SlangType(type) == name)
      return type;
  throw std::invalid_argument("Unsupported material value type '" + name + "'");
}

float ReadFloat(const YAML::Node& node)
{
  if (!node.IsScalar() || node.Tag() == "!" || node.Tag() == "tag:yaml.org,2002:str")
    throw std::invalid_argument("Expected a numeric float");
  const auto result = node.as<float>();
  if (!std::isfinite(result))
    throw std::invalid_argument("Material values must be finite");
  return result;
}

Value ReadValue(const YAML::Node& node, std::optional<ValueType> expected = {})
{
  if (node.IsScalar() && (!expected || *expected == ValueType::Float))
    return ReadFloat(node);
  if (node.IsSequence())
  {
    const auto count = node.size();
    if (count == 2 && (!expected || *expected == ValueType::Float2))
      return Float2(ReadFloat(node[0]), ReadFloat(node[1]));
    if (count == 3 && (!expected || *expected == ValueType::Float3))
      return Float3(ReadFloat(node[0]), ReadFloat(node[1]), ReadFloat(node[2]));
    if (count == 4 && (!expected || *expected == ValueType::Float4))
      return Float4(ReadFloat(node[0]), ReadFloat(node[1]), ReadFloat(node[2]), ReadFloat(node[3]));
  }
  throw std::invalid_argument("Wrong material value shape");
}

YAML::Node EmitValue(const Value& value)
{
  return std::visit([](const auto& v)
  {
    if constexpr (std::is_same_v<std::decay_t<decltype(v)>, float>)
      return YAML::Node(v);
    else
    {
      YAML::Node result(YAML::NodeType::Sequence);
      for (int component = 0; component < v.length(); ++component)
        result.push_back(v[component]);
      return result;
    }
  }, value);
}

template <class Function>
auto At(std::string_view location, Function read)
{
  try
  {
    return read();
  }
  catch (const std::exception& error)
  {
    throw std::runtime_error(std::string(location) + ": " + error.what());
  }
}

template <class Function>
void ForFields(const YAML::Node& map, Function read)
{
  Map(map);
  for (const auto& entry : map)
  {
    const auto name = Scalar(entry.first);
    At(name, [&] { read(name, entry.second); });
  }
}

Bindings ReadBindings(const YAML::Node& map)
{
  Bindings bindings;
  ForFields(map, [&](const std::string& name, const YAML::Node& node)
  {
    Map(node, {"value", "parameter", "node"});
    if (node.size() != 1)
      throw std::invalid_argument("Expected exactly one of value, parameter, or node");
    if (node["value"])
      bindings.emplace(name, ReadValue(node["value"]));
    else if (node["parameter"])
      bindings.emplace(name, ParameterReference{Scalar(node["parameter"])});
    else
    {
      const auto reference = Scalar(node["node"]);
      const auto dot = reference.rfind('.');
      if (dot == std::string::npos || dot == 0 || dot + 1 == reference.size())
        throw std::invalid_argument("Expected a node reference in nodeId.Output form");
      bindings.emplace(name, NodeOutput{reference.substr(0, dot), reference.substr(dot + 1)});
    }
  });
  return bindings;
}

YAML::Node EmitBindings(const Bindings& bindings)
{
  YAML::Node map(YAML::NodeType::Map);
  for (const auto& [name, binding] : bindings)
  {
    YAML::Node entry(YAML::NodeType::Map);
    if (const auto* value = std::get_if<Value>(&binding))
      entry["value"] = EmitValue(*value);
    else if (const auto* parameter = std::get_if<ParameterReference>(&binding))
      entry["parameter"] = parameter->name;
    else
    {
      const auto& output = std::get<NodeOutput>(binding);
      entry["node"] = output.node + "." + output.pin;
    }
    map[name] = entry;
  }
  return map;
}

Pins ReadPins(const YAML::Node& map, bool allowDefault)
{
  Pins result;
  ForFields(map, [&](const std::string& name, const YAML::Node& node)
  {
    if (allowDefault)
      Map(node, {"type", "default"});
    else
      Map(node, {"type"});
    const auto type = ReadType(node["type"]);
    Pin pin{type};
    if (node["default"])
      pin.defaultValue = ReadValue(node["default"], type);
    result.emplace(name, std::move(pin));
  });
  return result;
}
}

Material ParseMaterialYaml(const YAML::Node& root)
{
  Map(root, {"version", "id", "name", "domain", "shadingType", "shadingModel", "parameters", "nodes", "outputs"});
  Version(root);
  const auto model = At("shadingModel", [&] { return Scalar(root["shadingModel"]); });
  Material material{.id = Scalar(root["id"]), .name = Scalar(root["name"]),
                    .domain = Scalar(root["domain"]), .shadingType = Scalar(root["shadingType"]),
                    .shadingModel = model};
  if (root["parameters"])
    ForFields(root["parameters"], [&](const std::string& name, const YAML::Node& parameter)
    {
      if (Scalar(parameter["type"]) == "texture2D")
      {
        Map(parameter, {"type", "fallback"});
        TextureParameter texture;
        if (parameter["fallback"])
          texture.fallback = std::get<Float4>(ReadValue(parameter["fallback"], ValueType::Float4));
        material.textureParameters.emplace(name, texture);
        return;
      }
      Map(parameter, {"type", "default"});
      const auto type = ReadType(parameter["type"]);
      material.parameters.emplace(name, MaterialParameter{type, ReadValue(parameter["default"], type)});
    });
  if (root["nodes"])
    ForFields(root["nodes"], [&](const std::string& id, const YAML::Node& node)
    {
      Map(node, {"type", "inputs", "configuration", "texture"});
      GraphNode definition{.definition = Scalar(node["type"])};
      if (node["inputs"])
        definition.inputs = ReadBindings(node["inputs"]);
      if (node["texture"])
        definition.textureParameter = Scalar(node["texture"]);
      if (node["configuration"])
        ForFields(node["configuration"], [&](const std::string& name, const YAML::Node& value)
        { definition.configuration.emplace(name, ReadValue(value)); });
      material.graph.AddNode(id, std::move(definition));
    });
  if (root["outputs"])
    material.graph.outputs = ReadBindings(root["outputs"]);
  return material;
}

Material ReadMaterialYaml(const std::filesystem::path& path)
{
  const auto root = Lighthouse::Assets::LoadYAML(path);
  return At(path.string(), [&] { return ParseMaterialYaml(root); });
}

std::string WriteMaterialYaml(const Material& material)
{
  YAML::Node root;
  root["version"] = 1;
  root["id"] = material.id;
  root["name"] = material.name;
  root["domain"] = material.domain;
  root["shadingType"] = material.shadingType;
  root["shadingModel"] = material.shadingModel;
  YAML::Node parameters(YAML::NodeType::Map), nodes(YAML::NodeType::Map);
  for (const auto& [name, parameter] : material.parameters)
  {
    parameters[name]["type"] = std::string(SlangType(parameter.type));
    parameters[name]["default"] = EmitValue(parameter.defaultValue);
  }
  for (const auto& [name, texture] : material.textureParameters)
  {
    parameters[name]["type"] = "texture2D";
    if (texture.fallback)
      parameters[name]["fallback"] = EmitValue(Value(*texture.fallback));
  }
  for (const auto& [id, node] : material.graph.Nodes())
  {
    nodes[id]["type"] = node.definition;
    if (node.textureParameter)
      nodes[id]["texture"] = *node.textureParameter;
    nodes[id]["inputs"] = EmitBindings(node.inputs);
    for (const auto& [name, value] : node.configuration)
      nodes[id]["configuration"][name] = EmitValue(value);
  }
  root["parameters"] = parameters;
  root["nodes"] = nodes;
  root["outputs"] = EmitBindings(material.graph.outputs);
  return YAML::Dump(root);
}

std::shared_ptr<MaterialInstance> ReadMaterialInstanceYaml(
    const std::filesystem::path& path, std::shared_ptr<const Material> parent)
{
  const auto root = Lighthouse::Assets::LoadYAML(path);
  return At(path.string(), [&]
  {
    Map(root, {"version", "id", "name", "material", "parameters"});
    Version(root);
    const auto id = Scalar(root["id"]), name = Scalar(root["name"]);
    const auto parentId = Scalar(root["material"]);
    if (!parent || parent->id != parentId)
      throw std::invalid_argument("Expected parent material '" + parentId + "'");
    auto instance = std::make_shared<MaterialInstance>(std::move(parent), ParameterValues{}, id, name);
    if (root["parameters"])
      ForFields(root["parameters"], [&](const std::string& parameter, const YAML::Node& value)
      { instance->Set(parameter, ReadValue(value)); });
    return instance;
  });
}

ShaderNode ReadShaderNodeYaml(const std::filesystem::path& path)
{
  const auto root = Lighthouse::Assets::LoadYAML(path);
  return At(path.string(), [&]
  {
    Map(root, {"version", "id", "name", "category", "description", "inputs", "outputs", "configuration", "implementation"});
    Version(root);
    const auto implementation = root["implementation"];
    Map(implementation, {"code"});
    ShaderNode node{.id = Scalar(root["id"]), .name = Scalar(root["name"]),
                    .category = Scalar(root["category"]), .code = Scalar(implementation["code"])};
    if (root["description"])
      node.description = Scalar(root["description"]);
    if (root["inputs"])
      node.inputs = ReadPins(root["inputs"], true);
    node.outputs = ReadPins(root["outputs"], false);
    if (root["configuration"])
      node.configuration = ReadPins(root["configuration"], true);
    return node;
  });
}
}
