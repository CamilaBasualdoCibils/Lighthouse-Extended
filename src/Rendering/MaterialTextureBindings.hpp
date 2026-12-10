#pragma once

#include <Lighthouse/Extended/Resources/Material.hpp>
#include <Lighthouse/Engine/Rendering/IRenderDevice.hpp>

namespace Lighthouse
{
// Descriptor slots are determined by graph declarations, including unassigned textures.
class MaterialTextureBindings
{
public:
  explicit MaterialTextureBindings(IRenderDevice& device) : m_device(device) {}
  ~MaterialTextureBindings();

  static void DeclareLayout(DescriptorSetLayoutDesc& layout, const Extended::Materials::TextureParameterDefinitions& textures);
  static std::string Samplers(const Extended::Materials::TextureParameterDefinitions& textures);
  static std::string LoadSamples(const Extended::Materials::TextureParameterDefinitions& textures, std::size_t numericSlots);
  static void AppendCoordinates(std::vector<Vec4>& values, const MaterialHandle& material);
  void Bind(DescriptorSetHandle set, const MaterialHandle& material);

private:
  struct Image
  {
    TextureHandle source;
    ImageHandle image{};
    ImageViewHandle view{};
    SamplerHandle sampler{};
  };

  const Image& Resolve(const TextureHandle& texture, bool color);
  IRenderDevice& m_device;
  std::map<std::pair<std::uint64_t, bool>, Image> m_images;
};
}
