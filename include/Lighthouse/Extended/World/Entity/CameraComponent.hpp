#pragma once

#include "Component.hpp"
#include <Lighthouse/Engine/Assets/Assets.hpp>
#include <Lighthouse/Extended/Rendering/PreparedCameraViews.hpp>
#include <map>

namespace Lighthouse
{
class CameraComponent
{
public:
  CameraComponent() = default;
  explicit CameraComponent(CameraAsset asset)
      : projection(asset.projection), source(std::move(asset))
  {
  }
  CameraComponent(const CameraComponent& other)
      : projection(other.projection), source(other.source)
  {
  }
  CameraComponent& operator=(const CameraComponent& other)
  {
    projection = other.projection;
    source = other.source;
    return *this;
  }

  std::variant<CameraAsset::Perspective, CameraAsset::Orthographic> projection{
      CameraAsset::Perspective{
          .yfov = glm::radians(45.0f), .zfar = 100.0f, .znear = 0.1f}};
  std::optional<CameraAsset> source;

  LIGHTHOUSE_COMPONENT_INSPECTOR(CameraComponent, {
    int type =
        std::holds_alternative<CameraAsset::Orthographic>(component.projection)
            ? 1
            : 0;
    if (ImGui::Combo("Projection", &type, "Perspective\0Orthographic\0"))
    {
      if (type == 0)
        component.projection = CameraAsset::Perspective{
            .yfov = glm::radians(45.0f), .zfar = 100.0f, .znear = .1f};
      else
        component.projection = CameraAsset::Orthographic{
            .xmag = 1, .ymag = 1, .zfar = 100.0f, .znear = .1f};
    }
    std::visit(
        [](auto& settings)
        {
          if constexpr (std::is_same_v<std::decay_t<decltype(settings)>,
                                       CameraAsset::Perspective>)
          {
            float fov = glm::degrees(settings.yfov);
            if (ImGui::DragFloat("Vertical FOV", &fov, .1f, 1, 179))
              settings.yfov = glm::radians(fov);
            bool infinite = !settings.zfar.has_value();
            if (ImGui::Checkbox("Infinite far plane", &infinite))
              settings.zfar =
                  infinite
                      ? std::nullopt
                      : std::optional(std::max(100.0f, settings.znear + 1.0f));
            if (settings.zfar)
              ImGui::DragFloat("Far plane", &*settings.zfar, 1,
                               settings.znear + .001f, 100000);
            ImGui::DragFloat("Near plane", &settings.znear, .01f, .001f,
                             settings.zfar.value_or(100000) - .001f);
          }
          else
          {
            ImGui::DragFloat("Orthographic half-width", &settings.xmag, .1f,
                             .001f, 100000);
            ImGui::DragFloat("Orthographic half-height", &settings.ymag, .1f,
                             .001f, 100000);
            ImGui::DragFloat("Far plane", &settings.zfar, 1,
                             settings.znear + .001f, 100000);
            ImGui::DragFloat("Near plane", &settings.znear, .01f, 0,
                             settings.zfar - .001f);
          }
        },
        component.projection);
    return false;
  })

  const auto& EffectiveViews() const noexcept
  {
    return m_views;
  }

private:
  friend class Renderer;
  std::map<RenderViewID, std::weak_ptr<const PreparedCameraViews>> m_views;
};
} // namespace Lighthouse
