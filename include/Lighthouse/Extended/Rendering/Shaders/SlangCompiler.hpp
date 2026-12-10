#pragma once

#include <Lighthouse/Engine/Assets/Shader.hpp>

#include <span>

namespace Lighthouse::Extended
{
struct SlangSource
{
  std::string name;
  std::string source;
};

// Dependencies must precede their importers.
std::string ValidateSlang(std::span<const SlangSource> dependencies,
                          const SlangSource& source);
Lighthouse::Shader CompileSlang(const SlangSource& source,
                               Lighthouse::ShaderStage stage,
                               std::string_view entryPoint = "main",
                               std::span<const SlangSource> dependencies = {});
}
