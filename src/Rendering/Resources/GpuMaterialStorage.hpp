#pragma once

#include <Lighthouse/Engine/Rendering/IRenderDevice.hpp>

namespace Lighthouse
{
struct GpuMaterialAllocation;

class GpuMaterialStorage
{
public:
  explicit GpuMaterialStorage(IRenderDevice&);
  ~GpuMaterialStorage();
  GpuMaterialStorage(const GpuMaterialStorage&) = delete;
  GpuMaterialStorage& operator=(const GpuMaterialStorage&) = delete;

  struct Upload
  {
    BufferHandle staging;
    BufferHandle destination;
    std::uint64_t offset{}, size{};
    std::shared_ptr<const GpuMaterialAllocation> allocation;
  };
  Upload Prepare(std::span<const std::byte>);
  void Record(IRenderCommandList&, const Upload&) const;
  std::uint64_t GetUsedBytes() const;

private:
  IRenderDevice& m_device;
  BufferHandle m_buffer;
  friend struct GpuMaterialAllocation;
  struct Slots;
  std::shared_ptr<Slots> m_slots;
};
}
