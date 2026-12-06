#include <RendererVulkan/RendererVulkanPCH.h>

#include <Foundation/Memory/MemoryTracker.h>
#include <Foundation/Platform/Win/Utils/IncludeWindows.h>
#include <Foundation/Threading/AtomicInteger.h>
#include <Foundation/Types/UniquePtr.h>
#include <Foundation/Utilities/Stats.h>

#define VMA_VULKAN_VERSION 1001000
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1
#define VMA_STATS_STRING_ENABLED 1


//
// #define VMA_DEBUG_LOG(format, ...)   \
//  do                                 \
//  {                                  \
//    ezStringBuilder tmp;             \
//    tmp.Printf(format, __VA_ARGS__); \
//    ezLog::Error("{}", tmp);         \
//  } while (false)

#include <RendererVulkan/MemoryAllocator/MemoryAllocatorVulkan.h>

#define VMA_IMPLEMENTATION

#ifndef VA_IGNORE_THIS_FILE
#  define VA_INCLUDE_HIDDEN <vk_mem_alloc.h>
#else
#  define VA_INCLUDE_HIDDEN ""
#endif

#include VA_INCLUDE_HIDDEN

static_assert(VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::DedicatedMemory);
static_assert(VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::NeverAllocate);
static_assert(VMA_ALLOCATION_CREATE_MAPPED_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::Mapped);
static_assert(VMA_ALLOCATION_CREATE_CAN_ALIAS_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::CanAlias);
static_assert(VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::HostAccessSequentialWrite);
static_assert(VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::HostAccessRandom);
static_assert(VMA_ALLOCATION_CREATE_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::AllowTransferInstead);
static_assert(VMA_ALLOCATION_CREATE_STRATEGY_MIN_MEMORY_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::StrategyMinMemory);
static_assert(VMA_ALLOCATION_CREATE_STRATEGY_MIN_TIME_BIT == (ezUInt32)ezVulkanAllocationCreateFlags::StrategyMinTime);

static_assert(VMA_MEMORY_USAGE_UNKNOWN == (ezUInt32)ezVulkanMemoryUsage::Unknown);
static_assert(VMA_MEMORY_USAGE_GPU_LAZILY_ALLOCATED == (ezUInt32)ezVulkanMemoryUsage::GpuLazilyAllocated);
static_assert(VMA_MEMORY_USAGE_AUTO == (ezUInt32)ezVulkanMemoryUsage::Auto);
static_assert(VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE == (ezUInt32)ezVulkanMemoryUsage::AutoPreferDevice);
static_assert(VMA_MEMORY_USAGE_AUTO_PREFER_HOST == (ezUInt32)ezVulkanMemoryUsage::AutoPreferHost);

static_assert(sizeof(ezVulkanAllocation) == sizeof(VmaAllocation));

static_assert(sizeof(ezVulkanAllocationInfo) == sizeof(VmaAllocationInfo));

EZ_DEFINE_AS_POD_TYPE(VkExportMemoryAllocateInfo);

namespace ezMemoryAllocatorVulkanInternal
{
  struct ExportedSharedPool
  {
    VmaPool m_pool = nullptr;
    ezUniquePtr<vk::ExportMemoryAllocateInfo> m_exportInfo; // must outlive the pool and remain at the same address.
#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
    ezUniquePtr<vk::ExportMemoryWin32HandleInfoKHR> m_exportInfoWin32;
#endif
  };
} // namespace ezMemoryAllocatorVulkanInternal

struct ezMemoryAllocatorVulkan::Impl
{
  Impl(ezAllocator* pAllocator)
    : m_pAllocator(pAllocator)
    , m_exportedSharedPools(pAllocator)
  {
  }

  ezAllocator* m_pAllocator = nullptr;
  VmaAllocator m_allocator;
  ezMutex m_exportedSharedPoolsMutex;
  ezHashTable<uint32_t, ezMemoryAllocatorVulkanInternal::ExportedSharedPool> m_exportedSharedPools;

