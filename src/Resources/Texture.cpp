#include <Lighthouse/Extended/Resources/Texture.hpp>

namespace Lighthouse
{
TextureResource TextureResource::FromFile(std::filesystem::path path,
                                         SamplerDesc sampler, ImageLoadOptions options)
{
  if (path.empty())
    throw std::invalid_argument("Texture resource requires a file path");
  return TextureResource(FileTextureResource{{std::move(path), options}, sampler});
}

TextureResource TextureResource::FromGLTFEmbedded(std::filesystem::path path,
                                                 std::uint32_t imageIndex, SamplerDesc sampler)
{
  if (path.empty())
    throw std::invalid_argument("Embedded texture requires a glTF file path");

  return TextureResource(GLTFEmbeddedTextureResource{std::move(path), imageIndex, sampler});
}

ImageData TextureResource::Resolve() const
{
  const auto source = GetSource();
  if (const auto* file = std::get_if<FileTextureResource>(&source))
    return Image::FromFile(file->file.path, file->file.options).Resolve();

  const auto& embedded = std::get<GLTFEmbeddedTextureResource>(source);
  auto asset = parsedAsset ? parsedAsset : std::make_shared<const GLTFAsset>(Assets::ParseGLTF(embedded.path));
  if (embedded.imageIndex >= asset->images.size())
    throw std::out_of_range("Embedded image index is out of range in " + embedded.path.string());
  if (!std::holds_alternative<std::vector<std::byte>>(asset->images[embedded.imageIndex].data))
    throw std::invalid_argument("Texture image is stored externally in " + embedded.path.string());
  return Image::FromGLTF(std::move(asset), embedded.imageIndex).Resolve();
}
} // namespace Lighthouse
