#include <Lighthouse/Extended/Rendering/Feature/Scene/IMeshView.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#include <atomic>
#include <cstring>
#include <fstream>
#include <map>
#include <set>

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
      bytes = raw->data;
    else
    {
      const auto& file = std::get<BufferAsset::FileRef>(buffer);
      owned.resize(file.size);
      if (!std::ifstream(file.path, std::ios::binary)
               .read(reinterpret_cast<char*>(owned.data()), owned.size()))
        throw std::runtime_error("Cannot read glTF mesh buffer: " + file.path.string());
      bytes = owned;
    }

    stride = view.byteStride.value_or(elementSize);
    if (description.byteOffset < 0 || view.offset > bytes.size() ||
        view.size > bytes.size() - view.offset || stride < elementSize)
      throw std::runtime_error("Invalid glTF mesh accessor");
    const auto offset = static_cast<std::size_t>(description.byteOffset);
    if (offset > view.size || (description.count &&
        (elementSize > view.size - offset ||
         description.count - 1 > (view.size - offset - elementSize) / stride)))
      throw std::runtime_error("glTF mesh accessor exceeds its buffer view");
    bytes = bytes.subspan(view.offset + offset);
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

Mesh3D ReadMesh(const ModelHandle& handle, std::uint32_t texCoord)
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
    throw std::runtime_error("Unlit requires float VEC3 positions");

  const Accessor positions(asset, primitive.position, sizeof(float) * 3);
  Mesh3D mesh;
  mesh.vertices.resize(position.count);
  for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
  {
    const auto p = positions.Read<std::array<float, 3>>(i);
    mesh.vertices[i].position = {p[0], p[1], p[2]};
  }

  if (const auto uv = primitive.texcoords.find(texCoord); uv != primitive.texcoords.end())
  {
    const auto& accessor = asset.accesors.at(uv->second);
    if (accessor.type != AccessorType::Vec2 || accessor.count != mesh.vertices.size())
      throw std::runtime_error("Invalid glTF texture coordinates");
    const auto read = [&]<class T>(float scale)
    {
      const Accessor coordinates(asset, uv->second, sizeof(T) * 2);
      for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
      {
        const auto value = coordinates.Read<std::array<T, 2>>(i);
        mesh.vertices[i].uv = Vec2(value[0], value[1]) * scale;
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

MaterialAsset ReadMaterial(const MaterialHandle& material)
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
} // namespace

struct MeshPageStorage
{
  explicit MeshPageStorage(IRenderDevice& renderDevice) : device(renderDevice) {}
  ~MeshPageStorage()
  {
    for (const auto& albedo : albedos)
    {
      if (albedo.sampler) device.DestroySampler(albedo.sampler);
      if (albedo.image.viewHandle) device.DestroyImageView(albedo.image.viewHandle);
      if (albedo.image.handle) device.DestroyImage(albedo.image.handle);
    }
    for (const auto& buffer : buffers)
      if (buffer.handle)
        device.DestroyBuffer(buffer.handle);
  }

  struct Allocation
  {
    BufferHandle handle;
    ImportedRenderGraphBuffer::Desc desc;
  };

  enum Slot { Vertices, Indices, Meshes, Instances, Transforms, Materials, WireIndices, Count };

  void Upload(Slot slot, std::span<const std::byte> data, BufferUsage usage)
  {
    buffers[slot] = {device.CreateBuffer({.size = data.size(), .usage = usage,
                                          .initialData = data}),
                     {data.size(), usage}};
  }

  RenderGraphResource Import(RenderGraph& graph, Slot slot, const char* name) const
  {
    const auto& buffer = buffers[slot];
    return graph.Import(name, buffer.desc, ImportedRenderGraphBuffer{buffer.handle});
  }

  struct Albedo
  {
    ImportedRenderGraphImage image{};
    ImportedRenderGraphImage::Desc desc{};
    SamplerHandle sampler{};
  };

  std::size_t UploadAlbedo(const TextureHandle& texture)
  {
    const auto index = albedos.size();
    auto& albedo = albedos.emplace_back();
    auto pixels = texture ? texture.GetImage().Resolve() :
        ImageData({1, 1}, ImageFormat::RGBA8, std::vector<std::byte>(4, std::byte{255}));
    if (pixels.format == ImageFormat::RGBA8)
      pixels.format = ImageFormat::RGBA8Srgb;
    pixels.generateMipmaps = false;
    const auto desc = pixels.ToImageDesc();
    albedo.desc = {desc.width, desc.height, desc.format, desc.usage};
    albedo.image.handle = device.CreateImage(desc);
    albedo.image.viewHandle = device.CreateImageView(
        {.image = albedo.image.handle, .mipLevelCount = desc.mipLevels});
    albedo.image.layout = device.GetImageLayout(albedo.image.handle);
    albedo.image.subresource.mipLevelCount = desc.mipLevels;
    albedo.sampler = device.CreateSampler(texture ? texture.GetSampler() : SamplerDesc{});
    return index;
  }

  IRenderDevice& device;
  std::array<Allocation, Count> buffers{};
  std::vector<MeshPage::Draw> draws;
  std::vector<Albedo> albedos;
};

void SceneMeshView::SetScene(IRenderDevice& device, const Scene& scene)
{
  std::vector<MeshPage::Vertex> vertices;
  std::map<std::uint64_t, std::size_t> albedos;
  std::vector<std::uint32_t> indices;
  std::vector<UVec4> meshRecords, instances;
  std::vector<Mat4> transforms;
  std::vector<Vec4> materials;
  auto storage = std::make_shared<MeshPageStorage>(device);
  const auto& registry = scene.Registry();
  for (auto entity : registry.view<MeshRender>())
  {
    const auto& component = registry.get<MeshRender>(entity);
    if (!component.visible || !component.mesh)
      continue;

    Mat4 world(1);
    std::set<entt::entity> visited;
    for (auto current = entity; registry.valid(current);)
    {
      const auto* transform = registry.try_get<Transform>(current);
      if (!transform)
        break;
      if (!visited.insert(current).second)
        throw std::logic_error("Cycle in scene transform hierarchy");
      world = transform->GetMatrix() * world;
      current = transform->GetParent().value_or(entt::null);
    }

    const auto material = ReadMaterial(component.material);
    const auto texCoord = material.baseColorTexture ? material.baseColorTexture->texCoord : 0;
    const auto mesh = ReadMesh(component.mesh, texCoord);
    const auto count = mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size();
    if (mesh.topology != PrimitiveTopology::TriangleList || count % 3)
      throw std::runtime_error("Unlit requires triangle lists");
    if (mesh.vertices.size() > UINT32_MAX - vertices.size() ||
        count > UINT32_MAX - indices.size())
      throw std::runtime_error("Unlit mesh exceeds 32-bit draw limits");

    const auto first = static_cast<std::uint32_t>(vertices.size());
    if (!count)
      continue;
    const auto record = static_cast<std::uint32_t>(storage->draws.size());
    const auto firstIndex = static_cast<std::uint32_t>(indices.size());
    const auto indexCount = static_cast<std::uint32_t>(count);
    TextureHandle texture;
    if (component.material)
    {
      const auto& textures = component.material.GetTextures();
      if (const auto found = textures.find("baseColor"); found != textures.end())
        texture = found->second;
    }
    auto [albedo, inserted] = albedos.try_emplace(texture.GetID());
    if (inserted)
      albedo->second = storage->UploadAlbedo(texture);
    storage->draws.push_back({firstIndex, indexCount, albedo->second});
    meshRecords.emplace_back(firstIndex, indexCount, 0, 0);
    instances.emplace_back(record, record, record, 0);
    transforms.push_back(world);
    materials.push_back(material.baseColorFactor);
    for (const auto& vertex : mesh.vertices)
      vertices.push_back({vertex.position, vertex.uv});
    for (std::size_t i = 0; i < count; ++i)
    {
      const auto index = mesh.indices.empty() ? i : mesh.indices[i];
      if (index >= mesh.vertices.size())
        throw std::runtime_error("Unlit mesh index is out of bounds");
      indices.push_back(first + static_cast<std::uint32_t>(index));
    }
  }
  if (!storage->draws.empty())
  {
    storage->Upload(MeshPageStorage::Vertices, AsBytes(vertices), BufferUsage::Vertex);
    storage->Upload(MeshPageStorage::Indices, AsBytes(indices), BufferUsage::Index);
    if (m_wireframe)
    {
      if (indices.size() > UINT32_MAX / 2)
        throw std::runtime_error("Wireframe mesh exceeds 32-bit draw limits");
      std::vector<std::uint32_t> edges;
      edges.reserve(indices.size() * 2);
      for (std::size_t i = 0; i < indices.size(); i += 3)
        edges.insert(edges.end(), {indices[i], indices[i + 1],
                                   indices[i + 1], indices[i + 2],
                                   indices[i + 2], indices[i]});
      storage->Upload(MeshPageStorage::WireIndices, AsBytes(edges), BufferUsage::Index);
    }
    storage->Upload(MeshPageStorage::Meshes, AsBytes(meshRecords), BufferUsage::Storage);
    storage->Upload(MeshPageStorage::Instances, AsBytes(instances), BufferUsage::Storage);
    storage->Upload(MeshPageStorage::Transforms, AsBytes(transforms), BufferUsage::Storage);
    storage->Upload(MeshPageStorage::Materials, AsBytes(materials), BufferUsage::Storage);
  }

  const auto revision = m_page.geometryRevision + 1;
  const auto count = static_cast<std::uint32_t>(storage->draws.size());
  static std::atomic<MeshPageID> nextID{1};
  const auto id = m_page.id ? m_page.id : nextID.fetch_add(1, std::memory_order_relaxed);
  m_page = {.id = id, .meshCount = count, .instanceCount = count,
            .geometryRevision = revision, .instanceRevision = revision,
            .materialRevision = revision, .draws = storage->draws,
            .storage = std::move(storage)};
}

std::span<const MeshPage> SceneMeshView::BuildGraph(RenderGraph& graph)
{
  if (!m_page.meshCount)
    return {};
  const auto& storage = *m_page.storage;
  m_page.vertices = storage.Import(graph, MeshPageStorage::Vertices, "Scene vertices");
  m_page.indices = storage.Import(graph, MeshPageStorage::Indices, "Scene indices");
  if (m_wireframe)
    m_page.wireIndices = storage.Import(graph, MeshPageStorage::WireIndices, "Scene wire indices");
  m_page.meshes = storage.Import(graph, MeshPageStorage::Meshes, "Scene meshes");
  m_page.instances = storage.Import(graph, MeshPageStorage::Instances, "Scene instances");
  m_page.transforms = storage.Import(graph, MeshPageStorage::Transforms, "Scene transforms");
  m_page.materials = storage.Import(graph, MeshPageStorage::Materials, "Scene materials");
  m_page.albedos.clear();
  for (const auto& albedo : storage.albedos)
    m_page.albedos.push_back({
        graph.Import("Scene albedo", albedo.desc, albedo.image), albedo.sampler});
  return std::span(&m_page, 1);
}
} // namespace Lighthouse
