#pragma once

#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

namespace Lighthouse::Extended::Materials
{
struct ShadingType
{
  std::string id, domain, resultType;
  SlangSource contract;
};
}
