#include <Lighthouse/Extended/Rendering/Feature/Scene/IMeshView.hpp>
#include <Lighthouse/Extended/World/Scene.hpp>
#include <Lighthouse/Extended/World/Entity/MeshRender.hpp>
#include <Lighthouse/Extended/World/Entity/Transform.hpp>

#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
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

std::vector<Vec2> ReadUV(const GLTFAsset& asset, const PrimitiveAsset& primitive,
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
  const auto uv = ReadUV(asset, primitive, texCoord, mesh.vertices.size());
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
    for (const auto& buffer : buffers)
      if (buffer.handle)
        device.DestroyBuffer(buffer.handle);
  }

  struct Allocation
  {
    BufferHandle handle;
    ImportedRenderGraphBuffer::Desc desc;
  };

  enum Slot { Vertices, Indices, Meshes, Instances, Transforms, WireIndices, Count };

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

  IRenderDevice& device;
  std::array<Allocation, Count> buffers{};
  std::vector<MeshPage::Draw> draws;
};

void SceneMeshView::SetScene(IRenderDevice& device, const Scene& scene)
{
  std::vector<MeshPage::Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<UVec4> meshRecords, instances;
  std::vector<Mat4> transforms;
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

    const auto coordinates = component.material
        ? component.material.GetTextureCoordinates("baseColor") : std::nullopt;
    std::uint32_t texCoord = 0;
    if (coordinates)
      texCoord = coordinates->transform ? coordinates->transform->channel.value_or(coordinates->channel)
                                        : coordinates->channel;
    else
    {
      const auto material = ReadMaterial(component.material);
      if (material.baseColorTexture)
        texCoord = material.baseColorTexture->texCoord;
    }
    auto mesh = ReadMesh(component.mesh, texCoord);
    std::vector<Vec2> otherUV;
    std::vector<Vec2> firstUV;
    const auto materialInstance = component.material.GetGraphInstance();
    const bool graphTextures = materialInstance && !materialInstance->GetMaterial()->textureParameters.empty();
    if (graphTextures)
    {
      if (const auto source = component.mesh.GetSource(); std::holds_alternative<GLTFModel>(source))
      {
        const auto& gltf = std::get<GLTFModel>(source);
        const auto& primitive = gltf.asset->primitives.at(gltf.primitive);
        if (texCoord != 0)
          firstUV = ReadUV(*gltf.asset, primitive, 0, mesh.vertices.size());
        if (texCoord != 1 && primitive.texcoords.contains(1))
          otherUV = ReadUV(*gltf.asset, primitive, 1, mesh.vertices.size());
      }
    }
    std::vector<Vec4> graphUV;
    if (graphTextures)
    {
      graphUV.reserve(mesh.vertices.size());
      for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        graphUV.emplace_back(firstUV.empty() ? mesh.vertices[i].uv : firstUV[i],
                             texCoord == 1 ? mesh.vertices[i].uv :
                             otherUV.empty() ? Vec2(0) : otherUV[i]);
    }
    if (coordinates && coordinates->transform)
    {
      const auto& uv = *coordinates->transform;
      const auto cosine = std::cos(uv.rotation);
      const auto sine = std::sin(uv.rotation);
      for (auto& vertex : mesh.vertices)
      {
        const auto scaled = vertex.uv * uv.scale;
        vertex.uv = uv.offset + Vec2(cosine * scaled.x - sine * scaled.y,
                                    sine * scaled.x + cosine * scaled.y);
      }
    }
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
    storage->draws.push_back({firstIndex, indexCount, component.material});
    meshRecords.emplace_back(firstIndex, indexCount, 0, 0);
    instances.emplace_back(record, record, 0, 0);
    transforms.push_back(world);
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
    {
      const auto& vertex = mesh.vertices[i];
      vertices.push_back({vertex.position, vertex.uv, vertex.normal,
                          graphUV.empty() ? Vec4(vertex.uv, Vec2(0)) : graphUV[i]});
    }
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
  }

  const auto revision = m_page.geometryRevision + 1;
  const auto count = static_cast<std::uint32_t>(storage->draws.size());
  static std::atomic<MeshPageID> nextID{1};
  const auto id = m_page.id ? m_page.id : nextID.fetch_add(1, std::memory_order_relaxed);
  m_page = {.id = id, .meshCount = count, .instanceCount = count,
            .geometryRevision = revision, .instanceRevision = revision,
            .draws = storage->draws,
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
  return std::span(&m_page, 1);
}
} // namespace Lighthouse
