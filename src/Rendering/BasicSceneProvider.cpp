#include <Lighthouse/Extended/World/Entity/XRCameraComponent.hpp>
#include <Lighthouse/Engine/Assets/GLTFAccessorReader.hpp>
#include <Lighthouse/Extended/World/Entity/CameraComponent.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Light.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>
#include <Lighthouse/Extended/Rendering/Feature/Scene/BasicSceneProvider.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialModule.hpp>
#include "Resources/GpuMaterialStorage.hpp"
#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstring>

#include <condition_variable>
#include <deque>
#include <limits>
#include <numeric>
#include <thread>
#include <tuple>

namespace Lighthouse
{
struct MeshPageStorage
{
  explicit MeshPageStorage(IRenderDevice& renderDevice) : device(renderDevice) {}
  ~MeshPageStorage()
  {
    for (const auto& buffer : buffers)
      if (buffer.handle)
        device.DestroyBuffer(buffer.handle);
  }

  struct Allocation
  {
    BufferHandle handle;
    ImportedRenderGraphBuffer::Desc desc;
  };

  enum Slot { Instances, Transforms, Count };

  void Upload(Slot slot, std::span<const std::byte> data, BufferUsage usage)
  {
    buffers[slot] = {device.CreateBuffer({.size = data.size(), .usage = usage,
                                          .initialData = data,
                                          .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}}),
                     {data.size(), usage}};
  }

  RenderGraphResource Import(RenderGraph& graph, Slot slot, const char* name) const
  {
    const auto& buffer = buffers[slot];
    return graph.Import(name, buffer.desc, ImportedRenderGraphBuffer{buffer.handle});
  }

  IRenderDevice& device;
  std::array<Allocation, Count> buffers{};
  mutable std::vector<MeshPage::Draw> draws;
  std::vector<EntityID> entities;
  mutable std::vector<std::uint64_t> materialRevisions;
  mutable std::vector<Mat4> transforms;
};


namespace
{

namespace Graph = Extended::Materials;
MaterialAsset LegacyAsset(const MaterialHandle& material)
{
  if (material)
  {
    const auto source = material.GetSource();
    if (const auto* gltf = std::get_if<GLTFMaterial>(&source))
      return gltf->asset->materials.at(gltf->material);
    if (const auto* owned = std::get_if<OwnedMaterial>(&source))
      return owned->data;
  }
  return {};
}

TextureHandle BaseColorTexture(const MaterialHandle& material)
{
  if (material)
  {
    const auto& bindings = material.GetTextures();
    if (const auto entry = bindings.find("baseColor"); entry != bindings.end())
      return entry->second;
  }
  return {};
}


using MaterialKey = std::pair<std::uint64_t, std::uint64_t>;
using MeshKey = std::pair<std::uint64_t, std::uint64_t>;
using TextureKey = std::tuple<std::uint64_t, std::uint64_t, bool>;
using SamplerKey = std::tuple<SamplerFilter, SamplerFilter, SamplerMipmapFilter, SamplerAddressMode,
                              SamplerAddressMode, SamplerAddressMode, bool, float>;

SamplerKey Key(const SamplerDesc& value)
{
  return {value.minification, value.magnification, value.mipmap, value.addressU, value.addressV, value.addressW,
          value.anisotropy, value.anisotropy ? value.maxAnisotropy : 1.0f};
}

struct UploadDependency
{
  struct Desc {};
  RenderGraphResource id{kInvalidGraphResource};
  void create(const Desc&, void*) {}
  void destroy(const Desc&, void*) {}
  void preRead(const Desc&, std::uint32_t, void*) {}
  void preWrite(const Desc&, std::uint32_t, void*) {}
};
}

std::vector<Vec2> BasicSceneProvider::DecodeTexcoords(const GLTFAsset& asset, const PrimitiveAsset& primitive,
                         std::uint32_t channel, std::size_t count)
{
  std::vector<Vec2> values(count, Vec2(0));
  if (const auto uv = primitive.texcoords.find(channel); uv != primitive.texcoords.end())
  {
    const auto& accessor = asset.accesors.at(uv->second);
    if (accessor.type != AccessorType::Vec2 || accessor.count != values.size())
      throw std::runtime_error("Invalid glTF texture coordinates");
    const auto read = [&]<class T>(float scale)
    {
      const GLTFAccessorReader coordinates(asset, uv->second, sizeof(T) * 2);
      for (std::size_t i = 0; i < values.size(); ++i)
      {
        const auto value = coordinates.Read<std::array<T, 2>>(i);
        values[i] = Vec2(value[0], value[1]) * scale;
      }
    };
    switch (accessor.componentType)
    {
    case AccessorComponentType::float32: read.operator()<float>(1); break;
    case AccessorComponentType::uint8: read.operator()<std::uint8_t>(1.f / 255); break;
    case AccessorComponentType::uint16: read.operator()<std::uint16_t>(1.f / 65535); break;
    default: throw std::runtime_error("Invalid glTF texture coordinate component type");
    }
  }

  return values;
}

