#pragma once
#include <Lighthouse/Extended/Resources/Texture.hpp>
#include <Lighthouse/Extended/Rendering/Materials/MaterialInstance.hpp>
#include <map>
#include <optional>
#include <string>
namespace Lighthouse::Extended::Materials { class MaterialSystem; }

namespace Lighthouse
{
struct MaterialTextureTransform
{
  Vec2 offset{0.0f};
  Vec2 scale{1.0f};
  float rotation{};
  std::optional<std::uint32_t> channel;
};

struct MaterialTextureCoordinates
{
  std::uint32_t channel{};
  std::optional<MaterialTextureTransform> transform;
};

struct GLTFMaterial
{
  std::shared_ptr<const GLTFAsset> asset;
  std::uint32_t material;
};
struct OwnedMaterial
{
  MaterialAsset data;
};
struct GraphMaterialAsset;
struct GraphMaterialDefinition
{
  std::shared_ptr<const GraphMaterialAsset> asset;
};
struct GraphMaterialInstance
{
  std::shared_ptr<Extended::Materials::MaterialInstance> instance;
};
using MaterialSource = std::variant<GLTFMaterial, OwnedMaterial,
                                    GraphMaterialDefinition, GraphMaterialInstance>;
class MaterialResource : public ResourceDetail::Handle<MaterialSource>
{
public:
  MaterialResource() = default;
  std::uint64_t GetRevision() const noexcept
  {
    return sourceState ? sourceState->revision : Handle::GetRevision();
  }
  MaterialResource* operator->()
  {
    Check();
    return this;
  }
  const MaterialResource* operator->() const
  {
    Check();
    return this;
  }
  static MaterialResource FromGLTF(std::shared_ptr<const GLTFAsset> asset,
                                   std::uint32_t index)
  {
    if (!asset || index >= asset->materials.size())
      throw std::out_of_range("glTF material index");
    return MaterialResource(GLTFMaterial{std::move(asset), index});
  }
  static MaterialResource FromData(MaterialAsset data = {})
  {
    return MaterialResource(OwnedMaterial{std::move(data)});
  }
  static MaterialResource FromGraph(std::filesystem::path path);
  static MaterialResource FromGraph(Extended::Materials::Material material);
  static MaterialResource FromGraphInstance(
      std::shared_ptr<Extended::Materials::MaterialInstance> instance);
  MaterialResource Instantiate(Extended::Materials::ParameterValues overrides = {}) const;
  std::shared_ptr<const Extended::Materials::Material> ResolveGraph() const;
  std::shared_ptr<const Extended::Materials::MaterialInstance> GetGraphInstance() const;
  void SetParameter(std::string name, Extended::Materials::Value value);
  void ResetParameter(std::string_view name);

  void SetTexture(std::string name, TextureResource texture,
                  std::optional<MaterialTextureCoordinates> coordinates = {});
  void RemoveTexture(const std::string& name);
  TextureResource ResolveTextureParameter(const std::string& name) const;
  std::optional<MaterialTextureCoordinates> GetTextureCoordinates(const std::string& name) const;
  const std::map<std::string, TextureResource>& GetTextures() const
  {
    Check();
    return textures->handles;
  }
  TextureResource GetTexture(const std::string& name) const
  {
    return GetTextures().at(name);
  }

private:
  friend class Extended::Materials::MaterialSystem;
  static MaterialResource ReuseDerived(const MaterialResource& source, std::shared_ptr<State> derived);
  void CheckWritable() const;

  struct TextureBindings
  {
    std::map<std::string, TextureResource> handles;
    std::map<std::string, MaterialTextureCoordinates> coordinates;
  };

  explicit MaterialResource(MaterialSource source)
      : Handle(std::move(source)),
        textures(std::make_shared<TextureBindings>())
  {
  }
  std::shared_ptr<TextureBindings> textures;
  std::shared_ptr<const State> sourceState;
};
using MaterialHandle = MaterialResource;
} // namespace Lighthouse
