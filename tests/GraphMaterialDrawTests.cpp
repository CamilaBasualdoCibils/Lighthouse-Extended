#include <Lighthouse/Engine/Rendering/RenderGraphComposer.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Forward/ForwardRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Unlit/UnlitRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Wireframe/WireframeRenderFeature.hpp>
#include <Lighthouse/Extended/Rendering/Renderer.hpp>
#include <Lighthouse/Extended/Rendering/Resources/ResourceResolver.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Shaders/SlangCompiler.hpp>
#include <Lighthouse/Extended/Resources/Resource.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#ifdef LIGHTHOUSE_TEST_OPENGL
#include <Lighthouse/Backends/Render/OpenGL/OpenGLBackend.hpp>
#endif
#ifdef LIGHTHOUSE_TEST_VULKAN
#include <Lighthouse/Backends/Render/Vulkan/VulkanBackend.hpp>
#endif

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
using namespace Lighthouse;
namespace Graph = Extended::Materials;
constexpr std::uint32_t size = 64;

void Check(bool condition, std::string_view message)
{
  if (!condition)
    throw std::runtime_error(std::string(message));
}

void RunResourcePrimitives(IRenderDevice& device, bool testBindless)
{
  constexpr std::array pixels{std::byte{0}, std::byte{255}, std::byte{0}, std::byte{255}};
  constexpr std::array stagingData{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0},
      pixels[0], pixels[1], pixels[2], pixels[3]};
  const auto staging = device.CreateBuffer({.size = stagingData.size(),
      .usage = BufferUsage::TransferSrc, .initialData = stagingData,
      .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
  const auto image = device.CreateImage({.format = ImageFormat::RGBA8,
      .usage = ImageUsage::Sampled | ImageUsage::TransferDestination | ImageUsage::TransferSource});
  const auto submit = [&](IRenderCommandList& commands)
  {
    const auto fence = device.CreateFence();
    device.GetQueue(0)->Submit(commands, fence);
    Check(device.WaitForFence(fence), "Resource primitive submission did not finish");
    device.DestroyFence(fence);
  };
  auto commands = device.CreateCommandList(0);
  commands->Begin();
  auto layout = device.GetImageLayout(image);
  TransitionImage(*commands, image, layout, ImageLayout::TransferDestination);
  commands->CopyBufferToImage(staging, image, {.bufferOffset = 4});
  TransitionImage(*commands, image, layout, ImageLayout::ShaderReadOnly);
  commands->End();
  submit(*commands);
  device.DestroyBuffer(staging);
  const auto readback = device.ReadImage(image);
  Check(std::ranges::equal(readback, pixels), "Staged buffer-to-image copy returned incorrect pixels");

  if (testBindless)
  {
    const auto view = device.CreateImageView({.image = image});
    const auto sampler = device.CreateSampler({});
    auto table = device.CreateBindlessTable({.sampledImages = 4, .samplers = 2});
    table->SetSampledImage(1, view);
    table->SetSampledImage(3, view);
    table->SetSampler(1, sampler);
    bool rejected = false;
    try
    {
      table->SetSampledImage(4, view);
    }
    catch (const std::runtime_error&)
    {
      rejected = true;
    }
    Check(rejected, "Bindless table did not enforce its capacity");

    const auto output = device.CreateBuffer({.size = 2 * sizeof(std::uint32_t), .usage = BufferUsage::Storage,
        .memory = {.requiredAccess = MemoryAccess::CPURead | MemoryAccess::GPUWrite}});
    const auto outputLayout = device.CreateDescriptorSetLayout({.bindings = {
        {.binding = 0, .type = DescriptorType::StorageBuffer, .stages = ShaderStageFlags::Compute}}});
    const auto set = device.CreateDescriptorSet({outputLayout});
    const DescriptorWrite write{.binding = 0, .resource = DescriptorBufferInfo{output}};
    device.UpdateDescriptorSet(set, std::span(&write, 1));
    const auto pipelineLayout = device.CreatePipelineLayout({.sets = {outputLayout, table->GetLayout()}});
    const auto module = device.CreateShaderModule(Extended::CompileSlang({"bindless_smoke", R"(
[[vk::binding(0, 0)]] RWStructuredBuffer<uint> result;
[[vk::binding(0, 1)]] Texture2D<float4> images[];
[[vk::binding(1, 1)]] SamplerState samplers[];
[shader("compute")]
[numthreads(2, 1, 1)]
void BindlessSmoke(uint3 tid : SV_DispatchThreadID)
{
    uint slot = NonUniformResourceIndex(1 + tid.x * 2);
    result[tid.x] = uint(images[slot].SampleLevel(samplers[1], float2(0.5), 0).g * 255.0);
}
)"}, ShaderStage::Compute, "BindlessSmoke"));
    const auto pipeline = device.CreatePipeline({.layout = pipelineLayout, .computeShader = module});
    commands = device.CreateCommandList(0);
    commands->Begin();
    commands->BindPipeline(pipeline);
    commands->BindDescriptorSet(0, set);
    commands->BindDescriptorSet(1, table->GetSet());
    commands->Dispatch(1, 1, 1);
    commands->End();
    submit(*commands);
    device.InvalidateMappedMemoryRange(output, 0, 2 * sizeof(std::uint32_t));
    const auto bytes = device.MapMemory(output);
    std::array<std::uint32_t, 2> values{};
    std::memcpy(values.data(), bytes.data(), sizeof(values));
    device.UnmapMemory(output);
    Check(values == std::array<std::uint32_t, 2>{255, 255}, "Bindless shader sampled incorrect pixels");
    device.DestroyPipeline(pipeline);
    device.DestroyModule(module);
    device.DestroyPipelineLayout(pipelineLayout);
    device.DestroyDescriptorSet(set);
    device.DestroyDescriptorSetLayout(outputLayout);
    device.DestroyBuffer(output);
    table.reset();
    device.DestroySampler(sampler);
    device.DestroyImageView(view);
  }
  device.DestroyImage(image);
}

void RunTextureResolver(std::unique_ptr<IRenderDevice> device)
{
  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto resolver = ResourceResolver::Acquire(gpu);
  Check(ResourceResolver::Acquire(gpu) == resolver, "Render device has multiple resource resolvers");
  const auto path = std::filesystem::path(LIGHTHOUSE_FILE_TEXTURE_FIXTURE);
  const auto texture = TextureResource::FromFile(path);
  auto first = resolver->Resolve(texture);
  auto second = std::async(std::launch::async, [&] { return resolver->Resolve(texture); }).get();
  auto failed = resolver->Resolve(TextureResource::FromFile(path.string() + ".missing"));
  Check(first.wait_for(std::chrono::seconds(0)) == std::future_status::timeout,
        "Texture completed before an upload could be submitted");
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    const auto upload = resolver->BuildUploadGraph(context.graph);
    Check(resolver->BuildUploadGraph(context.graph) == upload, "Resolver registered duplicate graph uploads");
  });
  composer.Compile();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  do
  {
    composer.Render();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while ((first.wait_for(std::chrono::seconds(0)) != std::future_status::ready ||
            failed.wait_for(std::chrono::seconds(0)) != std::future_status::ready) &&
           std::chrono::steady_clock::now() < deadline);
  Check(first.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
        second.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
        failed.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "Resolver did not finish");

  const auto& a = first.get();
  const auto& b = second.get();
  Check(a.image && a.image == b.image && a.imageView == b.imageView && a.imageIndex == b.imageIndex,
        "Pending requests did not reuse the resolved texture");
  Check(!gpu.ReadImage(a.image).empty(), "Resolved image is not readable");
  bool rejected = false;
  try { failed.get(); }
  catch (const std::exception&) { rejected = true; }
  Check(rejected, "Texture load failure was lost");
  const auto stats = resolver->GetStatistics();
  Check(stats.cacheHits == 1 && stats.cacheMisses == 2 && stats.textureUploads == 1 &&
        stats.pending == 0 && stats.failures == 1, "Unexpected texture resolver statistics");

  Graph::MaterialSystem materials;
  materials.RegisterBuiltins();
  auto lit = materials.CreateMaterialInstance("lighthouse.cook_torrance");
  lit.SetTexture("baseColor", texture);
  auto converted = materials.GetUnlitMaterialInstance(lit);
  Check(converted.ResolveGraph()->textureParameters.size() == 1,
        "Unlit conversion kept disconnected Lit texture parameters");
  const auto colorTexture = resolver->Resolve(texture, true);
  auto materialFirst = resolver->Resolve(converted);
  auto materialSecond = resolver->Resolve(converted);
  Check(materialFirst.wait_for(std::chrono::seconds(0)) != std::future_status::ready,
        "Material completed before its upload");
  const auto pump = [&](const auto& future)
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready &&
           std::chrono::steady_clock::now() < deadline)
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Check(future.wait_for(std::chrono::seconds(0)) == std::future_status::ready, "GPU material upload timed out");
  };
  pump(materialFirst);
  const auto& old = materialFirst.get();
  Check(old.buffer && old.size == 5 * 16 && old.offset == materialSecond.get().offset &&
        old.textures.size() == 1 && old.textures.front().image == colorTexture.get().image,
        "Material resolution did not reuse the cached texture and GPU parameter storage");

  lit.SetParameter("BaseColor", Vec3(.25f, .5f, .75f));
  lit.RemoveTexture("baseColor");
  auto updated = resolver->Resolve(converted);
  pump(updated);
  const auto& replacement = updated.get();
  Check(replacement.buffer == old.buffer && replacement.offset != old.offset &&
        replacement.textures.front().image != old.textures.front().image,
        "Material revision did not allocate new data and substitute its fallback");

  const auto readback = gpu.CreateBuffer({.size = sizeof(Vec4), .usage = BufferUsage::Storage,
      .memory = {.requiredAccess = MemoryAccess::CPURead | MemoryAccess::GPUWrite}});
  auto evaluation = materials.Compile(*converted.ResolveGraph());
  const auto text = "import lighthouse_surface;\nimport " + evaluation.evaluation.name + ";\n"
      "#define MATERIAL_SLOT " + std::to_string(replacement.offset / 16) + R"(
[[vk::binding(0, 0)]] StructuredBuffer<uint4> materialStorage;
[[vk::binding(1, 0)]] RWStructuredBuffer<float4> result;
[[vk::binding(0, 1)]] Texture2D<float4> images[];
[[vk::binding(1, 1)]] SamplerState samplers[];

struct GpuResources : IMaterialGpuResources
{
    uint4 ReadSlot(uint index) { return materialStorage[index]; }
    float4 SampleTexture(uint2 reference, float2 uv)
    {
        return images[NonUniformResourceIndex(reference.x)]
            .SampleLevel(samplers[NonUniformResourceIndex(reference.y)], uv, 0);
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void Evaluate()
{
    GpuResources resources;
    SurfaceContext context;
    context.Position = float3(0);
    context.UV = float2(0.5);
    result[0] = EvaluateMaterial(context, ReadGpuMaterialParameters(resources, MATERIAL_SLOT, float4(0.5))).RGBA;
}
)";
  evaluation.dependencies.push_back(std::move(evaluation.evaluation));
  const auto shader = gpu.CreateShaderModule(Extended::CompileSlang(
      {"materials_from_storage", text}, ShaderStage::Compute, "Evaluate", evaluation.dependencies));
  const auto slots = gpu.CreateDescriptorSetLayout({.bindings = {
      {.binding = 0, .type = DescriptorType::StorageBuffer, .stages = ShaderStage::Compute},
      {.binding = 1, .type = DescriptorType::StorageBuffer, .stages = ShaderStage::Compute}}});
  const auto set = gpu.CreateDescriptorSet({slots});
  const std::array writes{
      DescriptorWrite{.binding = 0, .resource = DescriptorBufferInfo{replacement.buffer}},
      DescriptorWrite{.binding = 1, .resource = DescriptorBufferInfo{readback}}};
  gpu.UpdateDescriptorSet(set, writes);
  const auto& textures = resolver->GetTable().GetNativeTable();
  const auto layout = gpu.CreatePipelineLayout({.sets = {slots, textures.GetLayout()}});
  const auto pipeline = gpu.CreatePipeline({.layout = layout, .computeShader = shader});
  auto commands = gpu.CreateCommandList(0);
  commands->Begin();
  commands->BindPipeline(pipeline);
  commands->BindDescriptorSet(0, set);
  commands->BindDescriptorSet(1, textures.GetSet());
  commands->Dispatch(1, 1, 1);
  const MemoryBarrier hostRead{.srcStageMask = PipelineStage::ComputeShader,
      .srcAccessMask = PipelineAccess::ShaderStorageWrite,
      .dstStageMask = PipelineStage::Host, .dstAccessMask = PipelineAccess::HostRead};
  commands->PipelineBarrier({.memoryBarriers = std::span(&hostRead, 1)});
  commands->End();
  const auto fence = gpu.CreateFence();
  gpu.GetQueue(0)->Submit(*commands, fence);
  Check(gpu.WaitForFence(fence), "Material evaluation did not finish");
  gpu.DestroyFence(fence);
  gpu.InvalidateMappedMemoryRange(readback, 0, sizeof(Vec4));
  const auto bytes = gpu.MapMemory(readback);
  std::array<float, 4> color{};
  std::memcpy(color.data(), bytes.data(), sizeof(color));
  gpu.UnmapMemory(readback);
  gpu.DestroyPipeline(pipeline);
  gpu.DestroyModule(shader);
  gpu.DestroyPipelineLayout(layout);
  gpu.DestroyDescriptorSet(set);
  gpu.DestroyDescriptorSetLayout(slots);
  gpu.DestroyBuffer(readback);
  Check(color == std::array<float, 4>{.25f, .5f, .75f, 1}, "Unexpected material evaluation from GPU storage");
  const auto freedOffset = old.offset;
  materialFirst = {};
  materialSecond = {};
  lit.SetParameter("BaseColor", Vec3(.125f, .5f, .75f));
  auto obsolete = resolver->Resolve(converted);
  lit.SetParameter("BaseColor", Vec3(.5f, .5f, .75f));
  auto latest = resolver->Resolve(converted);
  pump(latest);
  bool invalidated = false;
  try { (void)obsolete.get(); }
  catch (const std::runtime_error&) { invalidated = true; }
  Check(invalidated && latest.get().offset == freedOffset,
        "Superseded material published or retired material slots were not reused");
  Check(resolver->GetStatistics().materialUploads == 3, "Unexpected material upload count");

  Mesh3D triangle;
  triangle.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                       {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                       {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
  const auto model = ModelResource::FromData(std::move(triangle));
  auto solid = resolver->Resolve(model);
  auto wire = resolver->Resolve(model, true);
  auto duplicate = resolver->Resolve(model);
  pump(wire);
  const auto& base = solid.get();
  const auto& edges = wire.get();
  Check(base.vertices && base.indices && !base.wireIndices && base.vertexCount == 3 && base.indexCount == 3 &&
        duplicate.get().indices == base.indices && edges.vertices == base.vertices &&
        edges.indices == base.indices && edges.wireIndices && edges.wireIndexCount == 6,
        "Geometry resolution duplicated shared mesh buffers or did not generate edges");
  Check(resolver->GetStatistics().meshUploads == 2, "Expected one mesh upload and one supplemental edge upload");

  const auto edgeBuffer = gpu.CreateBuffer({.size = 6 * sizeof(std::uint32_t), .usage = BufferUsage::TransferDst,
      .memory = {.requiredAccess = MemoryAccess::CPURead | MemoryAccess::GPUWrite}});
  const auto edgeBytes = 6 * sizeof(std::uint32_t);
  commands = gpu.CreateCommandList(0);
  commands->Begin();
  const BufferMemoryBarrier edgeTransfer{.buffer = edges.wireIndices, .size = edgeBytes,
      .srcStageMask = PipelineStage::Transfer, .srcAccessMask = PipelineAccess::TransferWrite,
      .dstStageMask = PipelineStage::Transfer, .dstAccessMask = PipelineAccess::TransferRead};
  commands->PipelineBarrier({.bufferBarriers = std::span(&edgeTransfer, 1)});
  commands->CopyBuffer(edges.wireIndices, edgeBuffer, 0, 0, edgeBytes);
  const MemoryBarrier copyRead{.srcStageMask = PipelineStage::Transfer,
      .srcAccessMask = PipelineAccess::TransferWrite,
      .dstStageMask = PipelineStage::Host, .dstAccessMask = PipelineAccess::HostRead};
  commands->PipelineBarrier({.memoryBarriers = std::span(&copyRead, 1)});
  commands->End();
  const auto edgeFence = gpu.CreateFence();
  gpu.GetQueue(0)->Submit(*commands, edgeFence);
  Check(gpu.WaitForFence(edgeFence), "Edge readback did not finish");
  gpu.DestroyFence(edgeFence);
  gpu.InvalidateMappedMemoryRange(edgeBuffer, 0, edgeBytes);
  const auto edgeData = gpu.MapMemory(edgeBuffer);
  std::array<std::uint32_t, 6> indices{};
  std::memcpy(indices.data(), edgeData.data(), edgeBytes);
  gpu.UnmapMemory(edgeBuffer);
  gpu.DestroyBuffer(edgeBuffer);
  Check(indices == std::array<std::uint32_t, 6>{0, 1, 1, 2, 2, 0}, "Unexpected wireframe edge data");
}

void Run(std::unique_ptr<IRenderDevice> device)
{
  auto materials = std::make_shared<Graph::MaterialSystem>();
  materials->RegisterBuiltins();
  auto red = materials->LoadMaterial(
      std::filesystem::path(LIGHTHOUSE_MATERIALS_ASSETS) / "Materials/Red.material.yaml");
  const auto fileTexture = TextureResource::FromFile(LIGHTHOUSE_FILE_TEXTURE_FIXTURE);
  red->SetTexture("detail", fileTexture, MaterialTextureCoordinates{.channel = 2});
  auto paint = red->Instantiate({{"Color", Vec3{1, 0, 0}}});

  Check(paint->GetTexture("detail") == fileTexture, "Instance lost its material's texture reference");
  auto yamlPaint = materials->LoadMaterialInstance(
      std::filesystem::path(LIGHTHOUSE_MATERIALS_ASSETS) / "Materials/Red.instance.yaml", red);
  Check(yamlPaint->GetTexture("detail") == fileTexture, "YAML instance lost its material's texture reference");
  const auto yamlCoordinates = yamlPaint->GetTextureCoordinates("detail");
  Check(yamlCoordinates && yamlCoordinates->channel == 2, "YAML instance lost its material's UV channel");

  const auto directory = std::filesystem::temp_directory_path() /
      ("lighthouse-import-draw-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directory(directory);
  struct Cleanup
  {
    std::filesystem::path directory;
    ~Cleanup() { std::error_code error; std::filesystem::remove_all(directory, error); }
  } cleanup{directory};
  std::filesystem::copy_file(LIGHTHOUSE_FILE_TEXTURE_FIXTURE, directory / "color.png");
  const auto assetPath = directory / "material.gltf";
  std::ofstream(assetPath) << R"({
    "asset":{"version":"2.0"},
    "images":[{"uri":"color.png"}],
    "samplers":[{"minFilter":9987}],
    "textures":[{"source":0,"sampler":0}],
    "materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}]
  })";
  auto texturedMaterial = Resource::LoadScene(assetPath).GetMaterials().at(0);
  Check(texturedMaterial.ResolveGraph()->shadingModel == "lighthouse.cook_torrance",
        "Expected the default glTF importer to create a Cook–Torrance material");
  const auto converted = materials->GetUnlitMaterialInstance(texturedMaterial);
  Check(converted.GetTexture("baseColor") == texturedMaterial.GetTexture("baseColor"),
        "Unlit conversion did not share the imported texture");

  Mesh3D quad;
  quad.vertices = {{{-.32f, -.65f, .5f}, {0, 0, 1}, {0, 0}},
                   {{.32f, -.65f, .5f}, {0, 0, 1}, {1, 0}},
                   {{.32f, .65f, .5f}, {0, 0, 1}, {1, 1}},
                   {{-.32f, .65f, .5f}, {0, 0, 1}, {0, 1}}};
  quad.indices = {0, 1, 2, 0, 2, 3};
  auto model = ModelResource::FromData(quad);
  // The repeated texture must sample a lower mip even at the center.
  for (auto& vertex : quad.vertices)
    vertex.uv *= 128.0f;
  const auto texturedModel = ModelResource::FromData(std::move(quad));
  Scene scene("Graph material on MeshRender");
  auto graphEntity = scene.CreateEntity("Graph Unlit");
  graphEntity.Add<Transform>().SetPos({.55f, 0, 0});
  graphEntity.Add<MeshRender>(model, paint);
  auto texturedEntity = scene.CreateEntity("Textured Unlit");
  texturedEntity.Add<Transform>().SetPos({-.55f, 0, 0});
  texturedEntity.Add<MeshRender>(texturedModel, texturedMaterial);
  auto solidEntity = scene.CreateEntity("Solid Unlit");
  solidEntity.Add<Transform>();
  solidEntity.Add<MeshRender>(model, MaterialResource::FromData({.baseColorFactor = {0, 0, 1, 1}}));

  for (std::size_t i = 3; i < 405; ++i)
  {
    auto instance = scene.CreateEntity("Shared scene draw");
    instance.Add<Transform>().SetPos({4, 0, 0});
    instance.Add<MeshRender>(texturedModel, texturedMaterial);
  }

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto provider = std::make_shared<SceneProvider>(gpu);
  provider->AddProvider<SceneMeshView>(true);
  provider->AddProvider<SceneLightView>();
  provider->SetScene(std::move(scene));
  const auto technique = composer.AddTechnique<Renderer>();
  auto& view = composer.GetTechnique(technique)->CreateGraphOutputView();
  const RenderViewFamily eyes{{RenderViewData{.id = 1, .resolution = {size, size}},
                               RenderViewData{.id = 2, .resolution = {size, size}}}};
  view.SetViewFamily(eyes);
  view.SetRenderFeature<UnlitRenderFeature>(provider, materials);

  auto& wireView = composer.GetTechnique(technique)->CreateGraphOutputView();
  wireView.SetViewFamily(RenderViewFamily{{RenderViewData{.id = 2, .resolution = {size, size}}}});
  wireView.SetRenderFeature<WireframeRenderFeature>(provider);

  auto& forwardView = composer.GetTechnique(technique)->CreateGraphOutputView();
  forwardView.SetViewFamily(eyes);
  forwardView.SetRenderFeature<ForwardRenderFeature>(provider, materials);

  ImageHandle rendered{}, wireframe{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    struct Readback { RenderGraphResource color, edges; };
    const auto color = view.GetResult().outputs.at(UnlitRenderFeature::ColorOutput).front().image;
    const auto edges = wireView.GetResult().outputs.at(WireframeRenderFeature::ColorOutput).front().image;
    context.graph.AddPass<Readback>("Readback Unlit material",
        [color, edges, &view, &forwardView](RenderGraph::Builder& builder, Readback& pass)
        {
          pass.color = builder.Read(color);
          pass.edges = builder.Read(edges);
          builder.Read(view.GetResult().outputs.at(UnlitRenderFeature::ColorOutput).at(1).image);
          for (const auto& eye : forwardView.GetResult().outputs.at(ForwardRenderFeature::ColorOutput))
            builder.Read(eye.image);
          builder.SetSideEffect();
        },
        [&](const Readback& pass, FrameGraphPassResources& resources,
            RenderGraphExecutePassContext&)
        {
          rendered = resources.get<RenderGraphImage>(pass.color).handle;
          wireframe = resources.get<RenderGraphImage>(pass.edges).handle;
        });
  });
  composer.Compile();

  auto resolver = ResourceResolver::Acquire(gpu);
  const auto pixel = [&](std::uint32_t x)
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    do
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
    Check(!resolver->GetStatistics().pending, "Multi-view material upload timed out");
    gpu.WaitIdle();
    Check(bool(rendered), "Unlit feature did not produce an output image");
    const auto pixels = gpu.ReadImage(rendered);
    Check(pixels.size() == size * size * 4, "Expected an RGBA8 output image");
    const auto index = (size / 2 * size + x) * 4;
    return std::array{std::to_integer<unsigned>(pixels[index]),
                      std::to_integer<unsigned>(pixels[index + 1]),
                      std::to_integer<unsigned>(pixels[index + 2]),
                      std::to_integer<unsigned>(pixels[index + 3])};
  };
  Check(pixel(50) == std::array{255u, 0u, 0u, 255u}, "Expected opaque red graph material");
  const auto shared = resolver->GetStatistics();
  Check(shared.textureUploads == 3 && shared.bindlessUsage.sampledImages == 3,
        "The two features and eyes should share the color texture and both distinct fallback pixels");
  const auto textured = pixel(18);
  const auto near = [&textured](std::array<int, 3> expected)
  {
    for (std::size_t channel = 0; channel < expected.size(); ++channel)
      if (std::abs(int(textured[channel]) - expected[channel]) > 1)
        return false;
    return true;
  };
  Check(near({64, 128, 192}) && textured[3] == 255u,
        "Expected Unlit to sample a generated mip and encode to sRGB, got (" +
            std::to_string(textured[0]) + ", " + std::to_string(textured[1]) + ", " +
            std::to_string(textured[2]) + ", " + std::to_string(textured[3]) + ")");
  Check(pixel(32) == std::array{0u, 0u, 255u, 255u}, "Expected an untextured blue material");
  paint->SetParameter("Color", Vec3(0, 1, 0));
  Check(pixel(50) == std::array{0u, 255u, 0u, 255u}, "Expected green after changing the instance");
  texturedMaterial.SetParameter("BaseColor", Vec3(0, 1, 0));
  const auto tinted = pixel(18);
  Check(tinted[0] == 0 && std::abs(int(tinted[1]) - 128) <= 1 && tinted[2] == 0 && tinted[3] == 255,
        "Unlit render did not pick up the converted material's source tint");
  const auto originalTexture = texturedMaterial.GetTexture("baseColor");
  texturedMaterial.RemoveTexture("baseColor");
  Check(pixel(18) == std::array{0u, 255u, 0u, 255u}, "Unlit did not use the neutral texture fallback");
  texturedMaterial.SetTexture("baseColor", originalTexture);
  Check(pixel(18) == tinted, "Unlit did not bind the replacement texture");
  Check(!view.NeedsRebuild(), "Changing a material parameter invalidated the pipeline");
  Check(converted == materials->GetUnlitMaterialInstance(texturedMaterial) &&
        texturedMaterial.ResolveGraph()->shadingModel == "lighthouse.cook_torrance",
        "Rendering changed the source material or regenerated its Unlit instance");
  const auto wirePixels = gpu.ReadImage(wireframe);
  Check(wirePixels.size() == size * size * 4, "Wireframe did not produce an RGBA8 image");
  bool foundEdge = false;
  for (std::size_t offset = 0; offset < wirePixels.size(); offset += 4)
    foundEdge |= std::to_integer<unsigned>(wirePixels[offset + 2]) > 230;
  Check(foundEdge, "Wireframe did not draw the mesh with its own shader");
}
void RunImportedStereo(std::unique_ptr<IRenderDevice> device, const std::filesystem::path& asset)
{
  auto scene = Resource::LoadScene(asset,
      SceneLoadOptions{.textureOptions = TextureLoadOptions{.maxResolution = 64}}).GetDefaultScene();
  auto light = scene.CreateEntity("Regression light");
  light.Add<Transform>();
  light.Add<Light>().intensity = 1.0f;
  const auto drawCount = scene.Registry().view<MeshRender>().size();

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto provider = std::make_shared<SceneProvider>(gpu);
  provider->AddProvider<SceneMeshView>();
  provider->AddProvider<SceneLightView>();
  provider->SetScene(std::move(scene));
  const auto rendererHandle = composer.AddTechnique<Renderer>();
  auto& renderer = *composer.GetTechnique(rendererHandle);
  const auto family = RenderViewFamily{{
      {.id = 1, .resolution = {32, 32}}, {.id = 2, .resolution = {32, 32}}}};
  auto& unlit = renderer.CreateGraphOutputView();
  unlit.SetViewFamily(family);
  unlit.SetRenderFeature<UnlitRenderFeature>(provider);
  auto& forward = renderer.CreateGraphOutputView();
  forward.SetViewFamily(family);
  forward.SetRenderFeature<ForwardRenderFeature>(provider);
  std::uint32_t outputCount = 0;
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    context.graph.AddPass<int>("Consume both stereo outputs",
        [&](RenderGraph::Builder& builder, int&)
        {
          for (const auto& image : unlit.GetResult().outputs.at(UnlitRenderFeature::ColorOutput))
            builder.Read(image.image);
          for (const auto& image : forward.GetResult().outputs.at(ForwardRenderFeature::ColorOutput))
            builder.Read(image.image);
          builder.SetSideEffect();
        },
        [&](int, FrameGraphPassResources&, RenderGraphExecutePassContext&) { outputCount += 4; });
  });
  auto resolver = ResourceResolver::Acquire(gpu);
  composer.Compile();
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
  do
  {
    composer.Render();
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
  const auto statistics = resolver->GetStatistics();
  Check(statistics.pending == 0 && statistics.failures == 0 && statistics.textureUploads != 0 &&
        statistics.meshUploads != 0 && statistics.bindlessUsage.sampledImages == statistics.textureUploads &&
        outputCount >= 4 && !unlit.NeedsRebuild() && !forward.NeedsRebuild(), "Imported stereo rendering failed");
  std::cout << drawCount << " draw primitives, " << outputCount << " stereo pass outputs, "
            << statistics.textureUploads << " shared texture uploads, "
            << statistics.materialUploads << " material uploads, "
            << statistics.meshUploads << " mesh uploads, "
            << statistics.bindlessUsage.sampledImages << '/' << statistics.bindlessCapacity.sampledImages
            << " bindless image slots, " << statistics.bindlessUsage.samplers << '/'
            << statistics.bindlessCapacity.samplers << " sampler slots\n";
}