Mesh3D BasicSceneProvider::DecodeModel(const ModelHandle& handle, std::uint32_t texCoord)
{
  const auto source = handle.GetSource();
  if (const auto* owned = std::get_if<OwnedModel>(&source))
    return *owned->mesh;

  const auto& gltf = std::get<GLTFModel>(source);
  const auto& asset = *gltf.asset;
  const auto& primitive = asset.primitives.at(gltf.primitive);
  const auto& position = asset.accesors.at(primitive.position);
  if (position.type != AccessorType::Vec3 ||
      position.componentType != AccessorComponentType::float32)
    throw std::runtime_error("Mesh resolution requires float VEC3 positions");

  const GLTFAccessorReader positions(asset, primitive.position, sizeof(float) * 3);
  Mesh3D mesh;
  mesh.vertices.resize(position.count);
  for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
  {
    const auto p = positions.Read<std::array<float, 3>>(i);
    mesh.vertices[i].position = {p[0], p[1], p[2]};
  }

  if (primitive.normal != UINT32_MAX)
  {
    const auto& normal = asset.accesors.at(primitive.normal);
    if (normal.type == AccessorType::Vec3 && normal.componentType == AccessorComponentType::float32 &&
        normal.count == mesh.vertices.size())
    {
      const GLTFAccessorReader normals(asset, primitive.normal, sizeof(float) * 3);
      for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
      {
        const auto value = normals.Read<std::array<float, 3>>(i);
        mesh.vertices[i].normal = {value[0], value[1], value[2]};
      }
    }
  }
  const auto uv = DecodeTexcoords(asset, primitive, texCoord, mesh.vertices.size());
  for (std::size_t i = 0; i < uv.size(); ++i)
    mesh.vertices[i].uv = uv[i];

  if (primitive.indices)
  {
    const auto& index = asset.accesors.at(*primitive.indices);
    if (index.type != AccessorType::Scalar)
      throw std::runtime_error("Invalid glTF mesh index type");
    const auto read = [&]<class T>()
    {
      const GLTFAccessorReader indices(asset, *primitive.indices, sizeof(T));
      for (std::size_t i = 0; i < index.count; ++i)
        mesh.indices.push_back(indices.Read<T>(i));
    };
    switch (index.componentType)
    {
    case AccessorComponentType::uint8: read.operator()<std::uint8_t>(); break;
    case AccessorComponentType::uint16: read.operator()<std::uint16_t>(); break;
    case AccessorComponentType::uint32: read.operator()<std::uint32_t>(); break;
    default: throw std::runtime_error("Invalid glTF mesh index component type");
    }
  }
  mesh.ComputeBounds();
  return mesh;
}

struct BasicSceneProvider::State
{
  struct Request
  {
    TextureHandle source;
    bool srgb;
    std::promise<ResolvedTexture> promise;
  };
  struct Decoded
  {
    std::shared_ptr<Request> request;
    ImageData pixels;
  };

  struct MeshRequest
  {
    ModelHandle source;
    std::promise<ResolvedMesh> promise;
  };
  struct DecodedMesh
  {
    std::shared_ptr<MeshRequest> request;
    AABB bounds;
    std::vector<ResolvedMeshVertex> vertices;
    std::vector<std::uint32_t> indices;
  };
  using DecodeRequest = std::variant<std::shared_ptr<Request>, std::shared_ptr<MeshRequest>>;

  struct MaterialRequest
  {
    struct Texture
    {
      std::size_t offset;
      std::shared_future<ResolvedTexture> future;
    };
    MaterialHandle source;
    std::uint64_t revision{};
    std::promise<ResolvedMaterial> promise;
    std::vector<std::byte> bytes;
    std::vector<Texture> textures;
  };

  explicit State(IRenderDevice& d)
      : device(d), table(std::make_unique<BindlessResourceTable>(d,
          RenderBindlessTableDesc{.sampledImages = 1024, .samplers = 64})),
        worker([this](std::stop_token stop) { Decode(stop); })
  {
  }

  ~State()
  {
    worker.request_stop();
    worker.join();
    table.reset();
    for (const auto& resource : resident)
    {
      device.DestroyImageView(resource.imageView);
      device.DestroyImage(resource.image);
    }
    for (const auto& [key, sampler] : samplers)
      device.DestroySampler(sampler);
    const auto failure = std::make_exception_ptr(std::runtime_error("Scene provider shut down"));
    for (auto buffer : meshBuffers)
      device.DestroyBuffer(buffer);
    for (const auto& request : queue)
      std::visit([&](const auto& pending) { pending->promise.set_exception(failure); }, request);
    for (const auto& entry : decoded)
      entry.request->promise.set_exception(failure);
    for (const auto& entry : meshes)
      entry.request->promise.set_exception(failure);
    for (const auto& material : pendingMaterials)
      material->promise.set_exception(failure);
  }

  template<class RequestType>
  void Fail(const std::shared_ptr<RequestType>& request, std::exception_ptr error)
  {
    try { std::rethrow_exception(error); }
    catch (const std::exception& failure) { spdlog::warn("GPU resource resolution failed: {}", failure.what()); }
    catch (...) { spdlog::warn("GPU resource resolution failed"); }
    const std::scoped_lock lock(mutex);
    --statistics.pending;
    ++statistics.failures;
    request->promise.set_exception(std::move(error));
  }

  void DecodeTexture(const std::shared_ptr<Request>& request)
  {
    auto pixels = request->source.Decode();
    if (request->srgb && pixels.format == ImageFormat::RGBA8)
      pixels.format = ImageFormat::RGBA8Srgb;
    const std::scoped_lock lock(mutex);
    decoded.push_back({request, std::move(pixels)});
  }

