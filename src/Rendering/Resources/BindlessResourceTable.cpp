#include <Lighthouse/Engine/Rendering/IRenderDevice.hpp>
#include <Lighthouse/Extended/Rendering/Resources/BindlessResourceTable.hpp>

#include <algorithm>

namespace Lighthouse
{
BindlessResourceTable::BindlessResourceTable(IRenderDevice& device, RenderBindlessTableDesc capacity)
    : m_table(device.CreateBindlessTable(capacity)), m_capacity(capacity)
{
  m_images.reserve(capacity.sampledImages);
  m_samplers.reserve(capacity.samplers);
}

std::uint32_t BindlessResourceTable::RegisterSampledImage(ImageViewHandle image)
{
  const std::scoped_lock lock(m_mutex);
  const auto found = std::ranges::find(m_images, image);
  const auto index = static_cast<std::uint32_t>(found - m_images.begin());
  if (found != m_images.end())
    return index;
  if (index == m_capacity.sampledImages)
    throw std::runtime_error("Bindless sampled image table is full");
  m_table->SetSampledImage(index, image);
  m_images.push_back(image);
  return index;
}

std::uint32_t BindlessResourceTable::RegisterSampler(SamplerHandle sampler)
{
  const std::scoped_lock lock(m_mutex);
  const auto found = std::ranges::find(m_samplers, sampler);
  const auto index = static_cast<std::uint32_t>(found - m_samplers.begin());
  if (found != m_samplers.end())
    return index;
  if (index == m_capacity.samplers)
    throw std::runtime_error("Bindless sampler table is full");
  m_table->SetSampler(index, sampler);
  m_samplers.push_back(sampler);
  return index;
}

RenderBindlessTableDesc BindlessResourceTable::GetUsage() const
{
  const std::scoped_lock lock(m_mutex);
  return {.sampledImages = static_cast<std::uint32_t>(m_images.size()),
          .samplers = static_cast<std::uint32_t>(m_samplers.size())};
}

}
