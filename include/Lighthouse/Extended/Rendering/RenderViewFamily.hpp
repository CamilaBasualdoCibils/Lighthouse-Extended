#pragma once
#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <Lighthouse/Extended/Math/Types.hpp>
#include <cstdint>
#include <vector>

namespace Lighthouse
{
using RenderViewID = std::uint64_t;
struct RenderViewport
{
  std::uint32_t x{}, y{}, width{}, height{};
};
enum class RenderColorEncoding : std::uint8_t
{
  SceneLinear,
  SRGB,
  DisplayLinear,
  BT2020PQ
};
enum class RenderTargetKind : std::uint8_t
{
  Image,
  ImportedImage,
  AcquiredOutput,
  Window = AcquiredOutput
};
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

enum class RenderViewRole
{
  Camera,
  LeftEye,
  RightEye
};
enum class RenderViewGrouping
{
  Independent,
  Stereo
};
struct RenderViewData
{
  RenderViewID id{}; // Stable, nonzero identity for per-view temporal state.
  Mat4 view{1.0f};
  Mat4 projection{1.0f};
  Vec3 cameraPosition{};
  UVec2 resolution{1280, 720};
  RenderViewRole role{RenderViewRole::Camera};
  Mat4 ViewProjection() const
  {
    return projection * view;
  }
};
struct RenderViewFamily
{
  std::vector<RenderViewData> views;
  RenderViewGrouping grouping{RenderViewGrouping::Independent};
  bool active{true}; // False when a presentation source has no valid frame.
  void Validate() const;
};
} // namespace Lighthouse
