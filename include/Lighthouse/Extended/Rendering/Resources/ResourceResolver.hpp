#pragma once

#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResolvedResources.hpp>
#include <Lighthouse/Extended/Resources/Material.hpp>
#include <Lighthouse/Extended/Resources/Model.hpp>

#include <future>

namespace Lighthouse
{
class BindlessResourceTable;

class ResourceResolver : public std::enable_shared_from_this<ResourceResolver>
{
public:
  struct Statistics
  {
    std::uint64_t cacheHits{}, cacheMisses{}, textureUploads{}, pending{}, failures{};
    std::uint64_t materialUploads{}, materialStorageBytes{}, meshUploads{};
    RenderBindlessTableDesc bindlessUsage, bindlessCapacity;
  };

  // Keep the device alive for the lifetime of the resolver and any graph
  // using it. Resolved handles borrow the resolver's resident allocations.
  static std::shared_ptr<ResourceResolver> Acquire(IRenderDevice&);
  ~ResourceResolver();

  std::shared_future<ResolvedTexture> Resolve(TextureHandle, bool srgb = false);
  std::shared_future<ResolvedMesh> Resolve(ModelHandle, bool wireframe = false);
  // Material edits must be serialized with resolving and recording graph work,
  // as with other reads of the mutable material instance.
  std::shared_future<ResolvedMaterial> Resolve(const MaterialHandle&);
  RenderGraphResource BuildUploadGraph(RenderGraph&);
  BindlessResourceTable& GetTable() const;
  Statistics GetStatistics() const;

private:
  static Mesh3D DecodeModel(const ModelHandle&, std::uint32_t texCoord);
  static std::vector<Vec2> DecodeTexcoords(const GLTFAsset&, const PrimitiveAsset&, std::uint32_t channel,
                                          std::size_t count);
  explicit ResourceResolver(IRenderDevice&);
  void RecordUploads(RenderGraphExecutePassContext&);
  void RecordMaterialUploads(RenderGraphExecutePassContext&);
  void RecordMeshUploads(RenderGraphExecutePassContext&);
  struct State;
  std::unique_ptr<State> m_state;
};
}
