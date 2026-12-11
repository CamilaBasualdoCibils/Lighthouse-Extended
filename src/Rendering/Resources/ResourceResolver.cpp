#include <Lighthouse/Extended/Rendering/Resources/ResourceResolver.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialModule.hpp>
#include "GpuMaterialStorage.hpp"
#include <spdlog/spdlog.h>

#include <array>
#include <cmath>
#include <cstring>

#include <condition_variable>
#include <deque>
#include <fstream>
#include <limits>
#include <numeric>
#include <thread>
#include <tuple>

namespace Lighthouse
{
namespace
{
class Accessor
{
public:
  Accessor(const GLTFAsset& asset, std::uint32_t index, std::size_t elementSize)
      : description(asset.accesors.at(index))
  {
    const auto& view = asset.bufferViews.at(description.bufferView).views.at(0);
    const auto& buffer = asset.buffers.at(view.buffer).data;
    if (const auto* raw = std::get_if<BufferAsset::RawData>(&buffer))
    {
      if (view.offset > raw->data.size() || view.size > raw->data.size() - view.offset)
        throw std::runtime_error("Invalid glTF mesh buffer view");
      bytes = std::span(raw->data).subspan(view.offset, view.size);
    }
    else
    {
      const auto& file = std::get<BufferAsset::FileRef>(buffer);
      if (view.offset > file.size || view.size > file.size - view.offset ||
          view.offset > std::numeric_limits<std::streamoff>::max() ||
          view.size > std::numeric_limits<std::streamsize>::max())
        throw std::runtime_error("Invalid glTF mesh file view");
      owned.resize(view.size);
      std::ifstream stream(file.path, std::ios::binary);
      if (!stream.seekg(static_cast<std::streamoff>(view.offset)) ||
          !stream.read(reinterpret_cast<char*>(owned.data()), static_cast<std::streamsize>(owned.size())))
        throw std::runtime_error("Cannot read glTF mesh buffer: " + file.path.string());
      bytes = owned;
    }

    stride = view.byteStride.value_or(elementSize);
    if (description.byteOffset < 0 || stride < elementSize)
      throw std::runtime_error("Invalid glTF mesh accessor");
    const auto offset = static_cast<std::size_t>(description.byteOffset);
    if (offset > view.size || (description.count &&
        (elementSize > view.size - offset ||
         description.count - 1 > (view.size - offset - elementSize) / stride)))
      throw std::runtime_error("glTF mesh accessor exceeds its buffer view");
    bytes = bytes.subspan(offset);
  }

  template<class T> T Read(std::size_t index) const
  {
    T result;
    std::memcpy(&result, bytes.data() + index * stride, sizeof(T));
    return result;
  }

  const AccessorAsset& description;

private:
  std::vector<std::byte> owned;
  std::span<const std::byte> bytes;
  std::size_t stride{};
};

namespace Graph = Extended::Materials;
using MaterialKey = std::pair<std::uint64_t, std::uint64_t>;
using MeshKey = std::tuple<std::uint64_t, std::uint64_t, bool>;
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

std::vector<Vec2> ResourceResolver::DecodeTexcoords(const GLTFAsset& asset, const PrimitiveAsset& primitive,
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
      const Accessor coordinates(asset, uv->second, sizeof(T) * 2);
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

Mesh3D ResourceResolver::DecodeModel(const ModelHandle& handle, std::uint32_t texCoord)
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

  const Accessor positions(asset, primitive.position, sizeof(float) * 3);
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
      const Accessor normals(asset, primitive.normal, sizeof(float) * 3);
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
      const Accessor indices(asset, *primitive.indices, sizeof(T));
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
  return mesh;
}

struct ResourceResolver::State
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
    std::shared_future<ResolvedMesh> base;
    std::promise<ResolvedMesh> promise;
  };
  struct DecodedMesh
  {
    std::shared_ptr<MeshRequest> request;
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
    const auto failure = std::make_exception_ptr(std::runtime_error("Resource resolver shut down"));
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
    if (mesh.vertices.size() > UINT32_MAX || count > UINT32_MAX / (request->base.valid() ? 2 : 1))
      throw std::invalid_argument("Mesh exceeds 32-bit draw limits");

