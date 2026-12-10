#include <Lighthouse/Extended/Resources/Texture.hpp>

namespace Lighthouse
{
TextureResource TextureResource::FromFile(std::filesystem::path path,
                                         SamplerDesc sampler, ImageLoadOptions options,
                                         std::optional<TextureLoadOptions> textureOptions,
                                         std::optional<TextureColorSpace> colorSpace)
{
  if (path.empty())
    throw std::invalid_argument("Texture resource requires a file path");
  if (textureOptions)
    textureOptions->Validate();
  return TextureResource(FileTextureResource{{std::move(path), options}, sampler, textureOptions, colorSpace});
}

TextureResource TextureResource::FromGLTFEmbedded(std::filesystem::path path,
                                                 std::uint32_t imageIndex, SamplerDesc sampler,
                                                 std::optional<TextureLoadOptions> textureOptions,
                                                 std::optional<TextureColorSpace> colorSpace)
{
  if (path.empty())
    throw std::invalid_argument("Embedded texture requires a glTF file path");

  if (textureOptions)
    textureOptions->Validate();
  return TextureResource(GLTFEmbeddedTextureResource{std::move(path), imageIndex, sampler, textureOptions, colorSpace});
}

TextureResource TextureResource::FromData(ImageData image, SamplerDesc sampler)
{
  image.Validate();
  return TextureResource(MemoryTextureResource{std::make_shared<const ImageData>(std::move(image)), sampler});
}

ImageData TextureResource::Resolve() const
{
  const auto source = GetSource();
  if (const auto* memory = std::get_if<MemoryTextureResource>(&source))
    return *memory->image;
  if (const auto* file = std::get_if<FileTextureResource>(&source))
  {
    auto pixels = Image::FromFile(file->file.path, file->file.options).Resolve();
    if (file->textureOptions)
      pixels = Assets::ResizeTexture(std::move(pixels), *file->textureOptions, file->colorSpace);
    if (file->file.options.mipPolicy == MipPolicy::None)
      pixels.generateMipmaps = false;
    return pixels;
  }

  const auto& embedded = std::get<GLTFEmbeddedTextureResource>(source);
  auto asset = parsedAsset ? parsedAsset : std::make_shared<const GLTFAsset>(Assets::ParseGLTF(embedded.path));
  if (embedded.imageIndex >= asset->images.size())
    throw std::out_of_range("Embedded image index is out of range in " + embedded.path.string());
  if (!std::holds_alternative<std::vector<std::byte>>(asset->images[embedded.imageIndex].data))
    throw std::invalid_argument("Texture image is stored externally in " + embedded.path.string());
  auto pixels = Image::FromGLTF(std::move(asset), embedded.imageIndex).Resolve();
  if (embedded.textureOptions)
    return Assets::ResizeTexture(std::move(pixels), *embedded.textureOptions, embedded.colorSpace);
  return pixels;
}
} // namespace Lighthouse
