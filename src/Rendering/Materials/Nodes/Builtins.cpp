#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/EmbeddedResources.hpp>

namespace Lighthouse::Extended::Materials
{
void RegisterBuiltinNodes(MaterialSystem& system)
{
  system.Register(ShaderNode{.id = "lighthouse.texture.sample2d",
      .outputs = {{"Result", {ValueType::Float4}}}});
  system.Register(ShaderNode{.id = "lighthouse.texture.color",
      .inputs = {{"Factor", {ValueType::Float3}}, {"Sample", {ValueType::Float4}}},
      .outputs = {{"Result", {ValueType::Float3}}},
      .code = "Result = Factor * Sample.rgb;"});
  system.Register(ShaderNode{.id = "lighthouse.texture.channel",
      .inputs = {{"Channel", {ValueType::Float}}, {"Factor", {ValueType::Float}}, {"Sample", {ValueType::Float4}}},
      .outputs = {{"Result", {ValueType::Float}}},
      .code = "Result = Factor * Sample[int(clamp(Channel, 0.0, 3.0))];"});
  system.Register(ShaderNode{.id = "lighthouse.texture.normal",
      .inputs = {{"Scale", {ValueType::Float}}, {"Sample", {ValueType::Float4}}},
      .outputs = {{"Result", {ValueType::Float3}}},
      .code = "Result = (Sample.xyz * 2.0 - 1.0) * float3(Scale, Scale, 1.0);"});
  const Pin scalar{ValueType::Float};
  const Pin vector{ValueType::Float3};
  const Pin zeroVector{ValueType::Float3, Float3(0.0f)};
  system.Register(ShaderNode{.id = "lighthouse.constant.float", .name = "Float",
      .category = "Constants", .outputs = {{"Result", scalar}},
      .configuration = {{"Value", {ValueType::Float, 0.0f}}}, .code = "Result = Value;"});
  system.Register(ShaderNode{.id = "lighthouse.constant.float3", .name = "Float3",
      .category = "Constants", .outputs = {{"Result", vector}},
      .configuration = {{"Value", zeroVector}}, .code = "Result = Value;"});
  system.Register(ShaderNode{.id = "lighthouse.parameter.float3", .name = "Float3 Parameter",
      .category = "Parameters", .inputs = {{"Value", vector}},
      .outputs = {{"Result", vector}}, .code = "Result = Value;"});
  system.Register(ShaderNode{.id = "lighthouse.math.add.float3", .name = "Add Float3",
      .category = "Math", .inputs = {{"A", zeroVector}, {"B", zeroVector}},
      .outputs = {{"Result", vector}}, .code = "Result = AddMaterialValues(A, B);",
      .dependencies = {{"lighthouse_material_nodes", ExtendedEmbedded::ReadText("graph/Nodes/Builtins.slang")}}});
}
}
