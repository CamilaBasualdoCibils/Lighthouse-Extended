#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Engine/Rendering/XRView.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <atomic>

namespace Lighthouse
{
void GraphOutputView::Invalidate() noexcept
{
  m_dirty = true;
  m_result = {};
}

bool GraphOutputView::NeedsRebuild() const noexcept { return m_dirty; }

void GraphOutputView::BuildGraph(TechniqueBuildContext& context,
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

void Renderer::SetSceneProvider(std::shared_ptr<ISceneProvider> provider)
{
  if (provider != m_provider)
  {
    for (auto& binding : m_bindings)
      if (binding.camera.Has<CameraComponent>())
        binding.camera.Get<CameraComponent>().m_views.erase(binding.id);
    m_bindings.clear();
    for (const auto& route : m_views)
    {
      if (route->m_frame)
        route->m_frame->active = false;
      route->Invalidate();
    }
    m_provider = std::move(provider);
  }
}

GraphOutputView& Renderer::BindCamera(Entity camera, RenderViewHandle output)
{
  if (!output || !m_provider || !m_provider->GetScene().Contains(camera) || !camera.Has<CameraComponent>())
    throw std::invalid_argument("Binding requires a scene camera and render output");
  for (const auto& binding : m_bindings)
  {
    if (!binding.present || binding.output != output)
      continue;
    auto& route = *binding.route;
    if (binding.camera.ID() != camera.ID())
    {
      SetBinding(std::move(camera), output, route);
      m_bindings.back().present = true;
    }
    return route;
  }
  auto& route = CreateGraphOutputView();
  BindCamera(std::move(camera), output, route);
  m_bindings.back().present = true;
  return route;
}

void Renderer::BindCamera(Entity camera, RenderViewHandle output, GraphOutputView& route)
{
  if (!output)
    throw std::invalid_argument("Camera binding requires an output");
  SetBinding(std::move(camera), output, route);
}

void Renderer::BindCamera(Entity camera, UVec2 extent, GraphOutputView& route)
{
  if (!extent.x || !extent.y)
    throw std::invalid_argument("Camera binding requires a nonzero extent");
  SetBinding(std::move(camera), {}, route, extent);
}

void Renderer::SetBinding(Entity camera, RenderViewHandle output, GraphOutputView& route, UVec2 extent)
{
  if (!m_provider || !m_provider->GetScene().Contains(camera) || !camera.Has<CameraComponent>())
    throw std::invalid_argument("Camera must belong to the renderer's scene");
  if (std::ranges::none_of(m_views, [&](const auto& value) { return value.get() == &route; }))
    throw std::invalid_argument("Camera route must belong to this renderer");
  std::erase_if(m_bindings, [&](Binding& binding) {
    if (binding.route != &route)
      return false;
    if (binding.camera.Has<CameraComponent>())
      binding.camera.Get<CameraComponent>().m_views.erase(binding.id);
    return true;
  });
  if (route.m_frame)
    route.m_frame->active = false;
  route.Invalidate();
  static std::atomic<RenderViewID> nextBinding{1};
  m_bindings.push_back({std::move(camera), output, &route,
                        nextBinding.fetch_add(1, std::memory_order_relaxed), extent});
}

bool Renderer::UnbindCamera(const Entity& camera, RenderViewHandle output)
{
  if (!m_provider || !m_provider->GetScene().Contains(camera))
    return false;
  return std::erase_if(m_bindings, [&](Binding& binding) {
    if (binding.camera.ID() != camera.ID() || binding.output != output)
      return false;
    if (binding.camera.Has<CameraComponent>())
      binding.camera.Get<CameraComponent>().m_views.erase(binding.id);
    if (binding.route->m_frame)
      binding.route->m_frame->active = false;
    binding.route->Invalidate();
    return true;
  }) != 0;
}

void Renderer::RefreshCameras(bool building)
{
  for (auto& binding : m_bindings)
  {
    auto& frame = binding.route->m_frame;
    if (building)
      frame = std::make_shared<PreparedCameraViews>();
    if (!frame)
      continue;
    frame->active = false;
    if (!binding.camera.Has<CameraComponent>())
      continue;

    auto& camera = binding.camera.Get<CameraComponent>();
    auto world = SceneWorldMatrix(m_provider->GetScene().Registry(), binding.camera.ID());
    Transform pose;
    pose.SetMatrix(world);
    world = glm::translate(Mat4(1), pose.GetPos()) * glm::mat4_cast(glm::normalize(pose.GetRot()));
    const auto inverse = glm::inverse(world);
    auto* output = m_composer->GetView(binding.output);
    if (auto* xr = dynamic_cast<XRView*>(output))
    {
      const auto targets = xr->Targets();
      const auto eyes = xr->Views();
      if (building)
      {
        for (std::size_t i = 0; i < targets.size(); ++i)
          frame->views.push_back({.id = (binding.id << 32) | (i + 1), .resolution = {targets[i].width, targets[i].height}});
      }
      const auto sameLayout = targets.size() == frame->views.size() &&
          std::equal(targets.begin(), targets.end(), frame->views.begin(),
              [](const auto& target, const auto& view) {
                return view.resolution == UVec2(target.width, target.height);
              });
      if (!sameLayout)
        binding.route->m_dirty = true;
      if (sameLayout && eyes.size() == frame->views.size() && !eyes.empty())
      {
        const auto near = std::visit([](const auto& projection) {
          return std::max(projection.znear, 0.001f);
        }, camera.projection);
        const auto far = std::visit([](const auto& projection) -> std::optional<float> {
          if constexpr (std::is_same_v<std::decay_t<decltype(projection)>, CameraAsset::Perspective>)
            return projection.zfar;
          else
            return projection.zfar;
        }, camera.projection);
        frame->active = true;
        for (std::size_t i = 0; i < eyes.size(); ++i)
        {
          auto& view = frame->views[i];
          const auto& eye = eyes[i].projection;
          view.view = eye.GetViewMatrix() * inverse;
          view.projection = eye.GetProjectionMatrix(near, far.value_or(near * 2.0f));
          if (!far)
          {
            view.projection[2][2] = -1.0f;
            view.projection[3][2] = -near;
          }
          view.cameraPosition = Vec3(world * Vec4(eye.pose.position, 1));
        }
      }
    }
    else
    {
      auto size = binding.extent;
      if (auto* window = dynamic_cast<WindowView*>(output))
      {
        const auto framebuffer = window->GetWindow()->GetFramebufferSize();
        size = {framebuffer.width, framebuffer.height};
      }
      if (building && size.x && size.y)
        frame->views.push_back({.id = (binding.id << 32) | 1, .resolution = size});
      if (!building && size.x && size.y &&
          (frame->views.empty() || size != frame->views.front().resolution))
        binding.route->m_dirty = true;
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
    std::erase_if(camera.m_views, [](const auto& entry) { return entry.second.expired(); });
    camera.m_views.insert_or_assign(binding.id, frame);
  }
}

namespace
{
struct SceneProvidersInGraph
{
  std::vector<std::shared_ptr<ISceneProvider>> providers;
};

void PresentCamera(TechniqueBuildContext& context, const GraphOutputView& route,
                   std::span<const RenderGraphResource> targets)
{
  const auto output = route.GetResult().outputs.find(0);
  if (output == route.GetResult().outputs.end())
    return;
  const auto& images = output->second;
  if (images.size() != targets.size())
    return;

  struct Pass
  {
    RenderGraphResource source, destination;
    UVec2 extent;
  };
  for (std::size_t i = 0; i < images.size(); ++i)
  {
    const auto& image = images[i];
    context.graph.AddPass<Pass>("Present camera",
        [&](RenderGraph::Builder& builder, Pass& pass)
        {
          pass.source = builder.Read(image.image);
          pass.destination = builder.Write(targets[i]);
          pass.extent = {image.viewport.width, image.viewport.height};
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
          commands.BlitImage(source.handle, destination.currentImage,
              {.srcOffsets = {UVec3(0), UVec3(pass.extent, 1)},
               .dstOffsets = {UVec3(0), UVec3(pass.extent, 1)}}, ImageFilter::Nearest);
        });
  }
}
}

bool Renderer::NeedsRebuild() const noexcept
{
  return std::ranges::any_of(m_views, [](const auto& view) { return view->NeedsRebuild(); });
}

void Renderer::BuildGraph(TechniqueBuildContext& context)
{
  m_composer = &context.renderer;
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
    view->BuildGraph(context, m_provider);
  for (const auto& binding : m_bindings)
  {
    if (!binding.present)
      continue;
    if (const auto* window = context.renderer.GetView<WindowView>(binding.output))
    {
      const auto target = window->GetAcquiredImageAsRGResource();
      if (target != kInvalidGraphResource)
        PresentCamera(context, *binding.route, std::span(&target, 1));
    }
    else if (const auto* xr = context.renderer.GetView<XRView>(binding.output))
      PresentCamera(context, *binding.route, xr->TargetResources());
  }
}

void Renderer::PrepareFrame()
{
  if (m_frameUpdate)
    m_frameUpdate();
  RefreshCameras(false);
  if (m_provider)
    m_provider->PrepareFrame();
}

GraphOutputView& Renderer::CreateGraphOutputView()
{
  return *m_views.emplace_back(std::make_unique<RenderFeatureView>());
}

bool Renderer::RemoveView(RenderFeatureView& view)
{
  std::erase_if(m_bindings, [&](Binding& binding) {
    if (binding.route != &view)
      return false;
    if (binding.camera.Has<CameraComponent>())
      binding.camera.Get<CameraComponent>().m_views.erase(binding.id);
    if (view.m_frame)
      view.m_frame->active = false;
    return true;
  });
  return std::erase_if(m_views, [&](const auto& candidate) { return candidate.get() == &view; }) != 0;
}
}