  ezAllocatorId m_GpuMemoryAllocatorId;
  ezAllocatorId m_ImageMemoryAllocatorId;
  ezAllocatorId m_BufferMemoryAllocatorId;
  ezAllocator::Stats m_GpuMemoryAllocatorStats;
  ezUInt32 m_uiLastGpuAllocationCount = 0;
  ezAtomicInteger64 m_iImageAllocationBytes = 0;
  ezAtomicInteger64 m_iBufferAllocationBytes = 0;
};

using ExportedSharedPool = ezMemoryAllocatorVulkanInternal::ExportedSharedPool;

ezMemoryAllocatorVulkan::Impl* ezMemoryAllocatorVulkan::s_pImpl = nullptr;

vk::Result ezMemoryAllocatorVulkan::Initialize(ezAllocator* pAllocator, vk::PhysicalDevice physicalDevice, vk::Device device, vk::Instance instance, PFN_vkGetInstanceProcAddr instanceProcAddr, PFN_vkGetDeviceProcAddr deviceProcAddr)
{
  EZ_ASSERT_DEV(s_pImpl == nullptr, "ezMemoryAllocatorVulkan::Initialize was already called");
  s_pImpl = EZ_NEW(pAllocator, Impl, pAllocator);

  VmaVulkanFunctions vulkanFunctions = {};
  vulkanFunctions.vkGetInstanceProcAddr = instanceProcAddr;
  vulkanFunctions.vkGetDeviceProcAddr = deviceProcAddr;

  VmaAllocatorCreateInfo allocatorCreateInfo = {};
  allocatorCreateInfo.vulkanApiVersion = VK_API_VERSION_1_1;
  allocatorCreateInfo.physicalDevice = physicalDevice;
  allocatorCreateInfo.device = device;
  allocatorCreateInfo.instance = instance;
  allocatorCreateInfo.pVulkanFunctions = &vulkanFunctions;

  vk::Result res = (vk::Result)vmaCreateAllocator(&allocatorCreateInfo, &s_pImpl->m_allocator);
  if (res != vk::Result::eSuccess)
  {
    EZ_DELETE(pAllocator, s_pImpl);
    return res;
  }

  s_pImpl->m_GpuMemoryAllocatorId = ezMemoryTracker::RegisterAllocator("Vulkan GPU Memory", ezAllocatorTrackingMode::AllocationStats, ezAllocatorId());
  s_pImpl->m_ImageMemoryAllocatorId = ezMemoryTracker::RegisterAllocator("Images", ezAllocatorTrackingMode::AllocationStats, s_pImpl->m_GpuMemoryAllocatorId);
  s_pImpl->m_BufferMemoryAllocatorId = ezMemoryTracker::RegisterAllocator("Buffers", ezAllocatorTrackingMode::AllocationStats, s_pImpl->m_GpuMemoryAllocatorId);
  UpdateStats();

  return res;
}

void ezMemoryAllocatorVulkan::DeInitialize()
{
  EZ_ASSERT_DEV(s_pImpl != nullptr, "ezMemoryAllocatorVulkan is not initialized.");

  for (auto it : s_pImpl->m_exportedSharedPools)
  {
    vmaDestroyPool(s_pImpl->m_allocator, it.Value().m_pool);
  }
  s_pImpl->m_exportedSharedPools.Clear();

  // Uncomment below to debug leaks in VMA.
  // char* pStats = nullptr;
  // vmaBuildStatsString(s_pImpl->m_allocator, &pStats, true);
  // vmaFreeStatsString(s_pImpl->m_allocator, pStats);

  vmaDestroyAllocator(s_pImpl->m_allocator);

  ezMemoryTracker::DeregisterAllocator(s_pImpl->m_BufferMemoryAllocatorId);
  ezMemoryTracker::DeregisterAllocator(s_pImpl->m_ImageMemoryAllocatorId);
  ezMemoryTracker::DeregisterAllocator(s_pImpl->m_GpuMemoryAllocatorId);

  ezAllocator* pAllocator = s_pImpl->m_pAllocator;
  EZ_DELETE(pAllocator, s_pImpl);
}

