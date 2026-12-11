#pragma once

#include <Lighthouse/Engine/Rendering/RenderTypes.hpp>
#include <memory>
#include <vector>

namespace Lighthouse
{
struct ResolvedTexture
{
  ImageHandle image;
  ImageViewHandle imageView;
  SamplerHandle sampler;
  std::uint32_t imageIndex{};
  std::uint32_t samplerIndex{};
  UVec2 extent{};
  ImageFormat format{ImageFormat::Undefined};
  std::uint32_t mipLevels{};
};

struct ResolvedMeshVertex
{
  Vec3 position;
  Vec2 uv;
  Vec3 normal{0.0f};
  Vec4 textureUV{0.0f};
};

struct ResolvedMesh
{
  BufferHandle vertices;
  BufferHandle indices;
  BufferHandle wireIndices;
  std::uint32_t vertexCount{}, indexCount{}, wireIndexCount{};
};

struct GpuMaterialAllocation;
struct ResolvedMaterial
{
  BufferHandle buffer;
  std::uint64_t offset{}, size{};
  std::vector<ResolvedTexture> textures;
  // Keep this lease through retirement of every submission that uses the offset.
  std::shared_ptr<const GpuMaterialAllocation> allocation;
};
}