void RunForward(std::unique_ptr<IRenderDevice> device)
{
  const auto paint = [](std::string_view model, std::string_view outputs)
  {
    auto yaml = "version: 1\nid: test." + std::string(model) + "\nname: Test Paint\n"
        "domain: lighthouse.surface\nshadingType: lighthouse.lit\nshadingModel: " + std::string(model) +
        "\noutputs:\n" + std::string(outputs);
    return MaterialResource::FromGraph(Graph::ParseMaterialYaml(YAML::Load(yaml))).Instantiate();
  };
  auto lambert = MaterialResource::FromGraph(Graph::ParseMaterialYaml(YAML::Load(R"(
version: 1
id: test.lambert
name: Lambert Paint
domain: lighthouse.surface
shadingType: lighthouse.lit
shadingModel: lighthouse.lambert
parameters:
  Tint: {type: float3, default: [1, 0, 0]}
outputs:
  Color: {parameter: Tint}
)"))).Instantiate();
  const auto phong = paint("lighthouse.phong",
      "  DiffuseColor: {value: [0, 0, 0]}\n  SpecularColor: {value: [0, 0.5, 0]}\n");
  const auto path = std::filesystem::temp_directory_path() /
      ("lighthouse-cook-torrance-draw-" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".gltf");
  struct RemoveFixture
  {
    std::filesystem::path path;
    ~RemoveFixture() { std::error_code error; std::filesystem::remove(path, error); }
  } cleanup{path};
  std::ofstream(path) << R"({
    "asset":{"version":"2.0"},
    "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1],
                  "metallicFactor":1,"roughnessFactor":0.7}}]
  })";
  auto cookTorrance = Resource::LoadScene(path).GetMaterials().at(0);

  Mesh3D quad;
  quad.vertices = {{{-.24f, -.5f, .5f}, {0, 0, 1}, {0, 0}},
                   {{.24f, -.5f, .5f}, {0, 0, 1}, {1, 0}},
                   {{.24f, .5f, .5f}, {0, 0, 1}, {1, 1}},
                   {{-.24f, .5f, .5f}, {0, 0, 1}, {0, 1}}};
  quad.indices = {0, 1, 2, 0, 2, 3};
  auto mesh = ModelResource::FromData(quad);
  for (auto& vertex : quad.vertices)
    if (vertex.position.x > 0)
      vertex.normal = Vec3(1.0f, 0.0f, 0.0f);
  const auto smoothMesh = ModelResource::FromData(std::move(quad));
  Scene scene("Forward materials");
  const auto addObject = [&](const char* name, float x, MaterialHandle material, const ModelHandle& model)
  {
    auto entity = scene.CreateEntity(name);
    entity.Add<Transform>().SetPos({x, 0, 0});
    entity.Add<MeshRender>(model, material);
  };
  addObject("Lambert", -.6f, lambert, smoothMesh);
  addObject("Ignored unlit", 0, MaterialResource::FromData(), mesh);
  addObject("Phong", 0, phong, mesh);
  addObject("Cook-Torrance", .6f, cookTorrance, mesh);
  auto light = scene.CreateEntity("Key light");
  light.Add<Transform>();
  light.Add<Light>().intensity = 1.5f;
  scene.CreateEntity("Disabled light").Add<Light>().enabled = false;

  RenderGraphComposer composer(std::move(device));
  auto& gpu = *composer.GetRenderDevice();
  auto provider = std::make_shared<SceneProvider>(gpu);
  provider->AddProvider<SceneMeshView>();
  provider->SetScene(scene);
  provider->AddProvider<SceneLightView>();

  const auto technique = composer.AddTechnique<Renderer>();
  auto& view = composer.GetTechnique(technique)->CreateGraphOutputView();
  view.SetViewFamily({{RenderViewData{.id = 1, .cameraPosition = {0, 0, 2}, .resolution = {size, size}}}});
  view.SetRenderFeature<ForwardRenderFeature>(provider);
  ImageHandle rendered{};
  composer.AddLambdaTechnique([&](TechniqueBuildContext& context)
  {
    const auto color = view.GetResult().outputs.at(ForwardRenderFeature::ColorOutput).front().image;
    context.graph.AddPass<RenderGraphResource>("Readback Forward materials",
        [color](RenderGraph::Builder& builder, RenderGraphResource& image)
        {
          image = builder.Read(color);
          builder.SetSideEffect();
        },
        [&](RenderGraphResource image, FrameGraphPassResources& resources, RenderGraphExecutePassContext&)
        {
          rendered = resources.get<RenderGraphImage>(image).handle;
        });
  });
  auto resolver = ResourceResolver::Acquire(gpu);
  const auto renderFrame = [&]
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do
    {
      composer.Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (resolver->GetStatistics().pending && std::chrono::steady_clock::now() < deadline);
    Check(resolver->GetStatistics().pending == 0, "Forward material upload timed out");
  };
  const auto render = [&]
  {
    composer.Compile();
    renderFrame();
    gpu.WaitIdle();
    return gpu.ReadImage(rendered);
  };
  const auto lit = render();
  const auto channel = [](const auto& pixels, std::size_t x, std::size_t component)
  {
    return std::to_integer<unsigned>(pixels.at((size / 2 * size + x) * 4 + component));
  };
  Check(channel(lit, 13, 0) > 40 && channel(lit, 13, 1) < 10, "Lambert did not shade the red object");
  Check(channel(lit, 8, 0) > channel(lit, 18, 0) + 20, "Forward did not interpolate the Lambert vertex normals");
  Check(channel(lit, 32, 1) > 40 && channel(lit, 32, 0) < 10, "Phong did not produce the green highlight");
  Check(channel(lit, 51, 2) > 40 && channel(lit, 51, 0) < 10, "Cook–Torrance did not shade the blue metal");

  lambert.SetParameter("Tint", Vec3(0, 1, 0));
  renderFrame();
  gpu.WaitIdle();
  const auto updated = gpu.ReadImage(rendered);
  Check(channel(updated, 13, 1) > 40 && channel(updated, 13, 0) < 10 && !view.NeedsRebuild(),
        "Forward should update a material instance without rebuilding the graph");

  const auto packedSample = [&](std::byte green, std::byte blue)
  {
    const auto texture = TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
        {std::byte{0}, green, blue, std::byte{255}}));
    cookTorrance.SetTexture("metallicTexture", texture);
    cookTorrance.SetTexture("roughnessTexture", texture);
    renderFrame();
    gpu.WaitIdle();
    return gpu.ReadImage(rendered);
  };
  const auto rough = packedSample(std::byte{255}, std::byte{255});
  Check(channel(rough, 51, 2) == channel(lit, 51, 2),
        "The red channel should not affect either packed factor");
  const auto smooth = packedSample(std::byte{128}, std::byte{255});
  Check(std::abs(int(channel(smooth, 51, 2)) - int(channel(rough, 51, 2))) > 5,
        "The packed green channel did not affect roughness");
  const auto dielectric = packedSample(std::byte{128}, std::byte{0});
  Check(channel(dielectric, 51, 0) > channel(smooth, 51, 0) + 5 && !view.NeedsRebuild(),
        "The packed blue channel did not affect metallic without a rebuild");

  const auto normalTexture = TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
      {std::byte{255}, std::byte{128}, std::byte{128}, std::byte{255}}));
  cookTorrance.SetTexture("normalTexture", normalTexture);
  renderFrame();
  gpu.WaitIdle();
  const auto mapped = gpu.ReadImage(rendered);
  Check(channel(mapped, 51, 2) < channel(dielectric, 51, 2) && !view.NeedsRebuild(),
        "A grazing normal map should reduce direct lighting without a rebuild");

  scene.Registry().get<Light>(light.ID()).enabled = false;
  provider->SetScene(scene);
  const auto dark = render();
  Check(channel(dark, 13, 0) == 0 && channel(dark, 32, 1) == 0 && channel(dark, 51, 2) == 0,
        "Forward materials should be dark with no enabled lights");
  cookTorrance.SetParameter("Emissive", Vec3(1, 1, 1));
  cookTorrance.SetTexture("emissiveTexture", TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA8,
      {std::byte{0}, std::byte{128}, std::byte{0}, std::byte{255}})));
  renderFrame();
  gpu.WaitIdle();
  const auto emissive = gpu.ReadImage(rendered);
  Check(channel(emissive, 51, 1) > 50 && channel(emissive, 51, 0) == 0 && !view.NeedsRebuild(),
        "Emission must use the texture and remain visible with no enabled lights");
}

}

