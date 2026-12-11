#include <Lighthouse/Extended/Rendering/Renderer.hpp>

namespace Lighthouse
{
void RenderViewFamily::Validate() const
{
  for (std::size_t i = 0; i < views.size(); ++i)
  {
    const auto& view = views[i];
    if (!view.id || !view.resolution.x || !view.resolution.y)
      throw std::invalid_argument("Render views need an ID and nonzero dimensions");
    for (std::size_t j = 0; j < i; ++j)
      if (views[j].id == view.id)
        throw std::invalid_argument("Duplicate render view ID");
  }
}

void GraphOutputView::SetViewFamily(RenderViewFamily family)
{
  m_source = std::move(family);
  Invalidate();
}

void GraphOutputView::SetViewFamily(ViewSource source)
{
  m_source = std::move(source);
  Invalidate();
}

void GraphOutputView::Invalidate() noexcept
{
  m_dirty = true;
  m_result = {};
  m_frame.reset();
}

bool GraphOutputView::NeedsRebuild() const noexcept
{
  return m_dirty ||
         (m_feature && m_compiledFeatureRevision != m_feature->GetConfigurationRevision());
}

void GraphOutputView::BuildGraph(TechniqueBuildContext& context)
{
  auto* source = std::get_if<ViewSource>(&m_source);
  auto family = source ? (*source)() : std::get<RenderViewFamily>(m_source);
  family.Validate();
  m_frame = std::make_shared<RenderViewFamily>(std::move(family));
  if (m_feature)
  {
    RenderFeatureBuildContext featureContext{context.graph, context.device, *m_frame, m_frame};
    m_result = m_feature->BuildGraph(featureContext);
    m_compiledFeatureRevision = m_feature->GetConfigurationRevision();
  }
  m_dirty = false;
}

void GraphOutputView::PrepareFrame()
{
  auto* source = std::get_if<ViewSource>(&m_source);
  if (!m_frame || !source)
    return;
  auto family = (*source)();
  if (family.views.size() != m_frame->views.size())
    throw std::logic_error("Render view count changed; recompile the graph");
  for (std::size_t i = 0; i < family.views.size(); ++i)
    if (family.views[i].id != m_frame->views[i].id ||
        family.views[i].resolution != m_frame->views[i].resolution)
      throw std::logic_error("Render view layout changed; recompile the graph");
  *m_frame = std::move(family);
}

void Renderer::BuildGraph(TechniqueBuildContext& context)
{
  if (const auto capabilities = context.device.GetCapabilities(); !capabilities.bindlessResources)
    throw std::runtime_error("Lighthouse Extended requires a Vulkan device with bindless descriptor indexing. "
                             "Bindless rendering is unavailable on " + capabilities.deviceName);
  for (const auto& view : m_views)
    view->BuildGraph(context);
}

void Renderer::PrepareFrame()
{
  for (const auto& view : m_views)
    view->PrepareFrame();
}

GraphOutputView& Renderer::CreateGraphOutputView()
{
  return *m_views.emplace_back(std::make_unique<RenderFeatureView>());
}

bool Renderer::RemoveView(RenderFeatureView& view)
{
  return std::erase_if(m_views, [&](const auto& candidate) { return candidate.get() == &view; }) != 0;
}
} // namespace Lighthouse
