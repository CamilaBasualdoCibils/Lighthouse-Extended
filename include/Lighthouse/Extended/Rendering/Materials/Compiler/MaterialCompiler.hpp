#pragma once

#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialModule.hpp>

namespace Lighthouse::Extended::Materials
{
struct Material;
class MaterialSystem;

class MaterialCompiler
{
public:
  static MaterialModule Compile(const MaterialSystem& system,
                                const Material& material);
};
}
