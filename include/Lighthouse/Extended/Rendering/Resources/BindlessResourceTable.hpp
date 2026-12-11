#pragma once

#include <Lighthouse/Engine/Rendering/IRenderBindlessTable.hpp>
#include <mutex>
#include <memory>
#include <vector>

namespace Lighthouse
{
class IRenderDevice;

// Registration is independent of asset resolution. Callers retain registered
// resources and serialize native writes with command submission.
class BindlessResourceTable
{
public:
  BindlessResourceTable(IRenderDevice&, RenderBindlessTableDesc);
  std::uint32_t RegisterSampledImage(ImageViewHandle);
  std::uint32_t RegisterSampler(SamplerHandle);
  RenderBindlessTableDesc GetUsage() const;
  const RenderBindlessTableDesc& GetCapacity() const noexcept { return m_capacity; }
  const IRenderBindlessTable& GetNativeTable() const { return *m_table; }

private:
  mutable std::mutex m_mutex;
  std::unique_ptr<IRenderBindlessTable> m_table;
  std::vector<ImageViewHandle> m_images;
  std::vector<SamplerHandle> m_samplers;
  RenderBindlessTableDesc m_capacity;
};
}
