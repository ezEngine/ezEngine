#include <RendererVulkan/RendererVulkanPCH.h>

#include <Foundation/Profiling/Profiling.h>
#include <RendererVulkan/Device/DeviceVulkan.h>
#include <RendererVulkan/Pools/FencePoolVulkan.h>

vk::Device ezFencePoolVulkan::s_Device;
ezHybridArray<vk::Fence, 4> ezFencePoolVulkan::s_Fences;

void ezFencePoolVulkan::Initialize(vk::Device device)
{
  s_Device = device;
}

void ezFencePoolVulkan::DeInitialize()
{
  for (vk::Fence& fence : s_Fences)
  {
    s_Device.destroyFence(fence, nullptr);
  }
  s_Fences.Clear();
  s_Fences.Compact();

  s_Device = nullptr;
}

vk::Fence ezFencePoolVulkan::RequestFence()
{
  EZ_ASSERT_DEBUG(s_Device, "ezFencePoolVulkan::Initialize not called");
  if (!s_Fences.IsEmpty())
  {
    vk::Fence Fence = s_Fences.PeekBack();
    s_Fences.PopBack();
    return Fence;
  }
  else
  {
    vk::Fence fence;
    vk::FenceCreateInfo createInfo = {};
    VK_ASSERT_DEV(s_Device.createFence(&createInfo, nullptr, &fence));
    return fence;
  }
}

void ezFencePoolVulkan::ReclaimFence(vk::Fence& ref_fence)
{
  vk::Result fenceStatus = s_Device.getFenceStatus(ref_fence);
  if (fenceStatus == vk::Result::eNotReady)
  {
    // #TODO_VULKAN Workaround for fences that were waited for (and thus signaled) returning VK_NOT_READY if AMDs profiler is active.
    // The fence will simply take another round through the reclaim process and will eventually turn signaled.
    static_cast<ezGALDeviceVulkan*>(ezGALDevice::GetDefaultDevice())->ReclaimLater(ref_fence);
    return;
  }
  VK_ASSERT_DEV(fenceStatus);
  s_Device.resetFences(1, &ref_fence);
  EZ_ASSERT_DEBUG(s_Device, "ezFencePoolVulkan::Initialize not called");
  s_Fences.PushBack(ref_fence);
}

void ezFencePoolVulkan::ReclaimUnsignaledFence(vk::Fence& ref_fence)
{
  EZ_ASSERT_DEBUG(s_Device, "ezFencePoolVulkan::Initialize not called");
  EZ_ASSERT_DEV(s_Device.getFenceStatus(ref_fence) == vk::Result::eNotReady, "Only unsignaled fences can be reclaimed directly");
  s_Fences.PushBack(ref_fence);
  ref_fence = nullptr;
}


ezFenceQueueVulkan::ezFenceQueueVulkan(ezGALDeviceVulkan* pDevice)
  : m_Device(pDevice->GetVulkanDevice())
  , m_PendingFences(pDevice->GetAllocator())
{
}

ezFenceQueueVulkan::~ezFenceQueueVulkan()
{
  while (!m_PendingFences.IsEmpty())
  {
    WaitForNextFence(ezTime::MakeFromHours(1));
  }
}

ezGALFenceHandle ezFenceQueueVulkan::GetCurrentFenceHandle()
{
  return m_uiCurrentFenceCounter;
}

void ezFenceQueueVulkan::FenceSubmitted(vk::Fence vkFence)
{
  m_PendingFences.PushBack({vkFence, m_uiCurrentFenceCounter});
  m_uiCurrentFenceCounter++;
}

void ezFenceQueueVulkan::FlushReadyFences()
{
  while (!m_PendingFences.IsEmpty())
  {
    if (WaitForNextFence() == ezGALAsyncResult::Pending)
      return;
  }
}

ezEnum<ezGALAsyncResult> ezFenceQueueVulkan::GetFenceResult(ezGALFenceHandle hFence, ezTime timeout /*= ezTime::MakeZero()*/)
{
  if (hFence <= m_uiReachedFenceCounter)
    return ezGALAsyncResult::Ready;

  EZ_ASSERT_DEBUG(hFence <= m_uiCurrentFenceCounter, "Invalid fence handle");

  while (!m_PendingFences.IsEmpty() && m_PendingFences[0].m_hFence <= hFence)
  {
    const ezTime start = ezTime::Now();
    ezEnum<ezGALAsyncResult> res = WaitForNextFence(timeout);
    if (res == ezGALAsyncResult::Pending)
      return res;

    const ezTime end = ezTime::Now();
    // Clamp timeout to zero as zero is considered no wait.
    timeout = ezMath::Max(timeout - (end - start), ezTime::MakeZero());
  }

  return hFence <= m_uiReachedFenceCounter ? ezGALAsyncResult::Ready : ezGALAsyncResult::Pending;
}

ezEnum<ezGALAsyncResult> ezFenceQueueVulkan::WaitForNextFence(ezTime timeout /*= ezTime::MakeZero()*/)
{
  vk::Result fenceStatus;
  {
    EZ_PROFILE_SCOPE("getFenceStatus");
    fenceStatus = m_Device.getFenceStatus(m_PendingFences[0].m_vkFence);
  }
  if (fenceStatus == vk::Result::eSuccess)
  {
    m_uiReachedFenceCounter = m_PendingFences[0].m_hFence;
    m_PendingFences.PopFront();
    return ezGALAsyncResult::Ready;
  }

  EZ_ASSERT_DEBUG(fenceStatus == vk::Result::eNotReady, "getFenceStatus returned {}", vk::to_string(fenceStatus).c_str());
  if (fenceStatus == vk::Result::eNotReady && timeout.IsPositive())
  {
    fenceStatus = m_Device.waitForFences(1, &m_PendingFences[0].m_vkFence, true, static_cast<ezUInt64>(timeout.GetNanoseconds()));
    if (fenceStatus == vk::Result::eTimeout)
      return ezGALAsyncResult::Pending;

    EZ_ASSERT_DEBUG(fenceStatus == vk::Result::eSuccess, "waitForFences returned {}", vk::to_string(fenceStatus).c_str());

    m_uiReachedFenceCounter = m_PendingFences[0].m_hFence;
    m_PendingFences.PopFront();
    return ezGALAsyncResult::Ready;
  }
  return ezGALAsyncResult::Pending;
}
