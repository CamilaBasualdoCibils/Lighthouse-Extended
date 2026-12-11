#pragma once

#include "ISceneProvider.hpp"
#include <Lighthouse/Extended/Rendering/PreparedCameraViews.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialSystem.hpp>
#include <Lighthouse/Extended/Resources/Model.hpp>

#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>
#include <Lighthouse/Extended/Resources/Material.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResolvedResources.hpp>
#include <cstdint>
#include <future>

namespace Lighthouse
{
struct MeshPageStorage;

struct MeshPage
{
  using Vertex = ResolvedMeshVertex;

  struct Draw
  {
    MaterialHandle material, unlitMaterial;
    std::exception_ptr unlitPreparationError;
    std::shared_ptr<std::shared_future<ResolvedMaterial>> preparedUnlitMaterial;
    std::shared_ptr<std::shared_future<ResolvedMaterial>> preparedMaterial;
    std::shared_future<ResolvedMesh> geometry;

    static const ResolvedMesh* TryGet(const std::shared_future<ResolvedMesh>& future)
    {
      if (!future.valid() || future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return nullptr;
      try { return &future.get(); }
      catch (const std::exception&) { return nullptr; }
    }
  };

  RenderGraphResource instances{kInvalidGraphResource};
  RenderGraphResource transforms{kInvalidGraphResource};

  std::span<const Draw> draws;
  std::shared_ptr<const MeshPageStorage> storage;
};

struct LightStorage;

struct LightPage
{
  // One light occupies four float4 registers in the uniform buffer.
  struct Light
  {
    Vec4 positionAndRange;
    Vec4 directionAndType;
    Vec4 radiance;
    Vec4 cone;
  };
  static constexpr std::uint32_t MaxLights = 2048;

  RenderGraphResource buffer{kInvalidGraphResource};
  std::uint32_t count{};
  std::shared_ptr<LightStorage> storage;
};

class BindlessResourceTable;

class BasicSceneProvider : public ISceneProvider, public std::enable_shared_from_this<BasicSceneProvider>
{
public:
  explicit BasicSceneProvider(Scene scene,
      std::shared_ptr<const Extended::Materials::MaterialSystem> materials = {});
  const Extended::Materials::MaterialSystem& Materials() const noexcept { return *m_materials; }
  const Scene& GetScene() const noexcept override { return m_scene; }
  void BuildGraph(TechniqueBuildContext&) override;
  void PrepareFrame() override;
  const std::vector<MeshPage>& Meshes() const noexcept { return m_pages; }
  const LightPage& Lights() const noexcept { return m_lights; }
  RenderGraphResource Uploads() const noexcept { return m_uploads; }

  struct Statistics
  {
    std::uint64_t cacheHits{}, cacheMisses{}, textureUploads{}, pending{}, failures{};
    std::uint64_t materialUploads{}, materialStorageBytes{}, meshUploads{};
    RenderBindlessTableDesc bindlessUsage, bindlessCapacity;
  };

  ~BasicSceneProvider() override;

  std::shared_future<ResolvedTexture> Resolve(TextureHandle, bool srgb = false);
  std::shared_future<ResolvedMesh> Resolve(ModelHandle);
  // Material edits must be serialized with resolving and recording graph work,
  // as with other reads of the mutable material instance.
  std::shared_future<ResolvedMaterial> Resolve(const MaterialHandle&);
  BindlessResourceTable& GetTable() const;
  Statistics GetStatistics() const;

protected:
  const auto& ActiveCameraViews() const noexcept { return m_cameras; }

private:
  void DiscoverCameras();
  RenderGraphResource BuildUploadGraph(RenderGraph&);
  static Mesh3D DecodeModel(const ModelHandle&, std::uint32_t texCoord);
  static std::vector<Vec2> DecodeTexcoords(const GLTFAsset&, const PrimitiveAsset&, std::uint32_t channel,
                                          std::size_t count);
  void PrepareMeshes(IRenderDevice&);
  void PrepareLights(IRenderDevice&, RenderGraph&);
  MaterialHandle LegacyMaterial(const Extended::Materials::MaterialSystem&, const MaterialHandle&);
  std::map<std::uint64_t, std::pair<std::uint64_t, MaterialHandle>> m_legacy;
  std::shared_ptr<const Extended::Materials::MaterialSystem> m_materials;
  Scene m_scene;
  std::vector<std::shared_ptr<const PreparedCameraViews>> m_cameras;
  std::vector<MeshPage> m_pages;
  LightPage m_lights;
  RenderGraphResource m_uploads{kInvalidGraphResource};
  void RecordUploads(RenderGraphExecutePassContext&);
  void RecordMaterialUploads(RenderGraphExecutePassContext&);
  void RecordMeshUploads(RenderGraphExecutePassContext&);
  struct State;
  std::unique_ptr<State> m_state;
};
}