vk::Result ezMemoryAllocatorVulkan::CreateImage(const vk::ImageCreateInfo& imageCreateInfo, const ezVulkanAllocationCreateInfo& allocationCreateInfo, vk::Image& out_image, ezVulkanAllocation& out_pAlloc, ezVulkanAllocationInfo* pAllocInfo)
{
  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = (VmaMemoryUsage)allocationCreateInfo.m_usage.GetValue();
  allocCreateInfo.flags = allocationCreateInfo.m_flags.GetValue() | VMA_ALLOCATION_CREATE_USER_DATA_COPY_STRING_BIT;
  allocCreateInfo.pUserData = (void*)allocationCreateInfo.m_pUserData;

  if (allocationCreateInfo.m_bExportSharedAllocation)
  {
    allocCreateInfo.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

    EZ_LOCK(s_pImpl->m_exportedSharedPoolsMutex);

    uint32_t memoryTypeIndex = 0;
    if (auto res = vmaFindMemoryTypeIndexForImageInfo(s_pImpl->m_allocator, reinterpret_cast<const VkImageCreateInfo*>(&imageCreateInfo), &allocCreateInfo, &memoryTypeIndex); res != VK_SUCCESS)
    {
      return (vk::Result)res;
    }

    ExportedSharedPool* pool = s_pImpl->m_exportedSharedPools.GetValue(memoryTypeIndex);
    if (pool == nullptr)
    {
      ExportedSharedPool newPool;
      {
        newPool.m_exportInfo = EZ_NEW(s_pImpl->m_pAllocator, vk::ExportMemoryAllocateInfo);
        vk::ExportMemoryAllocateInfo& exportInfo = *newPool.m_exportInfo.Borrow();
#if EZ_ENABLED(EZ_PLATFORM_LINUX)
        exportInfo.handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueFd;
#elif EZ_ENABLED(EZ_PLATFORM_WINDOWS)
        newPool.m_exportInfoWin32 = EZ_NEW(s_pImpl->m_pAllocator, vk::ExportMemoryWin32HandleInfoKHR);
        vk::ExportMemoryWin32HandleInfoKHR& exportInfoWin = *newPool.m_exportInfoWin32.Borrow();
        exportInfoWin.dwAccess = GENERIC_ALL;

        exportInfo.handleTypes = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueWin32;
        exportInfo.pNext = &exportInfoWin;
#else
        EZ_ASSERT_NOT_IMPLEMENTED
#endif
      }

      VmaPoolCreateInfo poolCreateInfo = {};
      poolCreateInfo.memoryTypeIndex = memoryTypeIndex;
      poolCreateInfo.pMemoryAllocateNext = newPool.m_exportInfo.Borrow();

      if (auto res = vmaCreatePool(s_pImpl->m_allocator, &poolCreateInfo, &newPool.m_pool); res != VK_SUCCESS)
      {
        return (vk::Result)res;
      }
      s_pImpl->m_exportedSharedPools.Insert(memoryTypeIndex, std::move(newPool));
      pool = s_pImpl->m_exportedSharedPools.GetValue(memoryTypeIndex);
    }

    allocCreateInfo.pool = pool->m_pool;
  }

  const vk::Result result = (vk::Result)vmaCreateImage(s_pImpl->m_allocator, reinterpret_cast<const VkImageCreateInfo*>(&imageCreateInfo), &allocCreateInfo, reinterpret_cast<VkImage*>(&out_image), reinterpret_cast<VmaAllocation*>(&out_pAlloc), reinterpret_cast<VmaAllocationInfo*>(pAllocInfo));
  if (result == vk::Result::eSuccess)
  {
    const ezVulkanAllocationInfo allocInfo = pAllocInfo != nullptr ? *pAllocInfo : GetAllocationInfo(out_pAlloc);
    s_pImpl->m_iImageAllocationBytes.Add(static_cast<ezInt64>(allocInfo.m_size));
  }
  return result;
}

