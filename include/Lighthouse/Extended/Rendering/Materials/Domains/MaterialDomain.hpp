#pragma once

#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

namespace Lighthouse::Extended::Materials
{
struct MaterialDomain
{
  std::string id, contextType;
  std::vector<std::string> stages;
  SlangSource context;
};
}
