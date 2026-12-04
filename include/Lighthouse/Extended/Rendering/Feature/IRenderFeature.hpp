#pragma once

namespace Lighthouse
{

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