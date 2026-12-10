#pragma once

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace Lighthouse::Extended::Materials
{
using Float2 = glm::vec2;
using Float3 = glm::vec3;
using Float4 = glm::vec4;

enum class ValueType { Float, Float2, Float3, Float4 };
using Value = std::variant<float, Float2, Float3, Float4>;
using ParameterValues = std::map<std::string, Value, std::less<>>;

inline ValueType TypeOf(const Value& value)
{
  return static_cast<ValueType>(value.index());
}

inline std::string_view SlangType(ValueType type)
{
  switch (type)
  {
  case ValueType::Float: return "float";
  case ValueType::Float2: return "float2";
  case ValueType::Float3: return "float3";
  case ValueType::Float4: return "float4";
  }
  return {};
}

struct MaterialParameter
{
  ValueType type;
  Value defaultValue;
};

struct TextureParameter
{
  std::optional<Float4> fallback;
};

using TextureParameterDefinitions = std::map<std::string, TextureParameter, std::less<>>;

struct Pin
{
  ValueType type;
  std::optional<Value> defaultValue;
  std::string semantic;
};

using Pins = std::map<std::string, Pin, std::less<>>;
using ParameterDefinitions = std::map<std::string, MaterialParameter, std::less<>>;
}
