#pragma once

#include "ISceneView.hpp"
#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>
#include <Lighthouse/Extended/Resources/Material.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResolvedResources.hpp>
#include <cstdint>
#include <future>

namespace Lighthouse
{
using MeshPageID = std::uint64_t;
struct MeshPageStorage;
class ResourceResolver;

struct MeshPage
{
  using Vertex = ResolvedMeshVertex;

  struct Draw
  {
    std::uint32_t firstIndex, indexCount;
    MaterialHandle material;
    std::shared_future<ResolvedMesh> geometry, wireGeometry;

    static const ResolvedMesh* TryGet(const std::shared_future<ResolvedMesh>& future)
    {
      if (!future.valid() || future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return nullptr;
      try { return &future.get(); }
      catch (const std::exception&) { return nullptr; }
    }
  };

  MeshPageID id{};
  RenderGraphResource geometryUploads{kInvalidGraphResource};
  RenderGraphResource vertices{kInvalidGraphResource};
  RenderGraphResource indices{kInvalidGraphResource};
  RenderGraphResource wireIndices{kInvalidGraphResource};
  RenderGraphResource meshes{kInvalidGraphResource};
  RenderGraphResource instances{kInvalidGraphResource};
  RenderGraphResource transforms{kInvalidGraphResource};
  std::uint32_t meshCount{}, instanceCount{};
  std::uint64_t geometryRevision{}, instanceRevision{};

  std::span<const Draw> draws;
  std::shared_ptr<const MeshPageStorage> storage;
};

class IMeshView : public ISceneView
{
public:
  virtual std::span<const MeshPage> BuildGraph(RenderGraph& graph) = 0;
};

class SceneMeshView final : public IMeshView
{
public:
  explicit SceneMeshView(bool wireframe = false) : m_wireframe(wireframe) {}
  void SetScene(IRenderDevice& device, const Scene& scene) override;
  std::span<const MeshPage> BuildGraph(RenderGraph& graph) override;

private:
  MeshPage m_page;
  std::shared_ptr<ResourceResolver> m_resolver;
  bool m_wireframe;
};
} // namespace Lighthouse
