#include "MaterialTextureBindings.hpp"

#include <cmath>
#include <spdlog/spdlog.h>

namespace Lighthouse
{
namespace
{
constexpr std::uint32_t firstTextureBinding = 8;


}

MaterialTextureBindings::~MaterialTextureBindings()
{
  for (const auto& [key, texture] : m_images)
  {
    if (texture.sampler) m_device.DestroySampler(texture.sampler);
    if (texture.view) m_device.DestroyImageView(texture.view);
    if (texture.image) m_device.DestroyImage(texture.image);
  }
}

void MaterialTextureBindings::DeclareLayout(DescriptorSetLayoutDesc& layout,
    const Extended::Materials::TextureParameterDefinitions& textures)
{
  auto binding = firstTextureBinding;
  for (const auto& texture : textures)
    layout.bindings.push_back({.binding = binding++, .type = DescriptorType::CombinedImageSampler,
                               .stages = ShaderStageFlags::Fragment});
}

std::string MaterialTextureBindings::Samplers(const Extended::Materials::TextureParameterDefinitions& textures)
{
  auto binding = firstTextureBinding;
  std::string source = R"(
float2 TransformMaterialUV(float4 textureUV, float4 row, float4 col)
{
    float2 uv = row.w > 0.5 ? textureUV.zw : textureUV.xy;
    return float2(dot(row.xy, uv) + row.z, dot(col.xy, uv) + col.z);
}
)";
  for (const auto& [name, parameter] : textures)
    source += "[[vk::binding(" + std::to_string(binding++) + ", 0)]] Sampler2D<float4> materialSampler_" + name + ";\n";
  return source;
}

std::string MaterialTextureBindings::LoadSamples(const Extended::Materials::TextureParameterDefinitions& textures,
                                                   std::size_t numericSlots)
{
  std::string source;
  auto slot = numericSlots;
  for (const auto& [name, parameter] : textures)
  {
    const auto row = "parameters.values[" + std::to_string(slot++) + "]";
    const auto col = "parameters.values[" + std::to_string(slot++) + "]";
    source += "value.texture_" + name + " = materialSampler_" + name +
        ".Sample(TransformMaterialUV(textureUV, " + row + ", " + col + "));\n";
  }
  return source;
}

void MaterialTextureBindings::AppendCoordinates(std::vector<Vec4>& values, const MaterialHandle& material)
{
  for (const auto& [name, texture] : material.ResolveGraph()->textureParameters)
  {
    const auto coords = material.GetTextureCoordinates(name).value_or(MaterialTextureCoordinates{});
    const auto transform = coords.transform.value_or(MaterialTextureTransform{});
    const auto channel = transform.channel.value_or(coords.channel);
    if (channel > 1)
      spdlog::warn("Texture '{}' uses UV channel {}; using UV channel 0", name, channel);
    const auto c = std::cos(transform.rotation);
    const auto s = std::sin(transform.rotation);
    values.emplace_back(c * transform.scale.x, -s * transform.scale.y, transform.offset.x, float(channel == 1));
    values.emplace_back(s * transform.scale.x, c * transform.scale.y, transform.offset.y, 0);
  }
}

const MaterialTextureBindings::Image& MaterialTextureBindings::Resolve(const TextureHandle& source, bool color)
{
  const auto storage = source.GetSource();
  const auto colorSpace = std::visit([](const auto& storage) -> std::optional<TextureColorSpace>
  {
    if constexpr (requires { storage.colorSpace; })
      return storage.colorSpace;
    return {};
  }, storage);
  if (colorSpace)
    color = *colorSpace == TextureColorSpace::SRGB;
  if (std::holds_alternative<MemoryTextureResource>(storage))
    color = false;
  const auto key = std::pair(source.GetID(), color);
  if (const auto found = m_images.find(key); found != m_images.end())
    return found->second;
  auto pixels = source.Resolve();
  if (color && pixels.format == ImageFormat::RGBA8)
    pixels.format = ImageFormat::RGBA8Srgb;
  const auto desc = pixels.ToImageDesc();
  auto& texture = m_images[key];
  texture.source = source;
  texture.image = m_device.CreateImage(desc);
  texture.view = m_device.CreateImageView({.image = texture.image, .mipLevelCount = desc.mipLevels});
  texture.sampler = m_device.CreateSampler(source.GetSampler());

  auto commands = m_device.CreateCommandList(0);
  commands->Begin();
  const auto oldLayout = m_device.GetImageLayout(texture.image);
  if (pixels.generateMipmaps && desc.mipLevels > 1)
    commands->GenMipMaps({.image = texture.image, .oldLayout = oldLayout});
  else
  {
    const ImageBarrierDesc barrier{.image = texture.image, .oldLayout = oldLayout,
        .newLayout = ImageLayout::ShaderReadOnly, .subresource = {.mipLevelCount = desc.mipLevels}};
    commands->PipelineBarrier({.imageBarriers = std::span(&barrier, 1)});
  }
  commands->End();
  auto& queue = *m_device.GetQueue(0);
  queue.Submit(*commands);
  queue.WaitIdle();
  return texture;
}

void MaterialTextureBindings::Bind(DescriptorSetHandle set, const MaterialHandle& material)
{
  auto binding = firstTextureBinding;
  for (const auto& [name, parameter] : material.ResolveGraph()->textureParameters)
  {
    const auto source = material.ResolveTextureParameter(name);
    const auto& texture = Resolve(source, name == "baseColor" || name == "emissiveTexture");
    const DescriptorWrite write{.binding = binding++,
        .resource = DescriptorImageInfo{texture.view, texture.sampler}};
    m_device.UpdateDescriptorSet(set, std::span(&write, 1));
  }
}
}
