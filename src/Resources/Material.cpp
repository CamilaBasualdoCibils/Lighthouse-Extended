#include <Lighthouse/Extended/Resources/Material.hpp>
#include <Lighthouse/Extended/Rendering/Materials/Serialization/MaterialYaml.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace Lighthouse
{
namespace Graph = Extended::Materials;

struct GraphMaterialAsset
{
  explicit GraphMaterialAsset(std::filesystem::path path)
      : path(std::move(path)) {}
  explicit GraphMaterialAsset(Graph::Material material)
      : instance(std::make_shared<const Graph::MaterialInstance>(
            std::make_shared<const Graph::Material>(std::move(material)))) {}

  std::shared_ptr<const Graph::MaterialInstance> Resolve() const
  {
    if (path.empty())
      return instance;
    std::call_once(loaded, [this]
    {
      auto material = std::make_shared<const Graph::Material>(Graph::ReadMaterialYaml(path));
      instance = std::make_shared<const Graph::MaterialInstance>(std::move(material));
    });
    return instance;
  }

  const std::filesystem::path path;
  mutable std::once_flag loaded;
  mutable std::shared_ptr<const Graph::MaterialInstance> instance;
};

MaterialResource MaterialResource::FromGraph(std::filesystem::path path)
{
  if (path.empty())
    throw std::invalid_argument("Graph material definition requires a path");
  return MaterialResource(GraphMaterialDefinition{
      std::make_shared<const GraphMaterialAsset>(std::filesystem::absolute(path))});
}

MaterialResource MaterialResource::FromGraph(Graph::Material material)
{
  return MaterialResource(GraphMaterialDefinition{
      std::make_shared<const GraphMaterialAsset>(std::move(material))});
}

MaterialResource MaterialResource::FromGraphInstance(
    std::shared_ptr<Graph::MaterialInstance> instance)
{
  if (!instance)
    throw std::invalid_argument("Graph material instance requires a definition");
  return MaterialResource(GraphMaterialInstance{std::move(instance)});
}

MaterialResource MaterialResource::ReuseDerived(const MaterialResource& source, std::shared_ptr<State> derived)
{
  MaterialResource result;
  result.state = std::move(derived);
  result.textures = source.textures;
  result.sourceState = source.state;
  return result;
}

void MaterialResource::CheckWritable() const
{
  Check();
  if (sourceState)
    throw std::logic_error("Edit the source of a derived material");
}

std::shared_ptr<const Graph::MaterialInstance> MaterialResource::GetGraphInstance() const
{
  if (!*this)
    return {};
  const auto& source = state->source;
  if (const auto* graph = std::get_if<GraphMaterialDefinition>(&source))
    return graph->asset->Resolve();
  if (const auto* graph = std::get_if<GraphMaterialInstance>(&source))
    return graph->instance;
  return {};
}

std::shared_ptr<const Graph::Material> MaterialResource::ResolveGraph() const
{
  const auto instance = GetGraphInstance();
  if (!instance)
    throw std::invalid_argument("Expected graph material resource");
  return instance->GetMaterial();
}

MaterialResource MaterialResource::Instantiate(Graph::ParameterValues overrides) const
{
  auto instance = FromGraphInstance(std::make_shared<Graph::MaterialInstance>(
      ResolveGraph(), std::move(overrides)));
  *instance.textures = *textures;
  return instance;
}

void MaterialResource::SetTexture(std::string name, TextureResource texture,
                                  std::optional<MaterialTextureCoordinates> coordinates)
{
  CheckWritable();
  if (!texture)
    throw std::invalid_argument("Material requires a texture handle");
  auto updated = *textures;
  if (coordinates)
    updated.coordinates.insert_or_assign(name, *coordinates);
  else
    updated.coordinates.erase(name);
  updated.handles.insert_or_assign(std::move(name), std::move(texture));
  Touch();
  textures->handles.swap(updated.handles);
  textures->coordinates.swap(updated.coordinates);
}

void MaterialResource::RemoveTexture(const std::string& name)
{
  CheckWritable();
  if (!textures->handles.contains(name))
    return;
  Touch();
  textures->handles.erase(name);
  textures->coordinates.erase(name);
}

namespace
{
TextureHandle Fallback(Vec4 sample)
{
  static std::mutex mutex;
  static std::map<std::array<float, 4>, TextureHandle> textures;
  const std::array key{sample.x, sample.y, sample.z, sample.w};
  const std::scoped_lock lock(mutex);
  if (const auto entry = textures.find(key); entry != textures.end())
    return entry->second;
  std::vector<std::byte> pixels(sizeof(key));
  std::memcpy(pixels.data(), key.data(), pixels.size());
  return textures.emplace(key, TextureResource::FromData(ImageData({1, 1}, ImageFormat::RGBA32f, std::move(pixels)),
      {.minification = SamplerFilter::Nearest, .magnification = SamplerFilter::Nearest})).first->second;
}
} // namespace

TextureResource MaterialResource::ResolveTextureParameter(const std::string& name) const
{
  const auto material = ResolveGraph();
  const auto parameter = material->textureParameters.find(name);
  if (parameter == material->textureParameters.end())
    throw std::invalid_argument("Unknown texture parameter '" + name + "'");
  if (const auto assigned = GetTextures().find(name); assigned != GetTextures().end())
    return assigned->second;
  if (!parameter->second.fallback)
    throw std::invalid_argument("Missing required texture parameter '" + name + "'");
  const auto sample = *parameter->second.fallback;
  if (!std::isfinite(sample.x) || !std::isfinite(sample.y) || !std::isfinite(sample.z) || !std::isfinite(sample.w))
    throw std::invalid_argument("Texture fallback must contain finite values");
  return Fallback(sample);
}

std::optional<MaterialTextureCoordinates>
MaterialResource::GetTextureCoordinates(const std::string& name) const
{
  Check();
  const auto coordinate = textures->coordinates.find(name);
  if (coordinate == textures->coordinates.end())
    return {};
  return coordinate->second;
}

void MaterialResource::SetParameter(std::string name, Graph::Value value)
{
  CheckWritable();
  auto* source = std::get_if<GraphMaterialInstance>(&state->source);
  if (!source)
    throw std::invalid_argument("Parameter overrides require a graph material instance");
  if (GetRevision() == std::numeric_limits<std::uint64_t>::max())
    throw std::overflow_error("Resource revision exhausted");
  source->instance->Set(std::move(name), std::move(value));
  Touch();
}

void MaterialResource::ResetParameter(std::string_view name)
{
  CheckWritable();
  auto* source = std::get_if<GraphMaterialInstance>(&state->source);
  if (!source)
    throw std::invalid_argument("Parameter overrides require a graph material instance");
  Touch();
  source->instance->Reset(name);
}
} // namespace Lighthouse