  void DecodeGeometry(const std::shared_ptr<MeshRequest>& request)
  {
    const auto mesh = DecodeModel(request->source, 0);
    const auto count = mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size();
    if (mesh.topology != PrimitiveTopology::TriangleList || count % 3 || count == 0)
      throw std::invalid_argument("Mesh resolution requires a nonempty triangle list");
    if (mesh.vertices.size() > UINT32_MAX || count > UINT32_MAX)
      throw std::invalid_argument("Mesh exceeds 32-bit draw limits");

    DecodedMesh data{.request = request, .bounds = mesh.bounds};
    const auto index = [&](std::size_t i)
    {
      const auto result = mesh.indices.empty() ? static_cast<std::uint32_t>(i) : mesh.indices[i];
      if (result >= mesh.vertices.size())
        throw std::invalid_argument("Mesh index is out of bounds");
      return result;
    };
    data.indices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
      data.indices.push_back(index(i));

    std::vector<Vec2> secondUV;
    if (const auto source = request->source.GetSource(); std::holds_alternative<GLTFModel>(source))
    {
      const auto& gltf = std::get<GLTFModel>(source);
      secondUV = DecodeTexcoords(*gltf.asset, gltf.asset->primitives.at(gltf.primitive), 1, mesh.vertices.size());
    }
    data.vertices.reserve(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
    {
      const auto& vertex = mesh.vertices[i];
      data.vertices.push_back({vertex.position, vertex.uv, vertex.normal,
                               Vec4(vertex.uv, secondUV.empty() ? Vec2(0) : secondUV[i])});
    }
    const std::scoped_lock lock(mutex);
    meshes.push_back(std::move(data));
  }

  void Decode(std::stop_token stop)
  {
    while (!stop.stop_requested())
    {
      DecodeRequest request;
      {
        std::unique_lock lock(mutex);
        if (!available.wait(lock, stop, [&] { return !queue.empty(); }))
          return;
        request = std::move(queue.front());
        queue.pop_front();
      }

      std::visit([&](const auto& pending)
      {
        try
        {
          if constexpr (std::is_same_v<typename std::decay_t<decltype(pending)>::element_type, Request>)
            DecodeTexture(pending);
          else
            DecodeGeometry(pending);
        }
        catch (...)
        {
          Fail(pending, std::current_exception());
        }
      }, request);
    }
  }

  IRenderDevice& device;
  std::unique_ptr<BindlessResourceTable> table;
  std::mutex mutex;
  std::condition_variable_any available;
  std::deque<DecodeRequest> queue;
  std::deque<DecodedMesh> meshes;
  std::map<MeshKey, std::shared_future<ResolvedMesh>> meshFutures;
  std::vector<BufferHandle> meshBuffers;
  std::deque<Decoded> decoded;
  std::map<TextureKey, std::shared_future<ResolvedTexture>> futures;
  std::map<SamplerKey, SamplerHandle> samplers;
  std::vector<ResolvedTexture> resident;
  std::mutex materialRequests;
  std::map<MaterialKey, std::shared_future<ResolvedMaterial>> materialFutures;
  std::deque<std::shared_ptr<MaterialRequest>> pendingMaterials;
  std::unique_ptr<GpuMaterialStorage> materialStorage;
  Statistics statistics;
  std::jthread worker;
};

BasicSceneProvider::BasicSceneProvider(Scene scene,
    std::shared_ptr<const Graph::MaterialSystem> materials)
    : m_materials(std::move(materials)), m_scene(std::move(scene))
{
  if (!m_materials)
  {
    auto builtins = std::make_shared<Graph::MaterialSystem>();
    builtins->RegisterBuiltins();
    m_materials = std::move(builtins);
  }
}
BasicSceneProvider::~BasicSceneProvider() = default;

void BasicSceneProvider::BuildGraph(TechniqueBuildContext& context)
{
  const auto capabilities = context.device.GetCapabilities();
  if (!capabilities.bindlessResources)
    throw std::runtime_error("BasicSceneProvider requires bindless rendering. Unavailable on " +
                             capabilities.deviceName);
  if (!m_state)
    m_state = std::make_unique<State>(context.device);
  if (&m_state->device != &context.device)
    throw std::logic_error("Scene provider cannot change render devices");
  DiscoverCameras();
  m_uploads = BuildUploadGraph(context.graph);
  PrepareMeshes(context.device);
  for (auto& page : m_pages)
  {
    page.instances = page.storage->Import(context.graph, MeshPageStorage::Instances, "Scene instances");
    page.transforms = page.storage->Import(context.graph, MeshPageStorage::Transforms, "Scene transforms");
  }
  PrepareLights(context.device, context.graph);
}

std::shared_future<ResolvedTexture> BasicSceneProvider::Resolve(TextureHandle texture, bool srgb)
{
  if (!m_state)
    throw std::logic_error("Build the scene provider before resolving resources");
  const auto source = texture.GetSource();
  std::visit([&](const auto& storage)
  {
    if constexpr (requires { storage.colorSpace; })
    {
      if (storage.colorSpace)
        srgb = storage.colorSpace == TextureColorSpace::SRGB;
    }
    else
      srgb = false;
  }, source);

  const TextureKey key{texture.GetID(), texture.GetRevision(), srgb};
  const std::scoped_lock lock(m_state->mutex);
  if (const auto existing = m_state->futures.find(key); existing != m_state->futures.end())
  {
    ++m_state->statistics.cacheHits;
    return existing->second;
  }

  auto request = std::make_shared<State::Request>(State::Request{std::move(texture), srgb, {}});
  auto future = request->promise.get_future().share();
  const auto submitted = m_state->futures.emplace(key, future).first;
  try
  {
    m_state->queue.push_back(std::move(request));
  }
  catch (...)
  {
    m_state->futures.erase(submitted);
    throw;
  }
  ++m_state->statistics.cacheMisses;
  ++m_state->statistics.pending;
  m_state->available.notify_one();
  return future;
}

std::shared_future<ResolvedMesh> BasicSceneProvider::Resolve(ModelHandle model)
{
  if (!m_state)
    throw std::logic_error("Build the scene provider before resolving resources");
  if (!model)
    throw std::invalid_argument("Cannot resolve an empty mesh handle");
  const MeshKey key{model.GetID(), model.GetRevision()};
  const std::scoped_lock lock(m_state->mutex);
  if (const auto existing = m_state->meshFutures.find(key); existing != m_state->meshFutures.end())
  {
    ++m_state->statistics.cacheHits;
    return existing->second;
  }

  auto request = std::make_shared<State::MeshRequest>(
      State::MeshRequest{std::move(model), {}});
  auto future = request->promise.get_future().share();
  const auto cached = m_state->meshFutures.emplace(key, future).first;
  try { m_state->queue.push_back(std::move(request)); }
  catch (...) { m_state->meshFutures.erase(cached); throw; }
  ++m_state->statistics.pending;
  ++m_state->statistics.cacheMisses;
  m_state->available.notify_one();
  return future;
}

std::shared_future<ResolvedMaterial> BasicSceneProvider::Resolve(const MaterialHandle& material)
{
  if (!m_state)
    throw std::logic_error("Build the scene provider before resolving resources");
  const MaterialKey key{material.GetID(), material.GetRevision()};
  const std::scoped_lock requests(m_state->materialRequests);
  if (const auto existing = m_state->materialFutures.find(key); existing != m_state->materialFutures.end())
  {
    const std::scoped_lock lock(m_state->mutex);
    ++m_state->statistics.cacheHits;
    return existing->second;
  }

  auto request = std::make_shared<State::MaterialRequest>();
  request->source = material;
  request->revision = key.second;
  auto future = request->promise.get_future().share();
  m_state->materialFutures.emplace(key, future);
  std::erase_if(m_state->materialFutures, [key](const auto& entry)
  {
    return entry.first.first == key.first && entry.first.second < key.second;
  });
  {
    const std::scoped_lock lock(m_state->mutex);
    ++m_state->statistics.cacheMisses;
    ++m_state->statistics.pending;
  }

  try
  {
    const auto instance = material.GetGraphInstance();
    if (!instance)
      throw std::invalid_argument("GPU material resolution requires a graph material instance");
    const auto& graph = *instance->GetMaterial();
    const Graph::MaterialGpuLayout layout{graph.parameters.size(), graph.textureParameters.size()};
    request->bytes.resize(layout.GetSize());
    std::size_t slot = 0;
    for (const auto& [name, definition] : graph.parameters)
    {
      const auto values = std::visit([](const auto& value)
      {
        std::array<float, 4> result{};
        if constexpr (std::is_same_v<std::decay_t<decltype(value)>, float>)
          result[0] = value;
        else
          for (int i = 0; i < value.length(); ++i)
            result[i] = value[i];
        return result;
      }, instance->Get(name));
      std::memcpy(request->bytes.data() + slot++ * layout.slotBytes, values.data(), sizeof(values));
    }

    std::size_t index = 0;
    for (const auto& [name, definition] : graph.textureParameters)
    {
      const auto coordinates = material.GetTextureCoordinates(name).value_or(MaterialTextureCoordinates{});
      const auto transform = coordinates.transform.value_or(MaterialTextureTransform{});
      const auto channel = transform.channel.value_or(coordinates.channel);
      const auto c = std::cos(transform.rotation);
      const auto s = std::sin(transform.rotation);
      const std::array rows{c * transform.scale.x, -s * transform.scale.y, transform.offset.x, float(channel == 1),
                            s * transform.scale.x, c * transform.scale.y, transform.offset.y, 0.0f};
      const auto offset = layout.TextureSlot(index++) * layout.slotBytes;
      std::memcpy(request->bytes.data() + offset + layout.slotBytes, rows.data(), sizeof(rows));
      request->textures.push_back({offset,
          Resolve(material.ResolveTextureParameter(name), name == "baseColor" || name == "emissiveTexture")});
    }
    const std::scoped_lock lock(m_state->mutex);
    m_state->pendingMaterials.push_back(request);
  }
  catch (...)
  {
    m_state->Fail(request, std::current_exception());
  }
  return future;
}

BasicSceneProvider::Statistics BasicSceneProvider::GetStatistics() const
{
  if (!m_state)
    return {};
  Statistics statistics;
  {
    const std::scoped_lock lock(m_state->mutex);
    statistics = m_state->statistics;
  }
  statistics.bindlessUsage = m_state->table->GetUsage();
  statistics.bindlessCapacity = m_state->table->GetCapacity();
  return statistics;
}

BindlessResourceTable& BasicSceneProvider::GetTable() const
{
  return *m_state->table;
}

RenderGraphResource BasicSceneProvider::BuildUploadGraph(RenderGraph& graph)
{
  auto resource = graph.Import("GPU asset uploads", UploadDependency::Desc{}, UploadDependency{});
  const auto& pass = graph.AddPass<RenderGraphResource>("Upload resolved resources",
      [resource](RenderGraph::Builder& builder, auto& data)
      {
        data = builder.Write(resource);
        builder.SetSideEffect();
      },
      [owner = shared_from_this()](auto, FrameGraphPassResources&, RenderGraphExecutePassContext& context)
      {
        owner->RecordUploads(context);
        owner->RecordMaterialUploads(context);
        owner->RecordMeshUploads(context);
      });
  return pass;
}

void BasicSceneProvider::RecordUploads(RenderGraphExecutePassContext& context)
{
  struct Upload
  {
    std::shared_ptr<State::Request> request;
    ResolvedTexture target;
    BufferHandle staging;
  };
  struct Batch
  {
    std::vector<Upload> uploads;
    bool submitted{};
  };
  auto batch = std::make_shared<Batch>();
  constexpr std::size_t maxUploadsPerFrame = 8;
  batch->uploads.reserve(maxUploadsPerFrame);
  context.afterSubmit = [batch] { batch->submitted = true; };
  context.Defer([owner = shared_from_this(), batch]
  {
    auto& state = *owner->m_state;
    for (auto& upload : batch->uploads)
    {
      state.device.DestroyBuffer(upload.staging);
      try
      {
        if (!batch->submitted)
          throw std::runtime_error("Texture upload graph was not submitted");
        const auto desc = upload.request->source.GetSampler();
        const auto key = Key(desc);
        auto sampler = state.samplers.find(key);
        if (sampler == state.samplers.end())
        {
          const auto handle = state.device.CreateSampler(desc);
          try { sampler = state.samplers.emplace(key, handle).first; }
          catch (...) { state.device.DestroySampler(handle); throw; }
        }
        auto& texture = upload.target;
        texture.sampler = sampler->second;
        texture.samplerIndex = state.table->RegisterSampler(texture.sampler);
        state.resident.push_back(texture);
        try { texture.imageIndex = state.table->RegisterSampledImage(texture.imageView); }
        catch (...) { state.resident.pop_back(); throw; }
        const std::scoped_lock lock(state.mutex);
        --state.statistics.pending;
        ++state.statistics.textureUploads;
        upload.request->promise.set_value(texture);
      }
      catch (...)
      {
        state.device.DestroyImageView(upload.target.imageView);
        state.device.DestroyImage(upload.target.image);
        state.Fail(upload.request, std::current_exception());
      }
    }
  });

  auto& device = m_state->device;
  for (std::size_t i = 0; i < maxUploadsPerFrame; ++i)
  {
    std::optional<State::Decoded> decoded;
    {
      const std::scoped_lock lock(m_state->mutex);
      if (m_state->decoded.empty())
        break;
      decoded.emplace(std::move(m_state->decoded.front()));
      m_state->decoded.pop_front();
    }
    Upload upload{.request = decoded->request};
    bool recording = false;
    try
    {
      auto desc = decoded->pixels.ToImageDesc(ImageUsage::Sampled | ImageUsage::TransferDestination |
                                             ImageUsage::TransferSource);
      if (desc.type != ImageType::Image2D)
        throw std::invalid_argument("BasicSceneProvider requires a 2D texture");
      std::vector<std::byte> bytes;
      std::vector<BufferImageCopyRegion> copies;
      const auto alignment = std::lcm(std::size_t{4}, ImageData::BytesPerPixel(desc.format));
      for (const auto pixels : desc.initialMips)
      {
        const auto offset = (bytes.size() + alignment - 1) / alignment * alignment;
        copies.push_back({offset, static_cast<std::uint32_t>(copies.size())});
        bytes.resize(offset);
        bytes.insert(bytes.end(), pixels.begin(), pixels.end());
      }
      desc.initialMips.clear();
      upload.staging = device.CreateBuffer({.size = bytes.size(), .usage = BufferUsage::TransferSrc,
          .initialData = bytes, .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
      auto& texture = upload.target;
      texture.image = device.CreateImage(desc);
      texture.imageView = device.CreateImageView({.image = texture.image, .mipLevelCount = desc.mipLevels});
      texture.extent = {desc.width, desc.height};
      texture.format = desc.format;
      texture.mipLevels = desc.mipLevels;
      batch->uploads.push_back(upload);
      recording = true;
      auto layout = device.GetImageLayout(texture.image);
      TransitionImage(*context.commandList, texture.image, layout, ImageLayout::TransferDestination,
                      {.mipLevelCount = desc.mipLevels});
      for (const auto& copy : copies)
        context.commandList->CopyBufferToImage(upload.staging, texture.image, copy);
      if (decoded->pixels.generateMipmaps && desc.mipLevels > 1)
        context.commandList->GenMipMaps({.image = texture.image, .oldLayout = layout});
      else
        TransitionImage(*context.commandList, texture.image, layout, ImageLayout::ShaderReadOnly,
                        {.mipLevelCount = desc.mipLevels});
    }
    catch (...)
    {
      // If recording started, the graph must discard this command list before
      // destroying resources already mentioned by its commands.
      if (recording)
        throw;
      if (upload.target.imageView) device.DestroyImageView(upload.target.imageView);
      if (upload.target.image) device.DestroyImage(upload.target.image);
      if (upload.staging) device.DestroyBuffer(upload.staging);
      m_state->Fail(upload.request, std::current_exception());
    }
  }
}

void BasicSceneProvider::RecordMaterialUploads(RenderGraphExecutePassContext& context)
{
  std::vector<std::shared_ptr<State::MaterialRequest>> ready;
  {
    const std::scoped_lock lock(m_state->mutex);
    for (auto it = m_state->pendingMaterials.begin(); it != m_state->pendingMaterials.end();)
    {
      const auto& request = *it;
      if (std::ranges::all_of(request->textures, [](const auto& texture)
          { return texture.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }))
      {
        ready.push_back(request);
        it = m_state->pendingMaterials.erase(it);
      }
      else
        ++it;
      if (ready.size() == 64)
        break;
    }
  }

  if (ready.empty())
    return;
  struct Transfer
  {
    std::shared_ptr<State::MaterialRequest> request;
    GpuMaterialStorage::Upload data;
    ResolvedMaterial material;
  };
  struct Batch
  {
    std::vector<Transfer> transfers;
    bool submitted{};
  };
  auto batch = std::make_shared<Batch>();
  batch->transfers.reserve(ready.size());
  context.afterSubmit = [previous = std::move(context.afterSubmit), batch]
  {
    if (previous)
      previous();
    batch->submitted = true;
  };
  context.Defer([owner = shared_from_this(), batch]
  {
    auto& state = *owner->m_state;
    for (auto& transfer : batch->transfers)
    {
      state.device.DestroyBuffer(transfer.data.staging);
      if (!batch->submitted)
      {
        state.Fail(transfer.request,
            std::make_exception_ptr(std::runtime_error("Material upload graph was not submitted")));
        continue;
      }
      if (transfer.request->source.GetRevision() != transfer.request->revision)
      {
        state.Fail(transfer.request, std::make_exception_ptr(std::runtime_error("Material revision was superseded")));
        continue;
      }
      const std::scoped_lock lock(state.mutex);
      --state.statistics.pending;
      ++state.statistics.materialUploads;
      state.statistics.materialStorageBytes = state.materialStorage->GetUsedBytes();
      transfer.request->promise.set_value(std::move(transfer.material));
    }
  });

  for (const auto& request : ready)
  {
    ResolvedMaterial material;
    GpuMaterialStorage::Upload data;
    try
    {
      if (request->source.GetRevision() != request->revision)
        throw std::runtime_error("Material revision was superseded");
      material.textures.reserve(request->textures.size());
      for (const auto& pending : request->textures)
      {
        const auto& texture = pending.future.get();
        const std::array references{texture.imageIndex, texture.samplerIndex, 0u, 0u};
        std::memcpy(request->bytes.data() + pending.offset, references.data(), sizeof(references));
        material.textures.push_back(texture);
      }
      if (!m_state->materialStorage)
        m_state->materialStorage = std::make_unique<GpuMaterialStorage>(m_state->device);
      data = m_state->materialStorage->Prepare(request->bytes);
    }
    catch (...)
    {
      m_state->Fail(request, std::current_exception());
      continue;
    }
    material.buffer = data.destination;
    material.offset = data.offset;
    material.size = data.size;
    material.allocation = data.allocation;
    batch->transfers.push_back({request, data, std::move(material)});
  }

  for (const auto& transfer : batch->transfers)
    m_state->materialStorage->Record(*context.commandList, transfer.data);
}


void BasicSceneProvider::RecordMeshUploads(RenderGraphExecutePassContext& context)
{
  constexpr std::size_t maxMeshes = 16;
  std::vector<State::DecodedMesh> ready;
  ready.reserve(maxMeshes);
  {
    const std::scoped_lock lock(m_state->mutex);
    while (!m_state->meshes.empty() && ready.size() < maxMeshes)
    {
      ready.push_back(std::move(m_state->meshes.front()));
      m_state->meshes.pop_front();
    }
  }

  if (ready.empty())
    return;

  struct Transfer
  {
    BufferHandle staging;
    BufferHandle destination;
    std::size_t bytes;
    PipelineAccess readAccess;
  };
  struct Upload
  {
    std::shared_ptr<State::MeshRequest> request;
    ResolvedMesh mesh;
    std::vector<Transfer> buffers;
  };
  struct Batch
  {
    std::vector<Upload> uploads;
    bool submitted{};
  };
  auto batch = std::make_shared<Batch>();
  batch->uploads.reserve(ready.size());
  context.afterSubmit = [previous = std::move(context.afterSubmit), batch]
  {
    if (previous)
      previous();
    batch->submitted = true;
  };
  context.Defer([owner = shared_from_this(), batch]
  {
    auto& state = *owner->m_state;
    for (auto& upload : batch->uploads)
    {
      for (const auto& transfer : upload.buffers)
        state.device.DestroyBuffer(transfer.staging);
      if (!batch->submitted)
      {
        for (const auto& transfer : upload.buffers)
          state.device.DestroyBuffer(transfer.destination);
        state.Fail(upload.request, std::make_exception_ptr(std::runtime_error("Mesh upload graph was not submitted")));
        continue;
      }
      for (const auto& transfer : upload.buffers)
        state.meshBuffers.push_back(transfer.destination);
      const std::scoped_lock lock(state.mutex);
      --state.statistics.pending;
      ++state.statistics.meshUploads;
      upload.request->promise.set_value(upload.mesh);
    }
  });

  auto& device = m_state->device;
  m_state->meshBuffers.reserve(m_state->meshBuffers.size() + 2 * ready.size());
  for (const auto& data : ready)
  {
    Upload upload{.request = data.request};
    try
    {
      upload.buffers.reserve(2);
      const auto prepare = [&](std::span<const std::byte> bytes, BufferUsage usage, PipelineAccess access)
      {
        const auto staging = device.CreateBuffer({.size = bytes.size(), .usage = BufferUsage::TransferSrc,
            .initialData = bytes, .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
        try
        {
          const auto destination = device.CreateBuffer({.size = bytes.size(),
              .usage = {usage, BufferUsage::TransferDst, BufferUsage::TransferSrc},
              .memory = {.requiredAccess = MemoryAccess::GPURead | MemoryAccess::GPUWrite}});
          upload.buffers.push_back({staging, destination, bytes.size(), access});
          return destination;
        }
        catch (...)
        {
          device.DestroyBuffer(staging);
          throw;
        }
      };

      upload.mesh.vertices = prepare(std::as_bytes(std::span(data.vertices)), BufferUsage::Vertex,
                                      PipelineAccess::VertexAttributeRead);
      upload.mesh.indices = prepare(std::as_bytes(std::span(data.indices)), BufferUsage::Index,
                                     PipelineAccess::IndexRead);
      upload.mesh.vertexCount = static_cast<std::uint32_t>(data.vertices.size());
      upload.mesh.bounds = data.bounds;
      upload.mesh.indexCount = static_cast<std::uint32_t>(data.indices.size());
    }
    catch (...)
    {
      for (const auto& transfer : upload.buffers)
      {
        device.DestroyBuffer(transfer.destination);
        device.DestroyBuffer(transfer.staging);
      }
      m_state->Fail(data.request, std::current_exception());
      continue;
    }
    batch->uploads.push_back(std::move(upload));
  }

  for (const auto& upload : batch->uploads)
    for (const auto& transfer : upload.buffers)
    {
      context.commandList->CopyBuffer(transfer.staging, transfer.destination, 0, 0, transfer.bytes);
      const BufferMemoryBarrier visibility{.buffer = transfer.destination, .size = transfer.bytes,
          .srcStageMask = PipelineStage::Transfer, .srcAccessMask = PipelineAccess::TransferWrite,
          .dstStageMask = PipelineStage::VertexInput, .dstAccessMask = transfer.readAccess};
      context.commandList->PipelineBarrier({.bufferBarriers = std::span(&visibility, 1)});
    }
}


MaterialHandle BasicSceneProvider::LegacyMaterial(const Graph::MaterialSystem& materials, const MaterialHandle& source)
{
  const auto id = source.GetID();
  const auto revision = source.GetRevision();
  if (const auto existing = m_legacy.find(id);
      existing != m_legacy.end() && existing->second.first == revision)
    return existing->second.second;

  const auto legacy = LegacyAsset(source);
  const auto factor = legacy.baseColorFactor;
  auto material = materials.CreateMaterialInstance(
      "lighthouse.unlit.standard", {{"Color", Vec3(factor)}, {"Opacity", factor.a}});
  if (const auto texture = BaseColorTexture(source))
  {
    auto coordinates = source.GetTextureCoordinates("baseColor");
    if (!coordinates && legacy.baseColorTexture)
      coordinates = MaterialTextureCoordinates{.channel = legacy.baseColorTexture->texCoord};
    material.SetTexture("baseColor", texture, coordinates);
  }
  return m_legacy.insert_or_assign(id, std::pair(revision, std::move(material))).first->second.second;
}

void BasicSceneProvider::PrepareMeshes(IRenderDevice& device)
{
  m_pages.clear();
  std::vector<UVec4> instances;
  std::vector<Mat4> transforms;
  auto storage = std::make_shared<MeshPageStorage>(device);
  const auto& registry = m_scene.Registry();
  for (auto entity : registry.view<MeshRender>())
  {
    const auto& component = registry.get<MeshRender>(entity);
    if (!component.visible || !component.mesh)
      continue;

    const Mat4 world = SceneWorldMatrix(registry, entity);

    if (storage->draws.size() == UINT32_MAX)
      throw std::runtime_error("Basic scene provider exceeds 32-bit draw limits");
    const auto record = static_cast<std::uint32_t>(storage->draws.size());
    auto& draw = storage->draws.emplace_back();
    draw.material = component.material;
    draw.geometry = Resolve(component.mesh);
    const auto instance = draw.material.GetGraphInstance();
    if (instance && instance->GetMaterial()->shadingType == "lighthouse.lit")
      draw.preparedMaterial = std::make_shared<std::shared_future<ResolvedMaterial>>(Resolve(draw.material));
    try
    {
      draw.unlitMaterial = m_materials->GetUnlitMaterialInstance(draw.material);
      if (!draw.unlitMaterial.GetGraphInstance())
        draw.unlitMaterial = LegacyMaterial(*m_materials, draw.material);
      draw.preparedUnlitMaterial = draw.unlitMaterial.GetID() == draw.material.GetID() && draw.preparedMaterial
          ? draw.preparedMaterial
          : std::make_shared<std::shared_future<ResolvedMaterial>>(Resolve(draw.unlitMaterial));
    }
    catch (const std::logic_error&)
    {
      draw.unlitPreparationError = std::current_exception();
    }
    catch (const std::runtime_error&)
    {
      draw.unlitPreparationError = std::current_exception();
    }
    storage->entities.push_back(entity);
    storage->materialRevisions.push_back(draw.material.GetRevision());
    instances.emplace_back(record, record, 0, 0);
    transforms.push_back(world);
  }
  if (storage->draws.empty())
    return;
  storage->Upload(MeshPageStorage::Instances, AsBytes(instances), BufferUsage::Storage);
  storage->Upload(MeshPageStorage::Transforms, AsBytes(transforms), BufferUsage::Storage);
  storage->transforms = std::move(transforms);
  m_pages.push_back({.draws = storage->draws, .storage = std::move(storage)});
}

void BasicSceneProvider::DiscoverCameras()
{
  m_cameras.clear();
  const auto discover = [this]<class Camera>()
  {
    const auto cameras = m_scene.Registry().view<Camera>();
    for (const auto entity : cameras)
      for (const auto& entry : cameras.template get<Camera>(entity).EffectiveViews())
        if (auto frame = entry.second.lock(); frame && frame->active)
          m_cameras.push_back(std::move(frame));
  };
  discover.template operator()<CameraComponent>();
  discover.template operator()<XRCameraComponent>();
}

void BasicSceneProvider::PrepareFrame()
{
  DiscoverCameras();
  for (const auto& page : m_pages)
  {
    auto& storage = *page.storage;
    const auto& registry = m_scene.Registry();
    bool transformsChanged = false;
    for (std::size_t i = 0; i < storage.draws.size(); ++i)
    {
      auto& draw = storage.draws[i];
      if (storage.materialRevisions[i] != draw.material.GetRevision())
      {
        if (draw.preparedMaterial)
          *draw.preparedMaterial = Resolve(draw.material);
        if (draw.preparedUnlitMaterial && draw.preparedUnlitMaterial != draw.preparedMaterial)
        {
          if (!draw.material.GetGraphInstance())
            draw.unlitMaterial = LegacyMaterial(*m_materials, draw.material);
          *draw.preparedUnlitMaterial = Resolve(draw.unlitMaterial);
        }
        storage.materialRevisions[i] = draw.material.GetRevision();
      }
      const auto transform = SceneWorldMatrix(registry, storage.entities[i]);
      if (storage.transforms[i] != transform)
      {
        storage.transforms[i] = transform;
        transformsChanged = true;
      }
    }
    if (!transformsChanged)
      continue;
    const auto bytes = AsBytes(storage.transforms);
    const auto handle = storage.buffers[MeshPageStorage::Transforms].handle;
    auto mapped = storage.device.MapMemory(handle);
    std::memcpy(mapped.data(), bytes.data(), bytes.size());
    storage.device.FlushMappedMemoryRange(handle, 0, bytes.size());
    storage.device.UnmapMemory(handle);
  }
}

struct LightStorage
{
  explicit LightStorage(IRenderDevice& device) : device(device) {}
  ~LightStorage()
  {
    if (buffer) device.DestroyBuffer(buffer);
  }

  IRenderDevice& device;
  BufferHandle buffer{};
  ImportedRenderGraphBuffer::Desc desc{};
  std::uint32_t count{};
};

static_assert(sizeof(LightPage::Light) == 64);

void BasicSceneProvider::PrepareLights(IRenderDevice& device, RenderGraph& graph)
{
  std::vector<LightPage::Light> lights;
  const auto& registry = m_scene.Registry();
  for (const auto entity : registry.view<Light>())
  {
    const auto& light = registry.get<Light>(entity);
    if (!light.enabled || light.intensity <= 0 ||
        (light.type != LightType::Directional && light.range <= 0))
      continue;

    const Mat4 world = SceneWorldMatrix(registry, entity);
    if (lights.size() == LightPage::MaxLights)
      throw std::invalid_argument("BasicSceneProvider supports at most " + std::to_string(LightPage::MaxLights) +
                                  " enabled lights");
    auto direction = -Vec3(world[2]);
    const auto length = glm::length(direction);
    direction = length > 0 ? direction / length : Vec3(0, 0, -1);
    lights.push_back({Vec4(Vec3(world[3]), light.range), Vec4(direction, float(light.type)),
        Vec4(light.color * light.intensity, 0),
        {std::cos(glm::radians(light.innerAngle)), std::cos(glm::radians(light.outerAngle)), 0, 0}});
  }

  if (lights.empty())
  {
    m_lights = {};
    return;
  }
  auto storage = std::make_shared<LightStorage>(device);
  const auto bytes = std::as_bytes(std::span(lights));
  storage->desc = {bytes.size(), BufferUsage::Uniform};
  storage->buffer = device.CreateBuffer({
      .size = bytes.size(), .usage = BufferUsage::Uniform, .initialData = bytes});
  storage->count = static_cast<std::uint32_t>(lights.size());
  m_lights = {
      .buffer = graph.Import("Scene lights", storage->desc, ImportedRenderGraphBuffer{storage->buffer}),
      .count = storage->count, .storage = std::move(storage)};
}
}
