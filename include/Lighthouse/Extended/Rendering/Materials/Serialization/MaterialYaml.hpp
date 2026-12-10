#pragma once

#include <Lighthouse/Extended/Rendering/Materials/MaterialInstance.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Nodes/ShaderNode.hpp>

#include <filesystem>
#include <yaml-cpp/node/node.h>

namespace Lighthouse::Extended::Materials
{
Material ParseMaterialYaml(const YAML::Node& root);
Material ReadMaterialYaml(const std::filesystem::path& path);
std::string WriteMaterialYaml(const Material& material);
std::shared_ptr<MaterialInstance> ReadMaterialInstanceYaml(
    const std::filesystem::path& path, std::shared_ptr<const Material> parent);
ShaderNode ReadShaderNodeYaml(const std::filesystem::path& path);
}