void ezMemoryAllocatorVulkan::DestroyImage(vk::Image& ref_image, ezVulkanAllocation& ref_pAlloc)
{
  const ezVulkanAllocationInfo allocInfo = GetAllocationInfo(ref_pAlloc);
  s_pImpl->m_iImageAllocationBytes.Subtract(static_cast<ezInt64>(allocInfo.m_size));
  vmaSetAllocationUserData(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(ref_pAlloc), nullptr);
  vmaDestroyImage(s_pImpl->m_allocator, reinterpret_cast<VkImage&>(ref_image), reinterpret_cast<VmaAllocation&>(ref_pAlloc));
  ref_image = nullptr;
  ref_pAlloc = nullptr;
}

vk::Result ezMemoryAllocatorVulkan::CreateBuffer(const vk::BufferCreateInfo& bufferCreateInfo, const ezVulkanAllocationCreateInfo& allocationCreateInfo, vk::Buffer& out_buffer, ezVulkanAllocation& out_pAlloc, ezVulkanAllocationInfo* pAllocInfo)
{
  VmaAllocationCreateInfo allocCreateInfo = {};
  allocCreateInfo.usage = (VmaMemoryUsage)allocationCreateInfo.m_usage.GetValue();
  allocCreateInfo.flags = allocationCreateInfo.m_flags.GetValue() | VMA_ALLOCATION_CREATE_USER_DATA_COPY_STRING_BIT;
  allocCreateInfo.pUserData = (void*)allocationCreateInfo.m_pUserData;

  const vk::Result result = (vk::Result)vmaCreateBuffer(s_pImpl->m_allocator, reinterpret_cast<const VkBufferCreateInfo*>(&bufferCreateInfo), &allocCreateInfo, reinterpret_cast<VkBuffer*>(&out_buffer), reinterpret_cast<VmaAllocation*>(&out_pAlloc), reinterpret_cast<VmaAllocationInfo*>(pAllocInfo));
  if (result == vk::Result::eSuccess)
  {
    const ezVulkanAllocationInfo allocInfo = pAllocInfo != nullptr ? *pAllocInfo : GetAllocationInfo(out_pAlloc);
    s_pImpl->m_iBufferAllocationBytes.Add(static_cast<ezInt64>(allocInfo.m_size));
  }
  return result;
}

void ezMemoryAllocatorVulkan::DestroyBuffer(vk::Buffer& ref_buffer, ezVulkanAllocation& ref_pAlloc)
{
  const ezVulkanAllocationInfo allocInfo = GetAllocationInfo(ref_pAlloc);
  s_pImpl->m_iBufferAllocationBytes.Subtract(static_cast<ezInt64>(allocInfo.m_size));
  vmaSetAllocationUserData(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(ref_pAlloc), nullptr);
  vmaDestroyBuffer(s_pImpl->m_allocator, reinterpret_cast<VkBuffer&>(ref_buffer), reinterpret_cast<VmaAllocation&>(ref_pAlloc));
  ref_buffer = nullptr;
  ref_pAlloc = nullptr;
}

ezVulkanAllocationInfo ezMemoryAllocatorVulkan::GetAllocationInfo(ezVulkanAllocation pAlloc)
{
  VmaAllocationInfo info;
  vmaGetAllocationInfo(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), &info);

  return reinterpret_cast<ezVulkanAllocationInfo&>(info);
}

vk::MemoryPropertyFlags ezMemoryAllocatorVulkan::GetAllocationFlags(ezVulkanAllocation pAlloc)
{
  VkMemoryPropertyFlags memPropFlags;
  vmaGetAllocationMemoryProperties(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), &memPropFlags);
  return reinterpret_cast<vk::MemoryPropertyFlags&>(memPropFlags);
}

void ezMemoryAllocatorVulkan::SetAllocationUserData(ezVulkanAllocation pAlloc, const char* pUserData)
{
  vmaSetAllocationUserData(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), (void*)pUserData);
}

