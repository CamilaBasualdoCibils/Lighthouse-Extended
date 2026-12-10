#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialParameter.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

namespace Lighthouse::Extended::Materials
{
struct MaterialModule
{
  SlangSource evaluation;
  std::string domain, shadingType, shadingModel;
  ParameterDefinitions parameters;
  TextureParameterDefinitions textureParameters;
  std::vector<SlangSource> dependencies;
  std::string diagnostics;
};
}
