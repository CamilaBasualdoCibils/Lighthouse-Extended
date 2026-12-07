#pragma once

#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>
#include <cstdint>

namespace Lighthouse
{
class Scene;
using MeshPageID = std::uint64_t;
struct MeshPageStorage;

struct MeshPage
{
  struct Vertex
  {
    Vec3 position;
    Vec2 uv;
  };

  struct Albedo
  {
    RenderGraphResource image;
    SamplerHandle sampler;
  };

  struct Draw
  {
    std::uint32_t firstIndex, indexCount;
    std::size_t albedo;
  };

  MeshPageID id{};
  RenderGraphResource vertices{kInvalidGraphResource};
  RenderGraphResource indices{kInvalidGraphResource};
  RenderGraphResource wireIndices{kInvalidGraphResource};
  RenderGraphResource meshes{kInvalidGraphResource};
  RenderGraphResource instances{kInvalidGraphResource};
  RenderGraphResource transforms{kInvalidGraphResource};
  RenderGraphResource materials{kInvalidGraphResource};
  std::uint32_t meshCount{}, instanceCount{};
  std::uint64_t geometryRevision{}, instanceRevision{}, materialRevision{};

  std::span<const Draw> draws;
  std::vector<Albedo> albedos;
  std::shared_ptr<const MeshPageStorage> storage;
};

class IMeshView
{
public:
  virtual ~IMeshView() = default;
  virtual void SetScene(IRenderDevice& device, const Scene& scene) = 0;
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
  bool m_wireframe;
};
} // namespace Lighthouse
