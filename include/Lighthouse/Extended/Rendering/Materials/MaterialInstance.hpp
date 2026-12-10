#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Material.hpp>

#include <memory>

namespace Lighthouse::Extended::Materials
{
class MaterialInstance
{
public:
  explicit MaterialInstance(std::shared_ptr<const Material> material,
                            ParameterValues overrides = {},
                            std::string id = {}, std::string name = {},
                            std::shared_ptr<const MaterialInstance> parameterSource = {});

  const auto& GetMaterial() const { return material_; }
  const auto& GetId() const { return id_; }
  const auto& GetName() const { return name_; }
  const Value& Get(std::string_view name) const;
  void Set(std::string name, Value value);
  void Reset(std::string_view name);

private:
  std::shared_ptr<const Material> material_;
  ParameterValues overrides_;
  std::shared_ptr<const MaterialInstance> parameterSource_;
  std::string id_, name_;
};
}
