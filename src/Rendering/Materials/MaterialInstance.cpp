#include <Lighthouse/Extended/Rendering/Materials/MaterialInstance.hpp>

#include <stdexcept>

namespace Lighthouse::Extended::Materials
{
MaterialInstance::MaterialInstance(std::shared_ptr<const Material> material,
                                   ParameterValues overrides,
                                   std::string id, std::string name)
    : material_(std::move(material)), id_(std::move(id)), name_(std::move(name))
{
  if (!material_)
    throw std::invalid_argument("Material instance requires a parent material");
  for (auto& [parameter, value] : overrides)
    Set(parameter, std::move(value));
}

const Value& MaterialInstance::Get(std::string_view name) const
{
  const auto definition = material_->parameters.find(name);
  if (definition == material_->parameters.end())
    throw std::invalid_argument("Unknown material parameter '" + std::string(name) + "'");
  const auto value = overrides_.find(name);
  return value == overrides_.end() ? definition->second.defaultValue : value->second;
}

void MaterialInstance::Set(std::string name, Value value)
{
  const auto definition = material_->parameters.find(name);
  if (definition == material_->parameters.end())
    throw std::invalid_argument("Unknown material parameter override '" + name + "'");
  if (definition->second.type != TypeOf(value))
    throw std::invalid_argument("Wrong type for material parameter override '" + name + "'");
  overrides_.insert_or_assign(std::move(name), std::move(value));
}

void MaterialInstance::Reset(std::string_view name)
{
  if (const auto value = overrides_.find(name); value != overrides_.end())
    overrides_.erase(value);
}
}
