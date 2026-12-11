#pragma once

#include <Lighthouse/Extended/Rendering/PreparedCameraViews.hpp>
#include <map>

namespace Lighthouse
{
struct XRCameraComponent
{
  float nearPlane = 0.01f;
  float farPlane = 10000.0f;

  XRCameraComponent() = default;
  XRCameraComponent(const XRCameraComponent& other) : nearPlane(other.nearPlane), farPlane(other.farPlane) {}
  XRCameraComponent& operator=(const XRCameraComponent& other)
  {
    nearPlane = other.nearPlane;
    farPlane = other.farPlane;
    return *this;
  }
  const auto& EffectiveViews() const noexcept { return m_views; }

private:
  friend class Renderer;
  std::map<RenderViewID, std::weak_ptr<const PreparedCameraViews>> m_views;
};
}
