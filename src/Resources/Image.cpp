#include <Lighthouse/Extended/Resources/Image.hpp>
#include <Lighthouse/Engine/Assets/TextureLoading.hpp>
#include <spdlog/spdlog.h>

namespace Lighthouse
{
ImageData Image::Resolve() const
{
  spdlog::info("Resolving image: {}", GetName());
  return std::visit([](const auto& source) -> ImageData {
    using T = std::decay_t<decltype(source)>;
    if constexpr (std::is_same_v<T, MemoryImage>) return *source.data;
    else if constexpr (std::is_same_v<T, GeneratedImage>) return source.generator();
    else if constexpr (std::is_same_v<T, FileImage>)
    {
      auto pixels = Assets::LoadImage(source.path);
      if (source.options.format && *source.options.format != pixels.GetFormat())
        throw std::runtime_error("Requested image format does not match decoded pixel format");
      if (source.options.flipY) {
        for (auto& mip:pixels.mips) {
          const auto stride=std::size_t(mip.width)*ImageData::BytesPerPixel(pixels.format);
          for (unsigned z=0;z<mip.depth;++z) for (unsigned y=0;y<mip.height/2;++y)
            for (std::size_t x=0;x<stride;++x)
              std::swap(mip.data[(std::size_t(z)*mip.height+y)*stride+x],
                        mip.data[(std::size_t(z)*mip.height+mip.height-y-1)*stride+x]);
        }
      }
      return ApplyImageMipPolicy(std::move(pixels),source.options.mipPolicy);
    }
    else
    {
      const auto& data = source.asset->images.at(source.image).data;
      if (const auto* path = std::get_if<std::filesystem::path>(&data)) return ApplyImageMipPolicy(Assets::LoadImage(*path),MipPolicy::Auto);
      return ApplyImageMipPolicy(Assets::LoadImage(std::get<std::vector<std::byte>>(data)),MipPolicy::Auto);
    }
  }, GetSource());
}

} // namespace Lighthouse
