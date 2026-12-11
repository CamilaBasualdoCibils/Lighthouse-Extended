#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialParameter.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>
#include <cstddef>

namespace Lighthouse::Extended::Materials
{
// Slots are shared by GPU packing and generated shader loads. Numeric values
// occupy one float4. Textures use uint4 references followed by two UV rows.
struct MaterialGpuLayout
{
  static constexpr std::size_t slotBytes = 16;
  static constexpr std::size_t textureSlots = 3;

  std::size_t numericParameters{}, textureParameters{};
  std::size_t TextureSlot(std::size_t index) const { return numericParameters + textureSlots * index; }
  std::size_t GetSize() const
  {
    const auto slots = TextureSlot(textureParameters);
    return (slots ? slots : 1) * slotBytes;
  }
};

struct MaterialModule
{
  SlangSource evaluation;
  std::string domain, shadingType, shadingModel;
  ParameterDefinitions parameters;
  TextureParameterDefinitions textureParameters;
  std::vector<SlangSource> dependencies;
  std::string diagnostics;
  MaterialGpuLayout GetGpuLayout() const { return {parameters.size(), textureParameters.size()}; }
};
}
