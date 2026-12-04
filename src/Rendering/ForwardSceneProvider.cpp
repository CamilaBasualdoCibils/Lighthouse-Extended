#include "ImageLayerViews.hpp"
#include <Lighthouse/Extended/Rendering/ForwardRendering.hpp>
#include <Lighthouse/Extended/Rendering/SceneProvider.hpp>
#include <algorithm>

namespace Lighthouse
{
void SceneForwardRenderProvider::BuildGraph(ForwardRenderContext& ctx)
{
  if (!ctx.rendering)
    throw std::logic_error("Forward feature did not supply rendering services");
  ctx.rendering->BeginGeometry(ctx);
  auto& device = ctx.frame.technique.device;
  auto importBuffer = [&](const char* name, BufferHandle handle)
  {
    const auto desc = device.GetBufferDesc(handle);
    return ctx.frame.technique.graph.Import(
        name, ImportedRenderGraphBuffer::Desc{desc->size, desc->usage},
        ImportedRenderGraphBuffer{handle});
  };
  struct Draw
  {
    entt::entity entity;
    std::shared_ptr<SceneMeshGPU> mesh;
    std::shared_ptr<SceneMaterialGPU> source;
    std::shared_ptr<const MaterialInstance> material;
    std::uint32_t index{};
    GraphicsPipelineHandle pipeline;
    std::vector<RenderGraphResource> resources;
  };
  std::vector<Draw> scene;
  for (const auto& instance : m_scene->GetInstances())
  {
    Draw draw;
    draw.entity = instance.entity;
    draw.mesh = m_scene->GetMesh(device, instance.mesh);
    draw.source = m_scene->GetMaterial(device, instance.material);
    draw.material = ctx.rendering->GetMaterial(draw.source);
    draw.resources = {
        importBuffer("Forward mesh vertices", draw.mesh->vertices),
        importBuffer("Forward mesh indices", draw.mesh->indices)};
    for (const auto& [_, texture] : draw.source->resolvedTextures)
    {
      const auto image = texture->sourceImage;
      draw.resources.push_back(ctx.frame.technique.graph.Import(
          "Forward material texture",
          ImportedRenderGraphImage::Desc{image->resolution.x,
                                         image->resolution.y, image->format,
                                         ImageUsage::Sampled},
          ImportedRenderGraphImage{
              texture->view,
              texture->image,
              {ImageAspect::Color, 0, image->mipLevels, 0, 1},
              ImageLayout::ShaderReadOnly}));
    }
    scene.push_back(std::move(draw));
  }
  // mode: opaque/masked, blended, or all. Transparent sorting stays
  // eye-specific.
  auto emit =
      [&](std::uint32_t mask, std::size_t first, std::uint32_t count, int mode)
  {
    std::vector<Draw> draws;
    for (auto draw : scene)
    {
      const bool blend =
          draw.source->data.alphaMode == MaterialAsset::AlphaMode::Blend;
      if ((mode == 0 && blend) || (mode == 1 && !blend))
        continue;
      draw.index = draws.size();
      draws.push_back(std::move(draw));
    }
    if (draws.empty())
      return;
    std::vector<std::shared_ptr<const MaterialInstance>> materials;
    for (const auto& draw : draws)
      materials.push_back(draw.material);
    auto bindings = std::make_shared<SceneBindings>(device, materials, count);
    for (auto& draw : draws)
      draw.pipeline = ctx.rendering->GetPipeline(draw.mesh->layout, draw.source,
                                                 *bindings, mask);
    struct LightSet
    {
      IRenderDevice& device;
      DescriptorSetHandle set;
      ~LightSet()
      {
        if (set)
          device.DestroyDescriptorSet(set);
      }
    };
    auto lights = std::shared_ptr<LightSet>(new LightSet{
        device, ctx.rendering->CreateLightingSet(ctx.lightingBuffer)});
    std::vector<RenderGraphResource> globals = ctx.lights;
    for (auto buffer : bindings->Buffers())
      globals.push_back(importBuffer("Forward scene table", buffer));
    auto layers = std::make_shared<Detail::ImageLayerViews>(device);
    struct Data
    {
      RenderGraphResource color, depth;
      std::vector<Draw> draws;
    };
    const auto color = ctx.output.color[first],
               depth = ctx.output.auxiliary.at(ForwardSemantics::Depth)[first];
    const auto& pass = ctx.frame.technique.graph.AddPass<Data>(
        mask        ? "Forward multiview scene geometry"
        : mode == 1 ? "Forward eye transparency"
                    : "Forward scene geometry",
        [color, depth, draws = std::move(draws),
         globals](RenderGraph::Builder& builder, Data& data)
        {
          data.color = builder.Write(builder.Read(color.image));
          data.depth = builder.Write(builder.Read(depth.image));
          data.draws = draws;
          for (auto& draw : data.draws)
            for (auto& resource : draw.resources)
              resource = builder.Read(resource);
          for (auto resource : globals)
            builder.Read(resource);
        },
        [store = m_scene, services = ctx.rendering, family = ctx.frame.family,
         first, count, mask, color, depth, bindings, lights,
         layers](const Data& data, FrameGraphPassResources& resources,
                 RenderGraphExecutePassContext& execute)
        {
          if (!family->active)
            return;
          const auto& camera = family->views[first];
          std::vector<const Draw*> sorted;
          for (const auto& draw : data.draws)
          {
            const auto* mesh =
                store->GetScene().Registry().try_get<MeshRender>(draw.entity);
            if (mesh && mesh->visible)
              sorted.push_back(&draw);
          }
          std::stable_sort(
              sorted.begin(), sorted.end(),
              [&](const Draw* a, const Draw* b)
              {
                const bool ablend = a->source->data.alphaMode ==
                                    MaterialAsset::AlphaMode::Blend;
                const bool bblend = b->source->data.alphaMode ==
                                    MaterialAsset::AlphaMode::Blend;
                if (ablend != bblend)
                  return !ablend;
                if (ablend)
                {
                  const auto da = Vec3(store->GetWorldMatrix(a->entity)[3]) -
                                  camera.cameraPosition;
                  const auto db = Vec3(store->GetWorldMatrix(b->entity)[3]) -
                                  camera.cameraPosition;
                  return glm::dot(da, da) > glm::dot(db, db);
                }
                return a->pipeline.index < b->pipeline.index;
              });
          std::vector<SceneObjectData> objects(data.draws.size());
          for (const auto& draw : data.draws)
          {
            auto& object = objects[draw.index];
            object.model = store->GetWorldMatrix(draw.entity);
            object.previousModel = object.model;
            object.material = bindings->MaterialOffsets(draw.index);
          }
          std::vector<SceneViewData> views;
          for (std::uint32_t i = 0; i < count; ++i)
          {
            const auto& eye = family->views[first + i];
            views.push_back({eye.ViewProjection(), eye.ViewProjection(),
                             Vec4(eye.cameraPosition, 1)});
          }
          bindings->Update(views, objects);
          auto& commands = *execute.commandList;
          commands.PipelineBarrier(
              {.memoryBarriers = std::array{MemoryBarrierDesc{
                   .srcStageMask = {PipelineStage::ColorAttachmentOutput,
                                    PipelineStage::EarlyFragmentTests,
                                    PipelineStage::LateFragmentTests},
                   .srcAccessMask =
                       {PipelineAccess::ColorAttachmentWrite,
                        PipelineAccess::DepthStencilAttachmentWrite},
                   .dstStageMask = {PipelineStage::ColorAttachmentOutput,
                                    PipelineStage::EarlyFragmentTests,
                                    PipelineStage::LateFragmentTests},
                   .dstAccessMask = {
                       PipelineAccess::ColorAttachmentRead,
                       PipelineAccess::ColorAttachmentWrite,
                       PipelineAccess::DepthStencilAttachmentRead,
                       PipelineAccess::DepthStencilAttachmentWrite}}}});
          const auto& colorImage = resources.get<RenderGraphImage>(data.color);
          const auto& depthImage = resources.get<RenderGraphImage>(data.depth);
          commands.BeginRendering(
              {.colorAttachment =
                   mask ? colorImage.viewHandle
                        : layers->Get(colorImage, color.arrayLayer),
               .depthAttachment =
                   mask ? depthImage.viewHandle
                        : layers->Get(depthImage, depth.arrayLayer),
               .width = camera.resolution.x,
               .height = camera.resolution.y,
               .viewMask = mask});
          GraphicsPipelineHandle current{};
          bool globalsBound = false;
          for (const auto* draw : sorted)
          {
            const bool changed = current != draw->pipeline;
            if (changed)
            {
              commands.BindPipeline(draw->pipeline);
              current = draw->pipeline;
            }
            if (!globalsBound)
            {
              commands.BindDescriptorSet(0, bindings->FrameSet());
              if (bindings->ShaderOptions().bindless)
                commands.BindDescriptorSet(1, bindings->AssetSet());
            }
            if (!globalsBound ||
                (changed && !bindings->ShaderOptions().bindless))
            {
              if (lights->set)
                commands.BindDescriptorSet(2, lights->set);
              if (services->IndirectSet())
                commands.BindDescriptorSet(3, services->IndirectSet());
            }
            globalsBound = true;
            if (!bindings->ShaderOptions().bindless)
              commands.BindDescriptorSet(1, draw->material->parametersSet);
            commands.SetDrawIndex(draw->index);
            commands.BindVertexBuffer(draw->mesh->vertices,
                                      sizeof(Mesh3DVertex));
            commands.BindIndexBuffer(draw->mesh->indices);
            commands.DrawIndexed(draw->mesh->indexCount);
          }
          commands.EndRendering();
        });
    // All logical layers must refer to the latest version of their shared
    // image.
    for (auto& output : ctx.output.color)
      if (output.image == color.image)
        output.image = pass.color;
    for (auto& output : ctx.output.auxiliary[ForwardSemantics::Depth])
      if (output.image == depth.image)
        output.image = pass.depth;
  };
  if (ctx.viewMask)
  {
    emit(ctx.viewMask, 0, 2, 0);
    for (std::size_t view = 0; view < ctx.frame.family->views.size(); ++view)
      emit(0, view, 1, 1);
  }
  else
    for (std::size_t view = 0; view < ctx.frame.family->views.size(); ++view)
      emit(0, view, 1, 2);
}
} // namespace Lighthouse
