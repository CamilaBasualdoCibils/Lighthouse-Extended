#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialCompiler.hpp>

#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>

#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace Lighthouse::Extended::Materials
{
namespace
{
bool Identifier(std::string_view name)
{
  const auto letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
  const auto characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789";
  return !name.empty() && std::string_view(letters).find(name.front()) != std::string_view::npos &&
         name.find_first_not_of(characters) == std::string_view::npos;
}

void CheckIdentifier(std::string_view name)
{
  if (!Identifier(name))
    throw std::invalid_argument("Invalid Slang identifier '" + std::string(name) + "'");
}

std::string Literal(const Value& value, ValueType type)
{
  if (TypeOf(value) != type)
    throw std::invalid_argument("Expected " + std::string(SlangType(type)) + " literal");
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << std::setprecision(std::numeric_limits<float>::max_digits10) << std::showpoint;
  auto scalar = [&](float number)
  {
    if (!std::isfinite(number))
      throw std::invalid_argument("Material values must be finite");
    text << number << 'f';
  };
  std::visit([&](const auto& number)
  {
    if constexpr (std::is_same_v<std::decay_t<decltype(number)>, float>)
      scalar(number);
    else
    {
      text << SlangType(type) << '(';
      for (int component = 0; component < number.length(); ++component)
      {
        if (component)
          text << ", ";
        scalar(number[component]);
      }
      text << ')';
    }
  }, value);
  return text.str();
}

std::string GenerateGpuParameterLoader(const MaterialModule& module)
{
  std::string source = R"(
public interface IMaterialGpuResources
{
    uint4 ReadSlot(uint index);
    float4 SampleTexture(uint2 reference, float2 uv);
}

public float2 ReadMaterialTextureUV<T : IMaterialGpuResources>(
    T resources, uint firstSlot, uint textureSlot, float4 allUV)
{
    float4 row = asfloat(resources.ReadSlot(firstSlot + textureSlot + 1));
    float4 col = asfloat(resources.ReadSlot(firstSlot + textureSlot + 2));
    float2 uv = row.w > 0.5 ? allUV.zw : allUV.xy;
    return float2(dot(row.xy, uv) + row.z, dot(col.xy, uv) + col.z);
}

public MaterialParameters ReadGpuMaterialParameters<T : IMaterialGpuResources>(
    T resources, uint firstSlot, float4 allUV)
{
    MaterialParameters value;
)";
  constexpr std::string_view swizzles[] = {".x", ".xy", ".xyz", ""};
  std::size_t slot = 0;
  for (const auto& [name, parameter] : module.parameters)
    source += "    value." + name + " = asfloat(resources.ReadSlot(firstSlot + " + std::to_string(slot++) +
        "))" + std::string(swizzles[static_cast<std::size_t>(parameter.type)]) + ";\n";

  const auto layout = module.GetGpuLayout();
  std::size_t index = 0;
  for (const auto& [name, definition] : module.textureParameters)
  {
    const auto offset = std::to_string(layout.TextureSlot(index++));
    source += "    value.texture_" + name + " = resources.SampleTexture(resources.ReadSlot(firstSlot + " +
        offset + ").xy, ReadMaterialTextureUV(resources, firstSlot, " + offset + ", allUV));\n";
  }
  return source + "    return value;\n}\n";
}

struct GraphCompiler
{
  const MaterialSystem& system;
  const Material& material;
  MaterialModule& module;
  const std::string& contextType;
  enum class State { Visiting, Done };
  struct NodeCode { State state; std::string prefix; };
  std::map<std::string, NodeCode, std::less<>> seen;
  std::string helpers, evaluate;

  void AddDependency(const SlangSource& dependency)
  {
    CheckIdentifier(dependency.name);
    for (const auto& existing : module.dependencies)
    {
      if (existing.name != dependency.name)
        continue;
      if (existing.source != dependency.source)
        throw std::invalid_argument("Conflicting Slang dependency '" + dependency.name + "'");
      return;
    }
    module.dependencies.push_back(dependency);
  }

  std::string Expression(const Binding& binding, ValueType type)
  {
    if (const auto* value = std::get_if<Value>(&binding))
      return Literal(*value, type);
    if (const auto* parameter = std::get_if<ParameterReference>(&binding))
    {
      const auto definition = material.parameters.find(parameter->name);
      if (definition == material.parameters.end())
        throw std::invalid_argument("Unknown material parameter '" + parameter->name + "'");
      if (definition->second.type != type)
        throw std::invalid_argument("Incompatible material parameter '" + parameter->name + "'");
      return "parameters." + parameter->name;
    }
    const auto& reference = std::get<NodeOutput>(binding);
    const auto node = material.graph.Nodes().find(reference.node);
    if (node == material.graph.Nodes().end())
      throw std::invalid_argument("Unknown graph node '" + reference.node + "'");
    const auto& definition = system.GetNode(node->second.definition);
    const auto output = definition.outputs.find(reference.pin);
    if (output == definition.outputs.end() || output->second.type != type)
      throw std::invalid_argument("Unknown or incompatible output '" + reference.node + "." + reference.pin + "'");
    return Visit(node->first, node->second) + "_" + reference.pin;
  }

  std::string Input(const Bindings& bindings, const std::string& name, const Pin& pin)
  {
    try
    {
      const auto binding = bindings.find(name);
      if (binding != bindings.end())
        return Expression(binding->second, pin.type);
      if (pin.defaultValue)
        return Literal(*pin.defaultValue, pin.type);
      throw std::invalid_argument("Missing required binding");
    }
    catch (const std::exception& error)
    {
      throw std::invalid_argument(name + ": " + error.what());
    }
  }

  std::string Visit(const std::string& id, const GraphNode& node)
  {
    const auto [position, inserted] =
        seen.try_emplace(id, NodeCode{State::Visiting, "node" + std::to_string(seen.size())});
    auto& current = position->second;
    if (!inserted)
    {
      if (current.state == State::Visiting)
        throw std::invalid_argument("Dependency cycle through node '" + id + "'");
      return current.prefix;
    }

    try
    {
      const auto& definition = system.GetNode(node.definition);
      if (node.definition == "lighthouse.texture.sample2d")
      {
        if (!node.textureParameter || !material.textureParameters.contains(*node.textureParameter) ||
            !node.inputs.empty() || !node.configuration.empty())
          throw std::invalid_argument("Texture sample requires one declared texture parameter");
        evaluate += "    float4 " + current.prefix + "_Result = parameters.texture_" + *node.textureParameter + ";\n";
        current.state = State::Done;
        return current.prefix;
      }
      if (node.textureParameter)
        throw std::invalid_argument("Only a texture sample node accepts a texture parameter");
      if (definition.outputs.empty() || definition.code.empty())
        throw std::invalid_argument("Node definition needs Slang code and an output");
      for (const auto& [name, binding] : node.inputs)
        if (!definition.inputs.contains(name))
          throw std::invalid_argument("Unknown input '" + name + "'");
      for (const auto& [name, value] : node.configuration)
        if (!definition.configuration.contains(name))
          throw std::invalid_argument("Unknown configuration property '" + name + "'");
      for (const auto& dependency : definition.dependencies)
        AddDependency(dependency);

      std::vector<std::string> arguments{"context"}, declarations{contextType + " context"};
      auto argument = [&](std::string_view direction, const std::string& name,
                          const Pin& pin, std::string expression)
      {
        CheckIdentifier(name);
        if (name == "context")
          throw std::invalid_argument("The name context is reserved for the material domain");
        declarations.push_back(std::string(direction) + std::string(SlangType(pin.type)) + " " + name);
        arguments.push_back(std::move(expression));
      };
      for (const auto& [name, pin] : definition.inputs)
        argument("", name, pin, Input(node.inputs, name, pin));
      for (const auto& [name, pin] : definition.configuration)
      {
        const auto setting = node.configuration.find(name);
        const Value* value = setting == node.configuration.end()
            ? (pin.defaultValue ? &*pin.defaultValue : nullptr) : &setting->second;
        if (!value)
          throw std::invalid_argument("Missing configuration property '" + name + "'");
        argument("", name, pin, Literal(*value, pin.type));
      }
      for (const auto& [name, pin] : definition.outputs)
      {
        const auto variable = current.prefix + "_" + name;
        argument("out ", name, pin, variable);
        evaluate += "    " + std::string(SlangType(pin.type)) + " " + variable + ";\n";
      }
      helpers += "void " + current.prefix + "(" + Join(declarations) + ")\n{\n" + definition.code + "\n}\n";
      evaluate += "    " + current.prefix + "(" + Join(arguments) + ");\n";
      current.state = State::Done;
      return current.prefix;
    }
    catch (const std::exception& error)
    {
      throw std::invalid_argument("Node '" + id + "' [" + node.definition + "]: " + error.what());
    }
  }

  static std::string Join(const std::vector<std::string>& parts)
  {
    std::string result;
    for (const auto& part : parts)
    {
      if (!result.empty())
        result += ", ";
      result += part;
    }
    return result;
  }
};
}

MaterialModule MaterialCompiler::Compile(const MaterialSystem& system,
                                        const Material& material)
{
  try
  {
    if (material.id.empty())
      throw std::invalid_argument("Material ID cannot be empty");
    const auto& domain = system.GetDomain(material.domain);
    const auto& type = system.GetShadingType(material.shadingType);
    if (type.domain != domain.id)
      throw std::invalid_argument("Shading type '" + type.id + "' requires domain '" + type.domain + "'");

    if (material.shadingModel.empty())
      throw std::invalid_argument("A shading model is required");
    const auto& model = system.GetShadingModel(material.shadingModel);
    if (model.shadingType != type.id || model.domain != domain.id)
      throw std::invalid_argument("Shading model '" + model.id + "' requires shading type '" +
                                  model.shadingType + "' and domain '" + model.domain + "'");

    std::string moduleName = "material_";
    for (const unsigned char character : material.id)
    {
      constexpr std::string_view hex = "0123456789abcdef";
      moduleName += hex[character >> 4];
      moduleName += hex[character & 15];
    }
    MaterialModule result{.evaluation = {std::move(moduleName), {}},
                          .domain = domain.id, .shadingType = type.id, .shadingModel = model.id,
                          .parameters = material.parameters, .textureParameters = material.textureParameters};
    CheckIdentifier(domain.contextType);
    CheckIdentifier(type.resultType);
    CheckIdentifier(model.inputType);
    CheckIdentifier(model.function);
    GraphCompiler compiler{system, material, result, domain.contextType};
    compiler.AddDependency(domain.context);
    compiler.AddDependency(type.contract);

    for (const auto& [name, binding] : material.graph.outputs)
      if (!model.inputs.contains(name))
        throw std::invalid_argument("Unknown material output '" + name + "' for shading model '" + model.id + "'");

    // Generate the Slang fields from the same schema used to validate graph outputs.
    SlangSource modelModule{model.implementation.name, "import " + type.contract.name + ";\n" +
        "public struct " + model.inputType + "\n{\n"};
    for (const auto& [name, pin] : model.inputs)
    {
      CheckIdentifier(name);
      if (pin.defaultValue)
        Literal(*pin.defaultValue, pin.type);
      modelModule.source += "    public " + std::string(SlangType(pin.type)) + " " + name + ";\n";
    }
    modelModule.source += "};\n" + model.implementation.source;
    compiler.AddDependency(modelModule);
    for (const auto& [id, node] : material.graph.Nodes())
      compiler.Visit(id, node);

    std::string source;
    for (const auto& dependency : result.dependencies)
      source += "import " + dependency.name + ";\n";
    source += "public struct MaterialParameters\n{\n";
    for (const auto& [name, parameter] : material.parameters)
    {
      CheckIdentifier(name);
      Literal(parameter.defaultValue, parameter.type);
      source += "    public " + std::string(SlangType(parameter.type)) + " " + name + ";\n";
    }
    for (const auto& [name, texture] : material.textureParameters)
    {
      CheckIdentifier(name);
      if (material.parameters.contains(name) || material.parameters.contains("texture_" + name))
        throw std::invalid_argument("Conflicting parameter name for texture '" + name + "'");
      if (texture.fallback)
        Literal(*texture.fallback, ValueType::Float4);
      source += "    public float4 texture_" + name + ";\n";
    }
    source += "};\n" + GenerateGpuParameterLoader(result) + compiler.helpers;
    source += "public " + type.resultType + " EvaluateMaterial(" +
        domain.contextType + " context, MaterialParameters parameters)\n{\n" +
        compiler.evaluate + "    " + model.inputType + " inputs;\n";
    for (const auto& [name, pin] : model.inputs)
      source += "    inputs." + name + " = " + compiler.Input(material.graph.outputs, name, pin) + ";\n";
    result.evaluation.source = std::move(source) + "    return " + model.function + "(inputs);\n}\n";
    result.diagnostics = ValidateSlang(result.dependencies, result.evaluation);
    return result;
  }
  catch (const std::exception& error)
  {
    throw std::runtime_error("Material '" + material.id + "': " + error.what());
  }
}
}
