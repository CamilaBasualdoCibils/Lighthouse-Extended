#pragma once

#include "ISceneView.hpp"
#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>
#include <Lighthouse/Extended/Resources/Material.hpp>
#include <cstdint>

namespace Lighthouse
{
using MeshPageID = std::uint64_t;
struct MeshPageStorage;

struct MeshPage
{
  struct Vertex
  {
    Vec3 position;
    Vec2 uv;
    Vec3 normal{0.0f};
    Vec4 textureUV{0.0f};
  };

  struct Draw
  {
    std::uint32_t firstIndex, indexCount;
    MaterialHandle material;
  };

  MeshPageID id{};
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
  bool m_wireframe;
};
} // namespace Lighthouse
