#include "GpuMaterialStorage.hpp"
#include <Lighthouse/Extended/Rendering/Materials/Compiler/MaterialModule.hpp>

#include <algorithm>
#include <mutex>

namespace Lighthouse
{
namespace
{
constexpr std::uint64_t materialStorageBytes = 4 * 1024 * 1024;
constexpr std::size_t slotBytes = Extended::Materials::MaterialGpuLayout::slotBytes;
}

struct GpuMaterialStorage::Slots
{
  std::mutex mutex;
  std::vector<bool> used = std::vector<bool>(materialStorageBytes / slotBytes);
  std::size_t occupied{};
};

struct GpuMaterialAllocation
{
  std::shared_ptr<GpuMaterialStorage::Slots> slots;
  std::size_t first{}, count{};

  ~GpuMaterialAllocation()
  {
    if (!count)
      return;
    const std::scoped_lock lock(slots->mutex);
    for (std::size_t index = first; index < first + count; ++index)
      slots->used[index] = false;
    slots->occupied -= count;
  }
};

GpuMaterialStorage::GpuMaterialStorage(IRenderDevice& device)
    : m_device(device), m_slots(std::make_shared<Slots>())
{
  m_buffer = m_device.CreateBuffer({.size = materialStorageBytes,
          .usage = BufferUsage::Storage | BufferUsage::TransferDst | BufferUsage::TransferSrc,
          .memory = {.requiredAccess = MemoryAccess::GPURead | MemoryAccess::GPUWrite}});
}

GpuMaterialStorage::~GpuMaterialStorage()
{
  m_device.DestroyBuffer(m_buffer);
}

GpuMaterialStorage::Upload GpuMaterialStorage::Prepare(std::span<const std::byte> bytes)
{
  const auto size = bytes.size_bytes();
  if (!size || size % slotBytes)
    throw std::invalid_argument("Material GPU data must contain whole parameter slots");

  auto allocation = std::make_shared<GpuMaterialAllocation>();
  allocation->slots = m_slots;
  const auto count = size / slotBytes;
  {
    const std::scoped_lock lock(m_slots->mutex);
    if (count > m_slots->used.size())
      throw std::runtime_error("Material exceeds shared GPU parameter storage capacity");
    const auto free = std::search_n(m_slots->used.begin(), m_slots->used.end(), count, false);
    if (free == m_slots->used.end())
      throw std::runtime_error("Shared GPU material parameter storage is full");
    allocation->first = static_cast<std::size_t>(free - m_slots->used.begin());
    std::fill_n(free, count, true);
    m_slots->occupied += count;
    allocation->count = count;
  }
  const auto staging = m_device.CreateBuffer({.size = size, .usage = BufferUsage::TransferSrc,
      .initialData = bytes, .memory = {.requiredAccess = MemoryAccess::CPUWrite | MemoryAccess::GPURead}});
  const auto offset = allocation->first * slotBytes;
  return {staging, m_buffer, offset, size, std::move(allocation)};
}

std::uint64_t GpuMaterialStorage::GetUsedBytes() const
{
  const std::scoped_lock lock(m_slots->mutex);
  return m_slots->occupied * slotBytes;
}

void GpuMaterialStorage::Record(IRenderCommandList& commands, const Upload& upload) const
{
  commands.CopyBuffer(upload.staging, upload.destination, 0, upload.offset, upload.size);
  const BufferMemoryBarrier visibility{.buffer = upload.destination, .offset = upload.offset, .size = upload.size,
      .srcStageMask = PipelineStage::Transfer, .srcAccessMask = PipelineAccess::TransferWrite,
      .dstStageMask = {PipelineStage::VertexShader, PipelineStage::FragmentShader, PipelineStage::ComputeShader},
      .dstAccessMask = PipelineAccess::ShaderStorageRead};
  commands.PipelineBarrier({.bufferBarriers = std::span(&visibility, 1)});
}
}