vk::Result ezMemoryAllocatorVulkan::MapMemory(ezVulkanAllocation pAlloc, void** pData)
{
  return (vk::Result)vmaMapMemory(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), pData);
}

void ezMemoryAllocatorVulkan::UnmapMemory(ezVulkanAllocation pAlloc)
{
  vmaUnmapMemory(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc));
}

vk::Result ezMemoryAllocatorVulkan::FlushAllocation(ezVulkanAllocation pAlloc, vk::DeviceSize offset, vk::DeviceSize size)
{
  return (vk::Result)vmaFlushAllocation(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), offset, size);
}

vk::Result ezMemoryAllocatorVulkan::InvalidateAllocation(ezVulkanAllocation pAlloc, vk::DeviceSize offset, vk::DeviceSize size)
{
  return (vk::Result)vmaInvalidateAllocation(s_pImpl->m_allocator, reinterpret_cast<VmaAllocation&>(pAlloc), offset, size);
}

EZ_DEFINE_AS_POD_TYPE(VmaBudget);

ezVulkanMemoryStatistics ezMemoryAllocatorVulkan::GetStats()
{
  ezVulkanMemoryStatistics stats;
  const ezUInt32 uiHeapCount = s_pImpl->m_allocator->GetMemoryHeapCount();
  ezHybridArray<VmaBudget, 4> budgets;
  budgets.SetCount(uiHeapCount);
  vmaGetHeapBudgets(s_pImpl->m_allocator, budgets.GetData());
  for (ezUInt32 i = 0; i < uiHeapCount; ++i)
  {
    const VmaBudget& budget = budgets[i];
    stats.m_uiBlockCount += budget.statistics.blockCount;
    stats.m_uiAllocationCount += budget.statistics.allocationCount;
    stats.m_uiBlockBytes += (ezUInt64)budget.statistics.blockBytes;
    stats.m_uiAllocationBytes += (ezUInt64)budget.statistics.allocationBytes;
  }
  return stats;
}

void ezMemoryAllocatorVulkan::UpdateStats()
{
  const ezVulkanMemoryStatistics stats = GetStats();
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  ezStats::SetStat("Vulkan/BlockCount", stats.m_uiBlockCount);
  ezStats::SetStat("Vulkan/AllocationCount", stats.m_uiAllocationCount);
  ezStats::SetStat("Vulkan/BlockBytes", stats.m_uiBlockBytes);
  ezStats::SetStat("Vulkan/AllocationBytes", stats.m_uiAllocationBytes);
#endif

  if (stats.m_uiAllocationCount > s_pImpl->m_uiLastGpuAllocationCount)
    s_pImpl->m_GpuMemoryAllocatorStats.m_uiNumAllocations += stats.m_uiAllocationCount - s_pImpl->m_uiLastGpuAllocationCount;
  else
    s_pImpl->m_GpuMemoryAllocatorStats.m_uiNumDeallocations += s_pImpl->m_uiLastGpuAllocationCount - stats.m_uiAllocationCount;

  s_pImpl->m_uiLastGpuAllocationCount = stats.m_uiAllocationCount;
  s_pImpl->m_GpuMemoryAllocatorStats.m_uiAllocationSize = stats.m_uiBlockBytes;
  ezMemoryTracker::SetAllocatorStats(s_pImpl->m_GpuMemoryAllocatorId, s_pImpl->m_GpuMemoryAllocatorStats);

  ezAllocator::Stats imageStats;
  imageStats.m_uiAllocationSize = static_cast<ezUInt64>(static_cast<ezInt64>(s_pImpl->m_iImageAllocationBytes));
  ezMemoryTracker::SetAllocatorStats(s_pImpl->m_ImageMemoryAllocatorId, imageStats);

  ezAllocator::Stats bufferStats;
  bufferStats.m_uiAllocationSize = static_cast<ezUInt64>(static_cast<ezInt64>(s_pImpl->m_iBufferAllocationBytes));
  ezMemoryTracker::SetAllocatorStats(s_pImpl->m_BufferMemoryAllocatorId, bufferStats);
}
