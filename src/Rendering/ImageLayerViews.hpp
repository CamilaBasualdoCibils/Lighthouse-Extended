#pragma once
#include <Lighthouse/Engine/Rendering/Graph/RenderGraph.hpp>
#include <tuple>
#include <vector>
namespace Lighthouse::Detail
{
class ImageLayerViews
{
  IRenderDevice& device;
  std::vector<
      std::tuple<ImageHandle, std::uint32_t, std::uint32_t, ImageViewHandle>>
      views;

public:
  explicit ImageLayerViews(IRenderDevice& device) : device(device) {}
  ~ImageLayerViews()
  {
    for (auto [image, layer, mip, view] : views)
      device.DestroyImageView(view);
  }
  ImageViewHandle Get(const RenderGraphImage& image, std::uint32_t layer)
  {
    if (image.subresource.layerCount == 1 && layer == 0)
      return image.viewHandle;
    if (layer >= image.subresource.layerCount)
      throw std::out_of_range("Image layer out of range");
    return GetLayer(image.handle, layer);
  }
  ImageViewHandle GetLayer(ImageHandle image, std::uint32_t layer,
                           std::uint32_t mip = 0)
  {
    for (auto [cached, oldLayer, oldMip, view] : views)
      if (cached == image && oldLayer == layer && oldMip == mip)
        return view;
    auto view = device.CreateImageView(
        {.image = image, .baseMipLevel = mip, .baseArrayLayer = layer});
    views.emplace_back(image, layer, mip, view);
    return view;
  }
};
} // namespace Lighthouse::Detail
