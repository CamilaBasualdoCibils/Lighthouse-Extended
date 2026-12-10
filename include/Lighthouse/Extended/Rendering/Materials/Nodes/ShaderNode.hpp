#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialParameter.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

namespace Lighthouse::Extended::Materials
{
struct ShaderNode
{
  std::string id, name, category, description;
  Pins inputs, outputs, configuration;
  std::string code;
  std::vector<SlangSource> dependencies;
};
}
