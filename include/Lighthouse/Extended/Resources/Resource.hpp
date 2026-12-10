#pragma once
#include <Lighthouse/Extended/Resources/Scene.hpp>
namespace Lighthouse
{
class Resource
{
public:
  using Image = Lighthouse::Image;
  using ResourceID = Image::ResourceID;
  using ImageSource = Lighthouse::ImageSource;
  using ImageLoadOptions = Lighthouse::ImageLoadOptions;
  using MipPolicy = Lighthouse::MipPolicy;
  using FileImage = Lighthouse::FileImage;
  using MemoryImage = Lighthouse::MemoryImage;
  using GeneratedImage = Lighthouse::GeneratedImage;
  using GLTFImage = Lighthouse::GLTFImage;
  using Scene = Lighthouse::SceneResource;
  using SceneSource = Lighthouse::SceneSource;
  using GLTFScene = Lighthouse::GLTFScene;
  using Model = Lighthouse::ModelResource;
  using ModelSource = Lighthouse::ModelSource;
  using GLTFModel = Lighthouse::GLTFModel;
  using Material = Lighthouse::MaterialResource;
  using MaterialSource = Lighthouse::MaterialSource;
  using GLTFMaterial = Lighthouse::GLTFMaterial;
  using Texture = Lighthouse::TextureResource;
  using ModelHandle = Lighthouse::ModelHandle;
  using MaterialHandle = Lighthouse::MaterialHandle;
  using TextureHandle = Lighthouse::TextureHandle;
  using TextureSource = Lighthouse::TextureSource;
  using FileTexture = Lighthouse::FileTextureResource;
  using GLTFEmbeddedTexture = Lighthouse::GLTFEmbeddedTextureResource;
  static Scene LoadScene(std::filesystem::path path, const SceneLoadOptions& options = {})
  {
    return Scene::FromGLTF(std::move(path), options);
  }
  static Material LoadMaterial(std::filesystem::path path)
  {
    return Material::FromGraph(std::move(path));
  }
  static Image LoadImage(std::filesystem::path path,
                         ImageLoadOptions options = {})
  {
    return Image::FromFile(std::move(path), options);
  }
  static Texture LoadTexture(std::filesystem::path path,
                             SamplerDesc sampler = {},
                             ImageLoadOptions options = {},
                             std::optional<TextureLoadOptions> textureOptions = {})
  {
    return Texture::FromFile(std::move(path), sampler, options, textureOptions);
  }
  static Texture LoadEmbeddedTexture(std::filesystem::path gltf,
                                     std::uint32_t imageIndex,
                                     SamplerDesc sampler = {},
                                     std::optional<TextureLoadOptions> textureOptions = {})
  {
    return Texture::FromGLTFEmbedded(std::move(gltf), imageIndex, sampler, textureOptions);
  }
};
} // namespace Lighthouse
