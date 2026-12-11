#include <Lighthouse/Extended/World/Systems/XRSystem.hpp>
#include <Lighthouse/Extended/Core/ApplicationExtended.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XRControllerComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XROriginComponent.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <cmath>

namespace Lighthouse
{
void XRSystem::Initialize(IApplicationExtended& application)
{
  m_composer = application.GetRenderer().m_composer;
}

void XRSystem::AddScene(Scene scene)
{
  if (std::ranges::none_of(m_scenes, [&](const auto& tracked) {
        return &tracked.scene.Registry() == &scene.Registry();
      }))
    m_scenes.push_back({std::move(scene), {}});
}

bool XRSystem::RemoveScene(const Scene& scene)
{
  return std::erase_if(m_scenes, [&](const auto& tracked) {
    return &tracked.scene.Registry() == &scene.Registry();
  }) != 0;
}

void XRSystem::BeginFrame()
{
  FinishFrame();
  for (auto& tracked : m_scenes)
  {
    auto& registry = tracked.scene.Registry();
    const auto origins = registry.view<XROriginComponent>();
    for (const auto entity : origins)
    {
      const auto handle = origins.get<XROriginComponent>(entity).xrView;
      auto* view = m_composer->GetView<XRView>(handle);
      if (!view || std::ranges::find(m_openViews, handle) != m_openViews.end())
        continue;
      if (m_openViews.empty())
        m_composer->GetRenderGraph().Drain();
      m_openViews.push_back(handle);
      view->Begin(m_composer);
    }
  }
}

void XRSystem::Update(float)
{
  for (auto& tracked : m_scenes)
  {
    auto& registry = tracked.scene.Registry();
    std::set<EntityID> invalid;
    const auto update = [&](EntityID entity, XRControl control, std::uint32_t hand)
    {
      auto* transform = registry.try_get<Transform>(entity);
      const auto parent = transform ? transform->GetParent().value_or(entt::null) : entt::null;
      const auto* origin = registry.valid(parent) ? registry.try_get<XROriginComponent>(parent) : nullptr;
      if (!origin || !registry.all_of<Transform>(parent) || registry.all_of<XROriginComponent>(entity))
      {
        if (invalid.insert(entity).second && !tracked.invalidEntities.contains(entity))
          spdlog::warn("XR tracked entity {} requires a Transform and a direct XR origin parent",
                       entt::to_integral(entity));
        return;
      }
      const auto* view = m_composer->GetView<XRView>(origin->xrView);
      if (!view || !view->IsRunning())
        return;
      const auto pose = view->TrackingPose(control, hand);
      if (!pose || !pose->positionValid || !pose->orientationValid ||
          pose->space != view->ReferenceSpace() || pose->timestamp != view->PredictedDisplayTime())
        return;
      const auto length = glm::length(pose->orientation);
      if (!(length > 0) || !std::isfinite(length) ||
          !std::isfinite(pose->position.x) || !std::isfinite(pose->position.y) || !std::isfinite(pose->position.z))
        return;
      transform->SetPos(pose->position);
      transform->SetRot(pose->orientation / length);
    };
    for (const auto entity : registry.view<XRCameraComponent>())
      update(entity, XRControl::HeadPose, 0);
    const auto controllers = registry.view<XRControllerComponent>();
    for (const auto entity : controllers)
    {
      const auto& controller = controllers.get<XRControllerComponent>(entity);
      update(entity, controller.poseType == XRPoseType::Grip ? XRControl::GripPose : XRControl::AimPose,
             controller.hand == XRHand::Left ? 0 : 1);
    }
    tracked.invalidEntities = std::move(invalid);
  }
}

void XRSystem::FinishFrame() noexcept
{
  for (const auto handle : m_openViews)
    if (auto* view = m_composer->GetView<XRView>(handle))
      view->Abort(m_composer);
  m_openViews.clear();
}

void XRSystem::Shutdown() noexcept
{
  FinishFrame();
  m_scenes.clear();
  m_composer = nullptr;
}
}
