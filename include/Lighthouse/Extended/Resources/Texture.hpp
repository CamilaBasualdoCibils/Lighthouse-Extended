#pragma once

#include <Lighthouse/Extended/Resources/Image.hpp>

namespace Lighthouse
{
struct FileTextureResource
{
  FileImage file;
  SamplerDesc sampler;
  std::optional<TextureLoadOptions> textureOptions;
  std::optional<TextureColorSpace> colorSpace;
};

struct GLTFEmbeddedTextureResource
{
  std::filesystem::path path;
  std::uint32_t imageIndex;
  SamplerDesc sampler;
  std::optional<TextureLoadOptions> textureOptions;
  std::optional<TextureColorSpace> colorSpace;
};

struct MemoryTextureResource
{
  std::shared_ptr<const ImageData> image;
  SamplerDesc sampler;
};

using TextureSource = std::variant<FileTextureResource, GLTFEmbeddedTextureResource, MemoryTextureResource>;

class TextureResource : public ResourceDetail::Handle<TextureSource>
{
public:
  TextureResource() = default;
  static TextureResource FromData(ImageData image, SamplerDesc sampler = {});

  static TextureResource FromFile(std::filesystem::path path,
                                  SamplerDesc sampler = {},
                                  ImageLoadOptions options = {},
                                  std::optional<TextureLoadOptions> textureOptions = {},
                                  std::optional<TextureColorSpace> colorSpace = {});
  static TextureResource FromGLTFEmbedded(std::filesystem::path path,
                                         std::uint32_t imageIndex,
                                         SamplerDesc sampler = {},
                                         std::optional<TextureLoadOptions> textureOptions = {},
                                         std::optional<TextureColorSpace> colorSpace = {});

  // Creating a handle never performs file IO. Resolve decodes its pixels on demand.
  ImageData Resolve() const;
  SamplerDesc GetSampler() const
  {
    return std::visit([](const auto& source) { return source.sampler; }, GetSource());
  }

private:
  friend class SceneResource;
  explicit TextureResource(TextureSource source, std::shared_ptr<const GLTFAsset> parsedAsset = {})
      : Handle(std::move(source)), parsedAsset(std::move(parsedAsset)) {}

  std::shared_ptr<const GLTFAsset> parsedAsset;
};

using TextureHandle = TextureResource;
} // namespace Lighthouse
