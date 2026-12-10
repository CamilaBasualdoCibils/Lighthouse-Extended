#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialParameter.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>

#include <functional>

namespace Lighthouse::Extended::Materials
{
class MaterialConversionBuilder;
class MaterialBuilder;

struct ShadingModel
{
  std::string id, domain, shadingType, inputType, function;
  Pins inputs;
  // The compiler supplies the shading type import and defines inputType from inputs.
  // The implementation exports function(inputType) returning the shading type's resultType.
  SlangSource implementation;
  std::function<void(MaterialConversionBuilder&)> convertToUnlit;
  std::function<void(MaterialBuilder&)> buildDefaultMaterial;
};
}
