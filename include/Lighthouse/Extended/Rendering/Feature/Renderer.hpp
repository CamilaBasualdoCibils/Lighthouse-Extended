#pragma once

#include "Lighthouse/Engine/Rendering/RenderTechnique.hpp"
#include "Lighthouse/Extended/Rendering/Feature/IRenderFeature.hpp"
#include "Lighthouse/Extended/Rendering/Feature/RenderViewFamily.hpp"
namespace Lighthouse
{

struct RenderViewport
{
  std::uint32_t x{}, y{}, width{}, height{};
};
enum class RenderColorEncoding
{
  SceneLinear,
  SRGB,
  DisplayLinear,
  BT2020PQ
};
struct RenderOutputTarget
{
  RenderViewID view{};
  RenderGraphResource image{kInvalidGraphResource};
  std::uint32_t arrayLayer{}, mipLevel{};
  RenderViewport viewport;
  ImageFormat format{ImageFormat::RGBA8};
  RenderColorEncoding encoding{RenderColorEncoding::SRGB};
};

struct RenderFeatureResult
{
  std::vector<RenderOutputTarget> colors;
  std::unordered_map<std::string, RenderOutputTarget> outputs;
};
class RenderFeatureView
{
public:
  using ViewSource = std::function<RenderViewFamily()>;
  explicit RenderFeatureView();
  template <class T, class... Args>
    requires std::derived_from<T, IRenderFeature>
  T& SetRenderFeature(Args&&... args)
  {
    auto feature = std::make_shared<T>(std::forward<Args>(args)...);
    auto& result = *feature;
    m_feature = std::move(feature);
    Invalidate();
    return result;
  }
  void SetViewFamily(RenderViewFamily family);
  void SetViewFamily(ViewSource source);
  void Invalidate() noexcept
  {
    ++m_revision;
    m_result = {};
  }
  bool NeedsRebuild() const noexcept;

private:
  friend class Renderer;
  std::shared_ptr<IRenderFeature> m_feature;
  std::uint64_t m_revision{1}, m_compiledRevision{},
      m_compiledFeatureRevision{};
  RenderFeatureResult m_result;
};

class Renderer final : public IRenderTechnique
{
public:
  Renderer() = default;
  ~Renderer() override = default;

  void BuildGraph(TechniqueBuildContext& context) override {}
  RenderFeatureView& CreateView();
  bool RemoveView(RenderFeatureView& view);
};
} // namespace Lighthouse