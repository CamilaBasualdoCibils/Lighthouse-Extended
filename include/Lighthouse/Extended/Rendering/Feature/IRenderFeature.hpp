#pragma once

#include "Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp"
#include "Lighthouse/Extended/Rendering/RenderViewFamily.hpp"
#include "Scene/SceneProvider.hpp"
#include <cstdint>
#include <unordered_map>
namespace Lighthouse
{
struct RenderUpdateContext
{
  float deltaTime{};
  std::uint64_t frameId{};
};
struct RenderFeatureBuildContext
{
  RenderGraph& graph;
  IRenderDevice& device;
  const RenderViewFamily& family;
  std::shared_ptr<const RenderViewFamily> frame;
};
struct RenderFeatureResult
{
  std::unordered_map<std::uint32_t, std::vector<RenderOutputTarget>> outputs;
};
class IRenderFeature
{
public:
  explicit IRenderFeature(std::shared_ptr<SceneProvider> provider)
  {
    UpdateProvider(std::move(provider));
  }

  virtual ~IRenderFeature() = default;

  void UpdateProvider(std::shared_ptr<SceneProvider> provider)
  {
    if (!provider)
      throw std::invalid_argument("A render feature requires a scene provider");
    if (m_provider == provider)
      return;
    m_revision = GetConfigurationRevision() + 1;
    m_providerRevision = provider->GetRevision();
    m_provider = std::move(provider);
  }

  virtual void Update(RenderUpdateContext&) {}
  virtual std::uint64_t GetConfigurationRevision() const noexcept
  {
    return m_revision + (m_provider ? m_provider->GetRevision() - m_providerRevision : 0);
  }
  virtual RenderFeatureResult BuildGraph(RenderFeatureBuildContext&) = 0;

protected:
  SceneProvider& GetSceneProvider() const noexcept { return *m_provider; }

private:
  std::shared_ptr<SceneProvider> m_provider;
  std::uint64_t m_revision{}, m_providerRevision{};
};
} // namespace Lighthouse
