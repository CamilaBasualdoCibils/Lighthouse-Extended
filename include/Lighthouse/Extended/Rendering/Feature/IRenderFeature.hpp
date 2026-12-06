#pragma once

#include <cstdint>
namespace Lighthouse
{
struct RenderUpdateContext
{
  //ResourceRequests& resources; // Existing stub API; unchanged by this infrastructure.
  float deltaTime{};
  std::uint64_t frameId{};
};
struct RenderFeatureResult
{
  std::unordered_map<std::string, RenderOutputTarget> color;
  RenderOutputTargets color;
};
struct RenderViewport
{
  std::uint32_t x{}, y{}, width{}, height{};
};
enum class RenderColorEncoding { SceneLinear, SRGB, DisplayLinear, BT2020PQ };
enum class RenderTargetKind { Image, ImportedImage, AcquiredOutput, Window = AcquiredOutput };
struct RenderOutputTarget
{
  RenderViewID view{};
  RenderGraphResource image{kInvalidGraphResource};
  std::uint32_t arrayLayer{}, mipLevel{};
  RenderViewport viewport;
  ImageFormat format{ImageFormat::RGBA8};
  RenderColorEncoding encoding{RenderColorEncoding::SRGB};
  RenderTargetKind kind{RenderTargetKind::Image};
};
class IRenderFeature
{
public:
  virtual ~IRenderFeature() = default;
  virtual void Update(RenderUpdateContext&) {}
  virtual std::uint64_t GetConfigurationRevision() const noexcept
  {
    return 0;
  }
  virtual RenderFeatureResult BuildGraph(RenderFeatureContext&) = 0;
};
} // namespace Lighthouse