#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/XROriginComponent.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <atomic>

namespace Lighthouse
{
void RenderFeatureView::Invalidate() noexcept
{
  m_dirty = true;
  m_result = {};
}

bool RenderFeatureView::NeedsRebuild() const noexcept { return m_dirty; }

void RenderFeatureView::BuildGraph(TechniqueBuildContext& context,
                                 const std::shared_ptr<ISceneProvider>& provider)
{
  m_result = {};
  if (m_feature && m_frame)
  {
    RenderFeatureBuildContext args{context.graph, context.device, provider, m_frame};
    m_result = m_feature->BuildGraph(args);
  }
  m_dirty = false;
}

bool Renderer::Owns(const RenderFeatureView& view) const noexcept
{
  return std::ranges::any_of(m_views, [&](const auto& entry) { return entry.get() == &view; });
}

void Renderer::SetSceneProvider(std::shared_ptr<ISceneProvider> provider)
{
  if (provider == m_provider)
    return;
  for (const auto& view : m_views)
    UnbindCamera(*view);
  m_provider = std::move(provider);
}

void Renderer::BindCamera(Entity camera, RenderFeatureView& view)
{
  if (!Owns(view))
    throw std::invalid_argument("Render feature view belongs to a different renderer");
  if (!m_provider || !m_provider->GetScene().Contains(camera) ||
      camera.Has<CameraComponent>() == camera.Has<XRCameraComponent>())
    throw std::invalid_argument("Expected a scene entity with exactly one camera component");
  const auto* graph = GetView<GraphView>(view.m_output);
  if (camera.Has<XRCameraComponent>() != (GetView<XRView>(view.m_output) != nullptr ||
                                          (graph && bool(graph->XRSource()))))
    throw std::invalid_argument("Camera projection type is incompatible with the output view");
  if (view.m_bindingId && view.m_camera.ID() == camera.ID())
    return;
  UnbindCamera(view);
  static std::atomic<RenderViewID> nextBinding{1};
  view.m_camera = std::move(camera);
  view.m_bindingId = nextBinding.fetch_add(1, std::memory_order_relaxed);
  view.Invalidate();
}

void Renderer::UnbindCamera(RenderFeatureView& view)
{
  if (!Owns(view))
    throw std::invalid_argument("Render feature view belongs to a different renderer");
  if (view.m_camera.Has<CameraComponent>())
    view.m_camera.Get<CameraComponent>().m_views.erase(view.m_bindingId);
  if (view.m_camera.Has<XRCameraComponent>())
    view.m_camera.Get<XRCameraComponent>().m_views.erase(view.m_bindingId);
  view.m_camera = {};
  view.m_bindingId = 0;
  if (view.m_frame)
    view.m_frame->active = false;
  view.Invalidate();
}

void Renderer::RefreshCameras(bool building)
{
  for (const auto& owned : m_views)
  {
    auto& route = *owned;
    if (!route.m_bindingId)
      continue;
    auto& entity = route.m_camera;
    const bool regular = entity.Has<CameraComponent>();
    const bool tracked = entity.Has<XRCameraComponent>();
    if (regular == tracked)
    {
      UnbindCamera(route);
      continue;
    }
    auto& frame = route.m_frame;
    if (building)
    {
      frame = std::make_shared<PreparedCameraViews>();
      route.m_compiledXRSource = {};
    }
    if (!frame)
      continue;
    frame->active = false;

    const auto& registry = m_provider->GetScene().Registry();
    auto transformEntity = entity.ID();
    const XRView* xr = nullptr;
    if (tracked)
    {
      const auto* transform = registry.try_get<Transform>(entity.ID());
      transformEntity = transform ? transform->GetParent().value_or(entt::null) : entt::null;
      const auto* origin = registry.valid(transformEntity)
          ? registry.try_get<XROriginComponent>(transformEntity) : nullptr;
      if (origin && registry.all_of<Transform>(transformEntity) && !registry.all_of<XROriginComponent>(entity.ID()))
      {
        const auto* graph = GetView<GraphView>(route.m_output);
        const auto expected = graph ? graph->XRSource() : route.m_output;
        if (origin->xrView && origin->xrView != expected)
          throw std::invalid_argument("XR output must match the camera origin's XR view");
        xr = GetView<XRView>(origin->xrView);
        if (xr && building)
          route.m_compiledXRSource = origin->xrView;
        else if (xr && route.m_compiledXRSource != origin->xrView)
        {
          route.m_dirty = true;
          continue;
        }
      }
      if (!xr)
      {
        if (!frame->views.empty())
          route.m_dirty = true;
        continue;
      }
    }

    Transform pose;
    pose.SetMatrix(SceneWorldMatrix(registry, transformEntity));
    const auto world = glm::translate(Mat4(1), pose.GetPos()) * glm::mat4_cast(glm::normalize(pose.GetRot()));
    const auto inverse = glm::inverse(world);
    if (xr)
    {
      auto& camera = entity.Get<XRCameraComponent>();
      std::erase_if(camera.m_views, [](const auto& entry) { return entry.second.expired(); });
      camera.m_views.insert_or_assign(route.m_bindingId, frame);
      const auto targets = xr->Targets();
      const auto eyes = xr->Views();
      if (building)
      {
        for (std::size_t i = 0; i < targets.size(); ++i)
          frame->views.push_back({.id = (route.m_bindingId << 32) | (i + 1), .resolution = {targets[i].width, targets[i].height}});
      }
      const auto sameLayout = targets.size() == frame->views.size() &&
          std::equal(targets.begin(), targets.end(), frame->views.begin(),
              [](const auto& target, const auto& view) {
                return view.resolution == UVec2(target.width, target.height);
              });
      if (!sameLayout)
        route.m_dirty = true;
      if (sameLayout && eyes.size() == frame->views.size() && !eyes.empty())
      {
        frame->active = true;
        for (std::size_t i = 0; i < eyes.size(); ++i)
        {
          auto& view = frame->views[i];
          const auto& eye = eyes[i].projection;
          view.view = eye.GetViewMatrix() * inverse;
          view.projection = eye.GetProjectionMatrix(camera.nearPlane, camera.farPlane);
          view.cameraPosition = Vec3(world * Vec4(eye.pose.position, 1));
        }
      }
    }
    else
    {
      auto& camera = entity.Get<CameraComponent>();
      std::erase_if(camera.m_views, [](const auto& entry) { return entry.second.expired(); });
      camera.m_views.insert_or_assign(route.m_bindingId, frame);
      UVec2 size{};
      if (const auto* window = GetView<WindowView>(route.m_output))
      {
        const auto framebuffer = window->GetWindow()->GetFramebufferSize();
        size = {framebuffer.width, framebuffer.height};
      }
      else if (const auto* graph = GetView<GraphView>(route.m_output); graph && !graph->XRSource())
        size = graph->Extent();
      else
        throw std::invalid_argument("Regular camera requires a live window or mono graph output");
      if (building && size.x && size.y)
        frame->views.push_back({.id = (route.m_bindingId << 32) | 1, .resolution = size});
      if (!building && (frame->views.empty() ? bool(size.x && size.y) : size != frame->views.front().resolution))
        route.m_dirty = true;
      if (frame->views.size() == 1 && size == frame->views.front().resolution)
      {
        auto& view = frame->views.front();
        view.view = inverse;
        view.cameraPosition = pose.GetPos();
        const auto aspect = float(size.x) / float(size.y);
        view.projection = std::visit([aspect](const auto& projection) -> Mat4 {
          if constexpr (std::is_same_v<std::decay_t<decltype(projection)>, CameraAsset::Perspective>)
          {
            if (projection.zfar)
              return glm::perspectiveRH_ZO(projection.yfov, aspect, projection.znear, *projection.zfar);
            const auto scale = 1.0f / std::tan(projection.yfov * 0.5f);
            Mat4 matrix(0.0f);
            matrix[0][0] = scale / aspect;
            matrix[1][1] = scale;
            matrix[2][2] = -1.0f;
            matrix[2][3] = -1.0f;
            matrix[3][2] = -projection.znear;
            return matrix;
          }
          else
          {
            const auto height = std::max(projection.ymag, projection.xmag / aspect);
            return glm::orthoRH_ZO(-height * aspect, height * aspect, -height, height,
                                  projection.znear, projection.zfar);
          }
        }, camera.projection);
        frame->active = true;
      }
    }
  }
}

namespace
{
struct SceneProvidersInGraph
{
  std::vector<std::shared_ptr<ISceneProvider>> providers;
};

void RouteColor(TechniqueBuildContext& context, const RenderFeatureView& route,
                   std::span<const RenderGraphResource> targets)
{
  const auto output = route.GetResult().outputs.find(RenderFeatureResult::ColorOutput);
  if (output == route.GetResult().outputs.end())
    return;
  const auto& images = output->second;
  if (images.empty())
    return;
  if (images.size() != targets.size())
    throw std::invalid_argument("Render feature output count does not match presentation destination");

  struct Pass
  {
    RenderGraphResource source, destination;
    BlitRegion region;
  };
  const auto frame = route.CameraViews();
  for (std::size_t i = 0; i < targets.size(); ++i)
  {
    const auto id = frame->views.at(i).id;
    const auto color = std::ranges::find(images, id, &RenderOutputTarget::view);
    if (color == images.end() || std::ranges::count(images, id, &RenderOutputTarget::view) != 1)
      throw std::invalid_argument("Each presentation target requires exactly one matching feature color image");
    const auto& image = *color;
    context.graph.AddPass<Pass>("Present camera",
        [&](RenderGraph::Builder& builder, Pass& pass)
        {
          pass.source = builder.Read(image.image);
          pass.destination = builder.Write(targets[i]);
          pass.region = {
              .srcSubresource = {.mipLevel = image.mipLevel, .baseArrayLayer = image.arrayLayer},
              .srcOffsets = {UVec3(image.viewport.x, image.viewport.y, 0),
                             UVec3(image.viewport.x + image.viewport.width,
                                   image.viewport.y + image.viewport.height, 1)},
              .dstOffsets = {UVec3(0), UVec3(frame->views[i].resolution, 1)}};

          builder.SetSideEffect();
        },
        [frame = route.CameraViews()](const Pass& pass, FrameGraphPassResources& resources,
                                     RenderGraphExecutePassContext& execute)
        {
          if (!frame->active)
            return;
          const auto& destination = resources.get<ImportedOutputImage>(pass.destination);
          if (!destination.currentImage)
            return;
          const auto& source = resources.get<RenderGraphImage>(pass.source);
          auto& commands = *execute.commandList;
          TransitionImage(commands, source.handle, source.layout, ImageLayout::TransferSource, source.subresource);
          TransitionImage(commands, destination.currentImage, destination.layout, ImageLayout::TransferDestination);
          commands.BlitImage(source.handle, destination.currentImage, pass.region, ImageFilter::Nearest);
        });
  }
}
}

void Renderer::RouteOutput(TechniqueBuildContext& context, RenderFeatureView& view)
{
  if (auto* graph = GetView<GraphView>(view.m_output))
    graph->m_result = view.GetResult();
  else if (const auto* window = GetView<WindowView>(view.m_output))
  {
    const auto target = window->GetAcquiredImageAsRGResource();
    if (target != kInvalidGraphResource)
      RouteColor(context, view, std::span(&target, 1));
  }
  else if (const auto* xr = GetView<XRView>(view.m_output))
    RouteColor(context, view, xr->TargetResources());
  else
    throw std::invalid_argument("Render feature output has been destroyed");
}

bool Renderer::NeedsRebuild() const noexcept
{
  return m_graphDirty || std::ranges::any_of(m_views, [](const auto& view) { return view->NeedsRebuild(); });
}

void Renderer::BuildGraph(TechniqueBuildContext& context)
{
  if (&context.renderer != m_composer)
    throw std::logic_error("Renderer must be registered with its owning Composer");
  for (auto& route : m_views)
    route->m_frame.reset();
  RefreshCameras(true);
  if (m_provider)
  {
    auto& blackboard = context.graph.Blackboard();
    if (!blackboard.has<SceneProvidersInGraph>())
      blackboard.add<SceneProvidersInGraph>();
    auto& providers = blackboard.get<SceneProvidersInGraph>().providers;
    if (std::ranges::find(providers, m_provider) == providers.end())
    {
      m_provider->BuildGraph(context);
      // Graph resources may reference the provider after the Renderer changes scenes.
      providers.push_back(m_provider);
    }
  }
  for (const auto& view : m_views)
  {
    view->BuildGraph(context, m_provider);
    RouteOutput(context, *view);
  }
  m_graphDirty = false;

}

void Renderer::PrepareFrame()
{
  RefreshCameras(false);
  if (m_provider)
    m_provider->PrepareFrame();
}

RenderViewHandle Renderer::CreateWindowView(const RenderWindowDesc& desc, SwapchainConfig config)
{
  return CreateOutputView<WindowView>(desc, config);
}

RenderViewHandle Renderer::CreateXRView(std::unique_ptr<IXRSession> session)
{
  return CreateOutputView<XRView>(std::move(session));
}

RenderViewHandle Renderer::CreateGraphView(UVec2 extent)
{
  return CreateOutputView<GraphView>(extent);
}

RenderViewHandle Renderer::CreateXRGraphView(RenderViewHandle xrSource)
{
  if (!GetView<XRView>(xrSource))
    throw std::invalid_argument("XR graph output requires a live XR view");
  return CreateOutputView<GraphView>(xrSource);
}

bool Renderer::DestroyView(RenderViewHandle output)
{
  for (const auto& view : m_views)
    if (view->m_output == output)
      throw std::logic_error("Remove the render feature view before destroying its output");
  if (!m_composer->DestroyView(output))
    return false;
  m_graphDirty = true;
  return true;
}

RenderFeatureView& Renderer::CreateView(RenderViewHandle output)
{
  if (!GetView<WindowView>(output) && !GetView<XRView>(output) && !GetView<GraphView>(output))
    throw std::invalid_argument("Expected a live window, XR or graph view output");
  if (std::ranges::any_of(m_views, [&](const auto& view) { return view->m_output == output; }))
    throw std::invalid_argument("Output already has a render feature view; compose separate graph views instead");
  auto view = std::unique_ptr<RenderFeatureView>(new RenderFeatureView(output));
  return *m_views.emplace_back(std::move(view));
}

bool Renderer::RemovePostTechnique(RenderTechniqueHandle handle)
{
  if (m_composer->GetTechnique(handle) == this || !m_composer->RemoveTechnique(handle))
    return false;
  m_graphDirty = true;
  return true;
}

void Renderer::Compile()
{
  m_graphDirty = true;
  try
  {
    m_composer->Compile();
  }
  catch (...)
  {
    m_graphDirty = true;
    throw;
  }
}

void Renderer::Render()
{
  if (!NeedsRebuild())
    RefreshCameras(false);
  if (NeedsRebuild())
    Compile();
  m_composer->Render();
}

void Renderer::ClearGraph()
{
  m_composer->GetRenderGraph().Clear();
  m_graphDirty = true;
}

bool Renderer::RemoveView(RenderFeatureView& view)
{
  if (!Owns(view))
    return false;
  UnbindCamera(view);
  if (auto* graph = GetView<GraphView>(view.m_output))
    graph->m_result = {};
  m_graphDirty = true;
  std::erase_if(m_views, [&](const auto& candidate) { return candidate.get() == &view; });
  return true;
}
}