int main(int argc, char** argv)
try
{
  const auto name = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
  std::unique_ptr<Lighthouse::IGraphicsBackend> backend;
#ifdef LIGHTHOUSE_TEST_OPENGL
  if (name == "OpenGL")
    backend = std::make_unique<Lighthouse::OpenGLBackend>();
#endif
#ifdef LIGHTHOUSE_TEST_VULKAN
  if (name == "Vulkan")
    backend = std::make_unique<Lighthouse::VulkanBackend>();
#endif
  Check(bool(backend), "Requested graphics backend was not compiled");
  std::string diagnostic;
  if (!backend->Initialize(diagnostic))
    throw std::runtime_error(diagnostic);
  auto device = backend->CreateDevice({.applicationName = "Lighthouse graph material test",
      .queues = {{.capabilities = Lighthouse::RenderQueueCapability::Graphics |
                                  Lighthouse::RenderQueueCapability::Transfer,
                  .minCount = 1}}});
  const auto mode = argc > 2 ? std::string_view(argv[2]) : std::string_view{};
  if (mode == "ResourcePrimitives")
    RunResourcePrimitives(*device, name == "Vulkan");
  else if (mode == "RejectExtended")
  {
    RenderGraphComposer composer(std::move(device));
    auto handle = composer.AddTechnique<Renderer>();
    composer.GetTechnique(handle)->CreateGraphOutputView();
    bool rejected = false;
    try { composer.Compile(); }
    catch (const std::runtime_error& error)
    {
      rejected = std::string_view(error.what()).find("requires a Vulkan device with bindless descriptor indexing") !=
          std::string_view::npos;
    }
    Check(rejected, "Expected an actionable Extended error for a device without bindless rendering");
  }
  else if (mode == "TextureResolver")
    RunTextureResolver(std::move(device));
  else if (mode == "ImportedStereo" && argc > 3)
    RunImportedStereo(std::move(device), argv[3]);
  else if (mode == "Forward")
    RunForward(std::move(device));
  else
    Run(std::move(device));
  device.reset();
  backend->Shutdown();
  return 0;
}
catch (const std::exception& error)
{
  std::cerr << error.what() << '\n';
  return 1;
}
