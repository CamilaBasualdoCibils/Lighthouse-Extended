#pragma once

#include <Lighthouse/Extended/Resources/SceneLoadOptions.hpp>

#include <span>

namespace Lighthouse::SceneMaterialImport
{
std::vector<ImportedMaterialDescription> DescribeGLTFMaterials(
    const std::filesystem::path& path, const GLTFAsset& asset,
    std::span<const TextureHandle> textures);

MaterialHandle ImportDefault(const ImportedMaterialDescription& description);
MaterialHandle UnassignedMaterial();
} // namespace Lighthouse::SceneMaterialImport
