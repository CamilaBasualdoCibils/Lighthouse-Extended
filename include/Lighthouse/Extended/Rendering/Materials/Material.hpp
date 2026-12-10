#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Graph/MaterialGraph.hpp>

namespace Lighthouse::Extended::Materials
{
struct Material
{
  std::string id, name, domain, shadingType, shadingModel;
  ParameterDefinitions parameters;
  MaterialGraph graph;
  TextureParameterDefinitions textureParameters;
};
}
