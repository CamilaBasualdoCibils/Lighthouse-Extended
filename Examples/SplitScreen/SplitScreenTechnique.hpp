#pragma once

#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <array>

namespace Lighthouse::Examples
{
class SplitScreenTechnique final : public IRenderTechnique
{
public:
  SplitScreenTechnique(Renderer& renderer, RenderViewHandle left, RenderViewHandle right,
                       RenderViewHandle window)
      : m_renderer(renderer), m_sources{left, right}, m_window(window) {}

  void BuildGraph(TechniqueBuildContext& context) override
  {
    const auto* window = m_renderer.GetView<WindowView>(m_window);
    if (!window)
      throw std::invalid_argument("Split screen requires a live window");
    std::array<RenderOutputTarget, 2> colors;
    for (std::size_t i = 0; i < colors.size(); ++i)
    {
      const auto* source = m_renderer.GetView<GraphView>(m_sources[i]);
      if (!source)
        throw std::invalid_argument("Split screen requires two graph views");
      const auto& images = source->GetResult().outputs.at(RenderFeatureResult::ColorOutput);
      if (images.size() != 1)
        throw std::invalid_argument("Split screen requires one color image per graph view");
      colors[i] = images.front();
    }

    struct Pass
    {
      std::array<RenderOutputTarget, 2> colors;
      RenderGraphResource window;
    };
    context.graph.AddPass<Pass>("Compose split screen",
        [&](RenderGraph::Builder& builder, Pass& pass)
        {
          pass.colors = colors;
          for (auto& color : pass.colors)
            color.image = builder.Read(color.image);
          pass.window = builder.Write(window->GetAcquiredImageAsRGResource());
          builder.SetSideEffect();
        },
        [window](const Pass& pass, FrameGraphPassResources& resources, RenderGraphExecutePassContext& execute)
        {
          const auto& destination = resources.get<ImportedOutputImage>(pass.window);
          const auto [width, height] = window->GetWindow()->GetFramebufferSize();
          if (!destination.currentImage || width < 2 || !height)
            return;
          auto& commands = *execute.commandList;
          TransitionImage(commands, destination.currentImage, destination.layout, ImageLayout::TransferDestination);
          const std::array boundaries{0u, width / 2, width};
          for (std::size_t i = 0; i < pass.colors.size(); ++i)
          {
            const auto& color = pass.colors[i];
            const auto& source = resources.get<RenderGraphImage>(color.image);
            TransitionImage(commands, source.handle, source.layout, ImageLayout::TransferSource, source.subresource);
            commands.BlitImage(source.handle, destination.currentImage,
                {.srcOffsets = {UVec3(0), UVec3(color.viewport.width, color.viewport.height, 1)},
                 .dstOffsets = {UVec3(boundaries[i], 0, 0), UVec3(boundaries[i + 1], height, 1)}},
                ImageFilter::Nearest);
          }
        });
  }

private:
  Renderer& m_renderer;
  std::array<RenderViewHandle, 2> m_sources;
  RenderViewHandle m_window;
};
}
