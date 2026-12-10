#pragma once

#include <Lighthouse/Extended/Resources/SceneLoadOptions.hpp>

#include <functional>

namespace Lighthouse::SceneMaterialImport
{
using GLTFTextureResolver = std::function<TextureHandle(std::uint32_t, TextureColorSpace)>;
std::vector<ImportedMaterialDescription> DescribeGLTFMaterials(
    const std::filesystem::path& path, const GLTFAsset& asset,
    const GLTFTextureResolver& resolveTexture);

MaterialHandle ImportDefault(const ImportedMaterialDescription& description);
MaterialHandle UnassignedMaterial(bool useDefaultImporter);
} // namespace Lighthouse::SceneMaterialImport