    DecodedMesh data{.request = request};
    const auto index = [&](std::size_t i)
    {
      const auto result = mesh.indices.empty() ? static_cast<std::uint32_t>(i) : mesh.indices[i];
      if (result >= mesh.vertices.size())
        throw std::invalid_argument("Mesh index is out of bounds");
      return result;
    };
    if (request->base.valid())
    {
      data.indices.reserve(count * 2);
      for (std::size_t i = 0; i < count; i += 3)
      {
        const auto a = index(i), b = index(i + 1), c = index(i + 2);
        data.indices.insert(data.indices.end(), {a, b, b, c, c, a});
      }
    }
    else
    {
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

ResourceResolver::ResourceResolver(IRenderDevice& device) : m_state(std::make_unique<State>(device)) {}
ResourceResolver::~ResourceResolver() = default;

std::shared_ptr<ResourceResolver> ResourceResolver::Acquire(IRenderDevice& device)
{
  static std::mutex mutex;
  static std::map<IRenderDevice*, std::weak_ptr<ResourceResolver>> devices;
  const std::scoped_lock lock(mutex);
  std::erase_if(devices, [](const auto& entry) { return entry.second.expired(); });
  auto& entry = devices[&device];
  if (auto existing = entry.lock())
    return existing;
  if (const auto capabilities = device.GetCapabilities(); !capabilities.bindlessResources)
    throw std::runtime_error("Lighthouse Extended requires a Vulkan device with bindless descriptor indexing. "
                             "Bindless rendering is unavailable on " + capabilities.deviceName);
  auto resolver = std::shared_ptr<ResourceResolver>(new ResourceResolver(device));
  entry = resolver;
  return resolver;
}

std::shared_future<ResolvedTexture> ResourceResolver::Resolve(TextureHandle texture, bool srgb)
{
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

std::shared_future<ResolvedMesh> ResourceResolver::Resolve(ModelHandle model, bool wireframe)
{
  if (!model)
    throw std::invalid_argument("Cannot resolve an empty mesh handle");
  const MeshKey key{model.GetID(), model.GetRevision(), wireframe};
  // Queue the underlying triangle geometry first. The wire index upload
  // retains that result and never allocates another vertex or triangle buffer.
  auto base = wireframe ? Resolve(model, false) : std::shared_future<ResolvedMesh>{};
  const std::scoped_lock lock(m_state->mutex);
  if (const auto existing = m_state->meshFutures.find(key); existing != m_state->meshFutures.end())
  {
    ++m_state->statistics.cacheHits;
    return existing->second;
  }

  auto request = std::make_shared<State::MeshRequest>(
      State::MeshRequest{std::move(model), std::move(base), {}});
  auto future = request->promise.get_future().share();
  const auto cached = m_state->meshFutures.emplace(key, future).first;
  try { m_state->queue.push_back(std::move(request)); }
  catch (...) { m_state->meshFutures.erase(cached); throw; }
  ++m_state->statistics.pending;
  ++m_state->statistics.cacheMisses;
  m_state->available.notify_one();
  return future;
}

std::shared_future<ResolvedMaterial> ResourceResolver::Resolve(const MaterialHandle& material)
{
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

ResourceResolver::Statistics ResourceResolver::GetStatistics() const
{
  Statistics statistics;
  {
    const std::scoped_lock lock(m_state->mutex);
    statistics = m_state->statistics;
  }
  statistics.bindlessUsage = m_state->table->GetUsage();
  statistics.bindlessCapacity = m_state->table->GetCapacity();
  return statistics;
}

BindlessResourceTable& ResourceResolver::GetTable() const
{
  return *m_state->table;
}

RenderGraphResource ResourceResolver::BuildUploadGraph(RenderGraph& graph)
{
  if (const auto* previous = graph.Blackboard().try_get<UploadDependency>())
    return previous->id;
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
  graph.Blackboard().add<UploadDependency>(UploadDependency{pass});
  return pass;
}

void ResourceResolver::RecordUploads(RenderGraphExecutePassContext& context)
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
        throw std::invalid_argument("Resource resolver requires a 2D texture");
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

void ResourceResolver::RecordMaterialUploads(RenderGraphExecutePassContext& context)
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


void ResourceResolver::RecordMeshUploads(RenderGraphExecutePassContext& context)
{
  constexpr std::size_t maxMeshes = 16;
  std::vector<State::DecodedMesh> ready;
  ready.reserve(maxMeshes);
  {
    const std::scoped_lock lock(m_state->mutex);
    for (auto it = m_state->meshes.begin(); it != m_state->meshes.end() && ready.size() < maxMeshes;)
    {
      const auto& base = it->request->base;
      if (!base.valid() || base.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
      {
        ready.push_back(std::move(*it));
        it = m_state->meshes.erase(it);
      }
      else
        ++it;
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

      if (data.request->base.valid())
      {
        upload.mesh = data.request->base.get();
        upload.mesh.wireIndices = prepare(std::as_bytes(std::span(data.indices)), BufferUsage::Index,
                                          PipelineAccess::IndexRead);
        upload.mesh.wireIndexCount = static_cast<std::uint32_t>(data.indices.size());
      }
      else
      {
        upload.mesh.vertices = prepare(std::as_bytes(std::span(data.vertices)), BufferUsage::Vertex,
                                        PipelineAccess::VertexAttributeRead);
        upload.mesh.indices = prepare(std::as_bytes(std::span(data.indices)), BufferUsage::Index,
                                       PipelineAccess::IndexRead);
        upload.mesh.vertexCount = static_cast<std::uint32_t>(data.vertices.size());
        upload.mesh.indexCount = static_cast<std::uint32_t>(data.indices.size());
      }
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

}
