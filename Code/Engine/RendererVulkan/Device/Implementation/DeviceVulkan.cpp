#include <RendererVulkan/RendererVulkanPCH.h>

#if EZ_ENABLED(EZ_PLATFORM_WINDOWS)
#  include <Foundation/Platform/Win/Utils/IncludeWindows.h>
#endif

#include <Core/System/Window.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Reflection/ReflectionUtils.h>
#include <Foundation/Utilities/Stats.h>
#include <RendererFoundation/CommandEncoder/CommandEncoder.h>
#include <RendererFoundation/Device/DeviceFactory.h>
#include <RendererFoundation/Device/SwapChain.h>
#include <RendererFoundation/Profiling/Profiling.h>
#include <RendererFoundation/RendererReflection.h>
#include <RendererVulkan/Cache/ResourceCacheVulkan.h>
#include <RendererVulkan/CommandEncoder/CommandEncoderImplVulkan.h>
#include <RendererVulkan/Device/DeviceVulkan.h>
#include <RendererVulkan/Device/InitContext.h>
#include <RendererVulkan/Device/SwapChainVulkan.h>
#include <RendererVulkan/Device/ezVulkanInitInterface.h>
#include <RendererVulkan/Pools/CommandBufferPoolVulkan.h>
#include <RendererVulkan/Pools/DescriptorSetPoolVulkan.h>
#include <RendererVulkan/Pools/FencePoolVulkan.h>
#include <RendererVulkan/Pools/QueryPoolVulkan.h>
#include <RendererVulkan/Pools/SemaphorePoolVulkan.h>
#include <RendererVulkan/Pools/StagingBufferPoolVulkan.h>
#include <RendererVulkan/Pools/TransientDescriptorSetPoolVulkan.h>
#include <RendererVulkan/Resources/BufferVulkan.h>
#include <RendererVulkan/Resources/ReadbackBufferVulkan.h>
#include <RendererVulkan/Resources/ReadbackTextureVulkan.h>
#include <RendererVulkan/Resources/RenderTargetViewVulkan.h>
#include <RendererVulkan/Resources/SharedTextureVulkan.h>
#include <RendererVulkan/Resources/TextureVulkan.h>
#include <RendererVulkan/Shader/BindGroupLayoutVulkan.h>
#include <RendererVulkan/Shader/BindGroupVulkan.h>
#include <RendererVulkan/Shader/PipelineLayoutVulkan.h>
#include <RendererVulkan/Shader/ShaderVulkan.h>
#include <RendererVulkan/Shader/VertexDeclarationVulkan.h>
#include <RendererVulkan/State/ComputePipelineVulkan.h>
#include <RendererVulkan/State/GraphicsPipelineVulkan.h>
#include <RendererVulkan/State/StateVulkan.h>
#include <RendererVulkan/Utils/BarrierUtilsVulkan.h>
#include <RendererVulkan/Utils/ConversionUtilsVulkan.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)
#  include <RendererVulkan/Device/SharedImageSwapChainVulkan.h>
#endif

#if EZ_ENABLED(EZ_SUPPORTS_GLFW)
#  include <GLFW/glfw3.h>
#endif

#if EZ_ENABLED(EZ_PLATFORM_LINUX) || EZ_ENABLED(EZ_PLATFORM_ANDROID)
#  include <errno.h>
#  include <unistd.h>
#endif


EZ_DEFINE_AS_POD_TYPE(VkLayerProperties);

#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
namespace vk
{
  namespace detail
  {
    DispatchLoaderDynamic defaultDispatchLoaderDynamic;
  }
} // namespace vk
#endif

namespace
{
  VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity, VkDebugUtilsMessageTypeFlagsEXT messageType, const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData, void* pUserData)
  {
    switch (messageSeverity)
    {
      case VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT:
        ezLog::Debug("VK: {}", pCallbackData->pMessage);
        break;
      case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:
        ezLog::Dev("VK: {}", pCallbackData->pMessage);
        break;
      case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT:
        ezLog::Info("VK: {}", pCallbackData->pMessage);
        break;
      case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT:
        ezLog::Error("VK: {}", pCallbackData->pMessage);
        break;
      default:
        break;
    }
    // Only layers are allowed to return true here.
    return VK_FALSE;
  }

  bool isInstanceLayerPresent(const char* szLayerName)
  {
    uint32_t layerCount = 0;
    vk::enumerateInstanceLayerProperties(&layerCount, nullptr);

    ezDynamicArray<vk::LayerProperties> availableLayers;
    availableLayers.SetCount(layerCount);
    vk::enumerateInstanceLayerProperties(&layerCount, availableLayers.GetData());

    for (const auto& layerProperties : availableLayers)
    {
      if (strcmp(szLayerName, layerProperties.layerName) == 0)
      {
        return true;
      }
    }

    return false;
  }

  struct TextureStagingLayout
  {
    ezUInt32 m_uiRowPitch = 0;
    ezUInt32 m_uiSlicePitch = 0;
    vk::DeviceSize m_uiUploadSize = 0;
    ezUInt32 m_uiBufferRowLength = 0;
    ezUInt32 m_uiBufferImageHeight = 0;
  };

  TextureStagingLayout ComputeTextureStagingLayout(vk::Format format, const vk::Extent3D& imageExtent, const ezGALSystemMemoryDescription& data)
  {
    const ezUInt8 uiBlockSize = vk::blockSize(format);
    const auto blockExtent = vk::blockExtent(format);
    const VkExtent3D blockCount = {
      (imageExtent.width + blockExtent[0] - 1) / blockExtent[0],
      (imageExtent.height + blockExtent[1] - 1) / blockExtent[1],
      (imageExtent.depth + blockExtent[2] - 1) / blockExtent[2]};

    TextureStagingLayout layout;
    const ezUInt32 uiTightRowPitch = uiBlockSize * blockCount.width;
    layout.m_uiRowPitch = data.m_uiRowPitch;
    layout.m_uiSlicePitch = data.m_uiSlicePitch != 0 ? data.m_uiSlicePitch : layout.m_uiRowPitch * blockCount.height;

    EZ_ASSERT_DEV(layout.m_uiRowPitch >= uiTightRowPitch, "Row pitch is smaller than the required image row size.");
    EZ_ASSERT_DEV((layout.m_uiRowPitch % uiBlockSize) == 0, "Row pitch must be a multiple of the format block size.");
    EZ_ASSERT_DEV(layout.m_uiSlicePitch >= layout.m_uiRowPitch * blockCount.height, "Slice pitch is smaller than the required image slice size.");
    EZ_ASSERT_DEV((layout.m_uiSlicePitch % layout.m_uiRowPitch) == 0, "Slice pitch must be a multiple of the row pitch.");

    layout.m_uiUploadSize = static_cast<vk::DeviceSize>(layout.m_uiSlicePitch) * blockCount.depth;
    EZ_ASSERT_DEV(data.m_pData.GetCount() >= layout.m_uiUploadSize, "Not enough source data provided for the described row and slice pitch.");

    layout.m_uiBufferRowLength = blockExtent[0] * layout.m_uiRowPitch / uiBlockSize;
    layout.m_uiBufferImageHeight = blockExtent[1] * layout.m_uiSlicePitch / layout.m_uiRowPitch;
    return layout;
  }
} // namespace


ezInternal::NewInstance<ezGALDevice> CreateVulkanDevice(ezAllocator* pAllocator, const ezGALDeviceCreationDescription& description)
{
  return EZ_NEW(pAllocator, ezGALDeviceVulkan, description);
}

// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(RendererVulkan, DeviceFactoryVulkan)

ON_CORESYSTEMS_STARTUP
{
  ezGALDeviceFactory::RegisterCreatorFunc("Vulkan", &CreateVulkanDevice, "VULKAN", "ezShaderCompilerVulkan");
}

ON_CORESYSTEMS_SHUTDOWN
{
  ezGALDeviceFactory::UnregisterCreatorFunc("Vulkan");
}

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

ezGALDeviceVulkan::ezGALDeviceVulkan(const ezGALDeviceCreationDescription& Description)
  : ezGALDevice(Description)
{
}

ezGALDeviceVulkan::~ezGALDeviceVulkan() = default;

// Init & shutdown functions


vk::Result ezGALDeviceVulkan::SelectInstanceExtensions(ezDynamicArray<ezString>& extensions)
{
  // Fetch the list of extensions supported by the runtime.
  ezUInt32 extensionCount;
  VK_SUCCEED_OR_RETURN_LOG(vk::enumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr));
  ezDynamicArray<vk::ExtensionProperties> extensionProperties;
  extensionProperties.SetCount(extensionCount);
  VK_SUCCEED_OR_RETURN_LOG(vk::enumerateInstanceExtensionProperties(nullptr, &extensionCount, extensionProperties.GetData()));

  EZ_LOG_BLOCK("InstanceExtensions");
  for (auto& ext : extensionProperties)
  {
    ezLog::Debug("{}", ext.extensionName.data());
  }

  // Add a specific extension to the list of extensions to be enabled, if it is supported.
  auto AddExtIfSupported = [&](const char* extensionName, bool& enableFlag) -> vk::Result
  {
    auto it = std::find_if(begin(extensionProperties), end(extensionProperties), [&](const vk::ExtensionProperties& prop)
      { return ezStringUtils::IsEqual(prop.extensionName.data(), extensionName); });
    if (it != end(extensionProperties))
    {
      extensions.PushBack(extensionName);
      enableFlag = true;
      return vk::Result::eSuccess;
    }
    enableFlag = false;
    return vk::Result::eErrorExtensionNotPresent;
  };

  VK_SUCCEED_OR_RETURN_LOG(AddExtIfSupported(VK_KHR_SURFACE_EXTENSION_NAME, m_Extensions.m_bSurface));
#if EZ_ENABLED(EZ_SUPPORTS_GLFW)
  uint32_t iNumGlfwExtensions = 0;
  const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&iNumGlfwExtensions);
  bool dummy = false;
  for (uint32_t i = 0; i < iNumGlfwExtensions; ++i)
  {
    VK_SUCCEED_OR_RETURN_LOG(AddExtIfSupported(glfwExtensions[i], dummy));
  }
#elif defined(VK_USE_PLATFORM_WIN32_KHR)
  VK_SUCCEED_OR_RETURN_LOG(AddExtIfSupported(VK_KHR_WIN32_SURFACE_EXTENSION_NAME, m_Extensions.m_bWin32Surface));
#elif defined(VK_USE_PLATFORM_ANDROID_KHR)
  VK_SUCCEED_OR_RETURN_LOG(AddExtIfSupported(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME, m_Extensions.m_bAndroidSurface));
#else
#  error "Vulkan platform not supported"
#endif


#if EZ_ENABLED(EZ_PLATFORM_LINUX)
  AddExtIfSupported(VK_KHR_XCB_SURFACE_EXTENSION_NAME, m_Extensions.m_bSurfaceXcb);
#endif

  AddExtIfSupported(VK_EXT_DEBUG_UTILS_EXTENSION_NAME, m_Extensions.m_bDebugUtils);
  m_Extensions.m_bDebugUtilsMarkers = m_Extensions.m_bDebugUtils;

  AddExtIfSupported(VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME, m_Extensions.m_bExternalMemoryCapabilities);
  AddExtIfSupported(VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME, m_Extensions.m_bExternalSemaphoreCapabilities);
  AddExtIfSupported(VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME, m_Extensions.m_bExternalFenceCapabilities);
  AddExtIfSupported(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, m_Extensions.m_bPhysicalDeviceProperties2);
  AddExtIfSupported(VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, m_Extensions.m_bSurfaceCapabilities2);
  AddExtIfSupported(VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME, m_Extensions.m_bSurfaceMaintenance1);

  // Allow OpenXR to extend instance extensions (for vulkan_enable v1)
  if (ezVulkanInitInterface* pInitInterface = ezSingletonRegistry::GetSingletonInstance<ezVulkanInitInterface>())
  {
    pInitInterface->ExtendInstanceExtensions(extensionProperties, extensions);
  }

  return vk::Result::eSuccess;
}


vk::Result ezGALDeviceVulkan::SelectDeviceExtensions(vk::DeviceCreateInfo& deviceCreateInfo, ezDynamicArray<ezString>& extensions)
{
  // Fetch the list of extensions supported by the runtime.
  ezUInt32 extensionCount;
  VK_SUCCEED_OR_RETURN_LOG(m_PhysicalDevice.enumerateDeviceExtensionProperties(nullptr, &extensionCount, nullptr));
  ezDynamicArray<vk::ExtensionProperties> extensionProperties;
  extensionProperties.SetCount(extensionCount);
  VK_SUCCEED_OR_RETURN_LOG(m_PhysicalDevice.enumerateDeviceExtensionProperties(nullptr, &extensionCount, extensionProperties.GetData()));

  EZ_LOG_BLOCK("DeviceExtensions");
  for (auto& ext : extensionProperties)
  {
    ezLog::Debug("{}", ext.extensionName.data());
  }

  // Add a specific extension to the list of extensions to be enabled, if it is supported.
  auto AddExtIfSupported = [&](const char* extensionName, bool& enableFlag) -> vk::Result
  {
    auto it = std::find_if(begin(extensionProperties), end(extensionProperties), [&](const vk::ExtensionProperties& prop)
      { return ezStringUtils::IsEqual(prop.extensionName.data(), extensionName); });
    if (it != end(extensionProperties))
    {
      extensions.PushBack(extensionName);
      enableFlag = true;
      return vk::Result::eSuccess;
    }
    enableFlag = false;
    ezLog::Warning("Extension '{}' not supported", extensionName);
    return vk::Result::eErrorExtensionNotPresent;
  };

  VK_SUCCEED_OR_RETURN_LOG(AddExtIfSupported(VK_KHR_SWAPCHAIN_EXTENSION_NAME, m_Extensions.m_bDeviceSwapChain));
  AddExtIfSupported(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME, m_Extensions.m_bShaderViewportIndexLayer);

  vk::PhysicalDeviceFeatures2 features = GetPhysicalDeviceFeatures(&m_Extensions.m_borderColorEXT);
  m_SupportedStages =
    vk::PipelineStageFlagBits::eTopOfPipe |
    vk::PipelineStageFlagBits::eDrawIndirect |
    vk::PipelineStageFlagBits::eVertexInput |
    vk::PipelineStageFlagBits::eVertexShader |
    vk::PipelineStageFlagBits::eTessellationControlShader |
    vk::PipelineStageFlagBits::eTessellationEvaluationShader |
    vk::PipelineStageFlagBits::eGeometryShader |
    vk::PipelineStageFlagBits::eFragmentShader |
    vk::PipelineStageFlagBits::eEarlyFragmentTests |
    vk::PipelineStageFlagBits::eLateFragmentTests |
    vk::PipelineStageFlagBits::eColorAttachmentOutput |
    vk::PipelineStageFlagBits::eComputeShader |
    vk::PipelineStageFlagBits::eTransfer |
    vk::PipelineStageFlagBits::eBottomOfPipe |
    vk::PipelineStageFlagBits::eHost |
    vk::PipelineStageFlagBits::eAllGraphics |
    vk::PipelineStageFlagBits::eAllCommands;

  if (!features.features.geometryShader)
  {
    m_SupportedStages &= ~vk::PipelineStageFlags(vk::PipelineStageFlagBits::eGeometryShader);
    ezLog::Warning("Geometry shaders are not supported.");
    m_UnsupportedStages |= vk::PipelineStageFlagBits::eGeometryShader;
  }

  if (!features.features.tessellationShader)
  {
    m_SupportedStages &= ~vk::PipelineStageFlags(vk::PipelineStageFlagBits::eTessellationControlShader | vk::PipelineStageFlagBits::eTessellationEvaluationShader);
    ezLog::Warning("Tessellation shaders are not supported.");
    m_UnsupportedStages |= vk::PipelineStageFlagBits::eTessellationControlShader | vk::PipelineStageFlagBits::eTessellationEvaluationShader;
  }

  // Only use the extension if it allows us to not specify a format or we would need to create different samplers for every texture.
  if (m_Extensions.m_borderColorEXT.customBorderColors && m_Extensions.m_borderColorEXT.customBorderColorWithoutFormat)
  {
    AddExtIfSupported(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, m_Extensions.m_bBorderColorFloat);
    if (m_Extensions.m_bBorderColorFloat)
    {
      m_Extensions.m_borderColorEXT.pNext = const_cast<void*>(deviceCreateInfo.pNext);
      deviceCreateInfo.pNext = &m_Extensions.m_borderColorEXT;
    }
    else
    {
      ezLog::Warning("Custom border color samplers are not supported.");
    }
  }

  AddExtIfSupported(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, m_Extensions.m_bImageFormatList);

  // The extension has no feature struct that would need to be chained into the device, its presence is enough.
  AddExtIfSupported(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME, m_Extensions.m_bConservativeRasterization);

  AddExtIfSupported(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, m_Extensions.m_bTimelineSemaphore);

  if (m_Extensions.m_bTimelineSemaphore)
  {
    m_Extensions.m_timelineSemaphoresEXT.pNext = const_cast<void*>(deviceCreateInfo.pNext);
    deviceCreateInfo.pNext = &m_Extensions.m_timelineSemaphoresEXT;
    m_Extensions.m_timelineSemaphoresEXT.timelineSemaphore = true;
  }

  AddExtIfSupported(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, m_Extensions.m_bSynchronization2);
  if (m_Extensions.m_bSynchronization2)
  {
    m_Extensions.m_synchronization2Features.pNext = const_cast<void*>(deviceCreateInfo.pNext);
    deviceCreateInfo.pNext = &m_Extensions.m_synchronization2Features;
    m_Extensions.m_synchronization2Features.synchronization2 = true;
  }


  AddExtIfSupported(VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME, m_Extensions.m_bSwapchainMaintenance1);
  if (m_Extensions.m_bSwapchainMaintenance1)
  {
    m_Extensions.m_swapchainMaintenance1Features.pNext = const_cast<void*>(deviceCreateInfo.pNext);
    deviceCreateInfo.pNext = &m_Extensions.m_swapchainMaintenance1Features;
    m_Extensions.m_swapchainMaintenance1Features.swapchainMaintenance1 = true;
  }
  AddExtIfSupported(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, m_Extensions.m_bExternalMemory);
  AddExtIfSupported(VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME, m_Extensions.m_bExternalSemaphore);
#if EZ_ENABLED(EZ_PLATFORM_LINUX) || EZ_ENABLED(EZ_PLATFORM_ANDROID)
  AddExtIfSupported(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME, m_Extensions.m_bExternalMemoryFd);
  AddExtIfSupported(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME, m_Extensions.m_bExternalSemaphoreFd);
#  if EZ_ENABLED(EZ_PLATFORM_LINUX)
  {
    bool bExternalMemoryDmaBuf = false;
    bool bQueueFamilyForeign = false;
    AddExtIfSupported(VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME, bExternalMemoryDmaBuf);
    AddExtIfSupported(VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME, bQueueFamilyForeign);

    if (m_Extensions.m_bExternalMemoryFd && m_Extensions.m_bExternalSemaphoreFd && m_Extensions.m_bImageFormatList && bExternalMemoryDmaBuf && bQueueFamilyForeign)
    {
      AddExtIfSupported(VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME, m_Extensions.m_bImageDrmFormatModifier);
    }
  }
#  endif
#elif EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  AddExtIfSupported(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, m_Extensions.m_bExternalMemoryWin32);
  AddExtIfSupported(VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME, m_Extensions.m_bExternalSemaphoreWin32);

  // Requires VK_KHR_get_surface_capabilities2 on the instance.
  if (m_Extensions.m_bSurfaceCapabilities2)
  {
    AddExtIfSupported(VK_EXT_FULL_SCREEN_EXCLUSIVE_EXTENSION_NAME, m_Extensions.m_bFullScreenExclusive);
  }
#endif

  // Allow OpenXR to extend device extensions (for vulkan_enable v1)
  if (ezVulkanInitInterface* pInitInterface = ezSingletonRegistry::GetSingletonInstance<ezVulkanInitInterface>())
  {
    pInitInterface->ExtendDeviceExtensions(extensionProperties, extensions);
  }

  return vk::Result::eSuccess;
}

namespace
{
  /// Logs the information that is needed to make sense of driver specific bug reports.
  void LogPhysicalDeviceInfo(vk::PhysicalDevice physicalDevice)
  {
    EZ_LOG_BLOCK("Vulkan Device Info");

    const vk::PhysicalDeviceProperties props = physicalDevice.getProperties();
    ezLog::Info("Device: '{}', type: {}, vendor ID: 0x{}, device ID: 0x{}", props.deviceName.data(), vk::to_string(props.deviceType).c_str(), ezArgU(props.vendorID, 4, true, 16), ezArgU(props.deviceID, 4, true, 16));
    ezLog::Info("API version: {}.{}.{}, driver version: 0x{}", VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion), ezArgU(props.driverVersion, 8, true, 16));

    // The raw driver version is encoded differently by each vendor, the driver properties contain a readable version.
    ezUInt32 uiExtensionCount = 0;
    bool bDriverPropertiesSupported = false;
    if (physicalDevice.enumerateDeviceExtensionProperties(nullptr, &uiExtensionCount, nullptr) == vk::Result::eSuccess)
    {
      ezDynamicArray<vk::ExtensionProperties> extensions;
      extensions.SetCount(uiExtensionCount);
      if (physicalDevice.enumerateDeviceExtensionProperties(nullptr, &uiExtensionCount, extensions.GetData()) == vk::Result::eSuccess)
      {
        for (const vk::ExtensionProperties& ext : extensions)
        {
          if (ezStringUtils::IsEqual(ext.extensionName.data(), VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME))
          {
            bDriverPropertiesSupported = true;
            break;
          }
        }
      }
    }

    if (bDriverPropertiesSupported)
    {
      vk::PhysicalDeviceDriverProperties driverProps;
      vk::PhysicalDeviceProperties2 props2;
      props2.pNext = &driverProps;
      physicalDevice.getProperties2(&props2);
      ezLog::Info("Driver: {} ({}), {}", driverProps.driverName.data(), vk::to_string(driverProps.driverID).c_str(), driverProps.driverInfo.data());
    }

    const vk::PhysicalDeviceMemoryProperties memProps = physicalDevice.getMemoryProperties();
    for (ezUInt32 i = 0; i < memProps.memoryHeapCount; ++i)
    {
      const vk::MemoryHeap& heap = memProps.memoryHeaps[i];
      ezLog::Info("Memory heap {}: {} MB{}", i, heap.size / (1024 * 1024), (heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal) ? " (device local)" : "");
    }
  }
} // namespace

ezStringView ezGALDeviceVulkan::GetRendererPlatform()
{
  return "Vulkan";
}

ezResult ezGALDeviceVulkan::InitPlatform()
{
  EZ_LOG_BLOCK("ezGALDeviceVulkan::InitPlatform");

#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
  vk::detail::defaultDispatchLoaderDynamic.init();
#endif
  ezVulkanInitInterface* pInitInterface = ezSingletonRegistry::GetSingletonInstance<ezVulkanInitInterface>();
  const char* layers[] = {"VK_LAYER_KHRONOS_validation"};
  {
    // Create instance
    // We require Vulkan 1.1 because of three features:
    // 1. Descriptor set pools return vk::Result::eErrorOutOfPoolMemory if exhausted. Removing the requirement to count usage yourself.
    // 2. Viewport height can be negative which performs y-inversion of the clip-space to framebuffer-space transform.
    // 3. Vulkan 1.0 is a pain to work with.
    vk::ApplicationInfo applicationInfo = {};
    applicationInfo.apiVersion = VK_API_VERSION_1_1;
    applicationInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0); // TODO put ezEngine version here
    applicationInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);      // TODO put ezEngine version here
    applicationInfo.pApplicationName = "ezEngine";
    applicationInfo.pEngineName = "ezEngine";

    ezHybridArray<ezString, 8> instanceExtensions;
    VK_SUCCEED_OR_RETURN_EZ_FAILURE(SelectInstanceExtensions(instanceExtensions));
    ezHybridArray<const char*, 6> instanceExtensionsPtr;
    for (const ezString& ext : instanceExtensions)
      instanceExtensionsPtr.PushBack(ext.GetData());

    vk::InstanceCreateInfo instanceCreateInfo;
    // enabling support for win32 surfaces
    instanceCreateInfo.pApplicationInfo = &applicationInfo;

    instanceCreateInfo.enabledExtensionCount = instanceExtensionsPtr.GetCount();
    instanceCreateInfo.ppEnabledExtensionNames = instanceExtensionsPtr.GetData();

    instanceCreateInfo.enabledLayerCount = 0;

    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    const char* szValidationLayerName = "VK_LAYER_KHRONOS_validation";

    const VkBool32 bValidateCore = VK_TRUE;
    const VkBool32 bValidateSync = VK_TRUE;
    const VkBool32 bThreadSafety = VK_TRUE;
    const char* szDebugAction[] = {"VK_DBG_LAYER_ACTION_LOG_MSG"};
    const char* szReportFlags[] = {"info", "warn", "perf", "error"};
    const VkBool32 bEnableMessageLimit = VK_TRUE;
    const ezUInt32 uiDuplicateMessageLimit = 3;

    const VkLayerSettingEXT settings[] = {
      {szValidationLayerName, "validate_core", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &bValidateCore},
      {szValidationLayerName, "validate_sync", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &bValidateSync},
      {szValidationLayerName, "thread_safety", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &bThreadSafety},
      {szValidationLayerName, "debug_action", VK_LAYER_SETTING_TYPE_STRING_EXT, 1, szDebugAction},
      {szValidationLayerName, "report_flags", VK_LAYER_SETTING_TYPE_STRING_EXT, EZ_ARRAY_SIZE(szReportFlags), szReportFlags},
      {szValidationLayerName, "enable_message_limit", VK_LAYER_SETTING_TYPE_BOOL32_EXT, 1, &bEnableMessageLimit},
      {szValidationLayerName, "duplicate_message_limit", VK_LAYER_SETTING_TYPE_UINT32_EXT, 1, &uiDuplicateMessageLimit}};

    VkLayerSettingsCreateInfoEXT layerSettingsCreateInfo = {
      VK_STRUCTURE_TYPE_LAYER_SETTINGS_CREATE_INFO_EXT, nullptr, EZ_ARRAY_SIZE(settings), settings};

    if (m_Description.m_bDebugDevice)
    {
      debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
      debugCreateInfo.messageSeverity = /*VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |*/ VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
      debugCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
      debugCreateInfo.pfnUserCallback = debugCallback;
      debugCreateInfo.pUserData = nullptr;

      if (isInstanceLayerPresent(layers[0]))
      {
        instanceCreateInfo.enabledLayerCount = EZ_ARRAY_SIZE(layers);
        instanceCreateInfo.ppEnabledLayerNames = layers;
      }
      else
      {
        ezLog::Dev("The Khronos validation layer is not supported on this device. Will run without validation layer.");
      }

      if (m_Extensions.m_bDebugUtils)
      {
        debugCreateInfo.pNext = instanceCreateInfo.pNext;
        instanceCreateInfo.pNext = &debugCreateInfo;
      }

      // Force enable synchronization validation on any platform.
      layerSettingsCreateInfo.pNext = instanceCreateInfo.pNext;
      instanceCreateInfo.pNext = &layerSettingsCreateInfo;
    }

    if (pInitInterface)
    {
      m_Instance = pInitInterface->CreateInstance(instanceCreateInfo);
    }
    if (!m_Instance)
    {
      m_Instance = vk::createInstance(instanceCreateInfo);
    }
#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
    vk::detail::defaultDispatchLoaderDynamic.init(m_Instance);
#endif
    m_DispatchContext.InitInstance(m_Instance, &m_Extensions);
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
    if (m_Extensions.m_bDebugUtils)
    {
      vk::DebugUtilsMessengerCreateInfoEXT createInfo(debugCreateInfo);
      m_DebugMessenger = m_Instance.createDebugUtilsMessengerEXT(createInfo, nullptr, m_DispatchContext);
    }
#endif

    if (!m_Instance)
    {
      ezLog::Error("Failed to create Vulkan instance!");
      return EZ_FAILURE;
    }
  }

  if (pInitInterface)
  {
    m_PhysicalDevice = pInitInterface->GetPhysicalDevice(m_Instance);
  }
  if (!m_PhysicalDevice)
  {
    // physical device
    ezUInt32 physicalDeviceCount = 0;
    ezHybridArray<vk::PhysicalDevice, 2> physicalDevices;
    VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_Instance.enumeratePhysicalDevices(&physicalDeviceCount, nullptr));
    if (physicalDeviceCount == 0)
    {
      ezLog::Error("No available physical device to create a Vulkan device on!");
      return EZ_FAILURE;
    }

    physicalDevices.SetCount(physicalDeviceCount);
    VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_Instance.enumeratePhysicalDevices(&physicalDeviceCount, physicalDevices.GetData()));

    m_PhysicalDevice = physicalDevices[0];

    ezHybridArray<ezString, 2> gpuNames;
    for (const vk::PhysicalDevice& physicalDevice : physicalDevices)
    {
      gpuNames.PushBack(physicalDevice.getProperties().deviceName.data());
    }

    const ezInt32 iSelected = SelectGpuFromCommandLine(gpuNames);
    if (iSelected >= 0)
    {
      m_PhysicalDevice = physicalDevices[iSelected];
    }
  }
  {
    m_Properties = m_PhysicalDevice.getProperties2();
    ezLog::Dev("Selected physical device \"{}\" for device creation.", m_Properties.properties.deviceName);
    LogPhysicalDeviceInfo(m_PhysicalDevice);

    // This is a workaround for broken lavapipe drivers which cannot handle label scopes that span across multiple command buffers.
    ezStringBuilder sDeviceName = ezStringUtf8(m_Properties.properties.deviceName).GetView();
    if (sDeviceName.FindSubString_NoCase("LLVMPIPE") != nullptr)
    {
      m_Extensions.m_bDebugUtilsMarkers = false;
    }

    {
      vk::PhysicalDeviceSynchronization2Features sync2Features;
      vk::PhysicalDeviceTimelineSemaphoreFeatures timelineFeatures;
      sync2Features.pNext = &timelineFeatures;
      vk::PhysicalDeviceFeatures2 features2 = GetPhysicalDeviceFeatures(&sync2Features);
      m_Extensions.m_bTimelineSemaphore = static_cast<bool>(timelineFeatures.timelineSemaphore);
      m_Extensions.m_timelineSemaphoresEXT = timelineFeatures;
      m_Extensions.m_bSynchronization2 = static_cast<bool>(sync2Features.synchronization2);
      m_Extensions.m_synchronization2Features = sync2Features;
    }
  }

  ezHybridArray<vk::QueueFamilyProperties, 4> queueFamilyProperties;
  {
    // Device
    ezUInt32 queueFamilyPropertyCount = 0;
    m_PhysicalDevice.getQueueFamilyProperties(&queueFamilyPropertyCount, nullptr);
    if (queueFamilyPropertyCount == 0)
    {
      ezLog::Error("No available device queues on physical device!");
      return EZ_FAILURE;
    }
    queueFamilyProperties.SetCount(queueFamilyPropertyCount);
    m_PhysicalDevice.getQueueFamilyProperties(&queueFamilyPropertyCount, queueFamilyProperties.GetData());

    {
      EZ_LOG_BLOCK("Queue Families");
      for (ezUInt32 i = 0; i < queueFamilyProperties.GetCount(); ++i)
      {
        const vk::QueueFamilyProperties& queueFamilyProperty = queueFamilyProperties[i];
        ezLog::Debug("Queue count: {}, flags: {}", queueFamilyProperty.queueCount, vk::to_string(queueFamilyProperty.queueFlags).data());
      }
    }

    // Select best queue family for graphics and transfers.
    for (ezUInt32 i = 0; i < queueFamilyProperties.GetCount(); ++i)
    {
      const vk::QueueFamilyProperties& queueFamilyProperty = queueFamilyProperties[i];
      if (queueFamilyProperty.queueCount == 0)
        continue;
      constexpr auto graphicsFlags = vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute;
      if ((queueFamilyProperty.queueFlags & graphicsFlags) == graphicsFlags)
      {
        m_GraphicsQueue.m_uiQueueFamily = i;
      }
      if (queueFamilyProperty.queueFlags & vk::QueueFlagBits::eTransfer)
      {
        if (m_TransferQueue.m_uiQueueFamily == -1)
        {
          m_TransferQueue.m_uiQueueFamily = i;
        }
        else if ((queueFamilyProperty.queueFlags & graphicsFlags) == vk::QueueFlagBits())
        {
          // Prefer a queue that can't be used for graphics.
          m_TransferQueue.m_uiQueueFamily = i;
        }
      }
    }
    if (m_GraphicsQueue.m_uiQueueFamily == -1)
    {
      ezLog::Error("No graphics queue found.");
      return EZ_FAILURE;
    }
    if (m_TransferQueue.m_uiQueueFamily == -1)
    {
      ezLog::Warning("No transfer queue found.");
    }

    constexpr float queuePriority = 0.f;

    ezHybridArray<vk::DeviceQueueCreateInfo, 2> queues;

    vk::DeviceQueueCreateInfo& graphicsQueueCreateInfo = queues.ExpandAndGetRef();
    graphicsQueueCreateInfo.pQueuePriorities = &queuePriority;
    graphicsQueueCreateInfo.queueCount = 1;
    graphicsQueueCreateInfo.queueFamilyIndex = m_GraphicsQueue.m_uiQueueFamily;

    if (m_GraphicsQueue.m_uiQueueFamily != m_TransferQueue.m_uiQueueFamily && m_TransferQueue.m_uiQueueFamily != -1)
    {
      vk::DeviceQueueCreateInfo& transferQueueCreateInfo = queues.ExpandAndGetRef();
      transferQueueCreateInfo.pQueuePriorities = &queuePriority;
      transferQueueCreateInfo.queueCount = 1;
      transferQueueCreateInfo.queueFamilyIndex = m_TransferQueue.m_uiQueueFamily;
    }

    vk::DeviceCreateInfo deviceCreateInfo = {};
    ezHybridArray<ezString, 6> deviceExtensions;
    VK_SUCCEED_OR_RETURN_EZ_FAILURE(SelectDeviceExtensions(deviceCreateInfo, deviceExtensions));
    ezHybridArray<const char*, 6> deviceExtensionsPtr;
    for (const ezString& ext : deviceExtensions)
      deviceExtensionsPtr.PushBack(ext.GetData());

    deviceCreateInfo.enabledExtensionCount = deviceExtensionsPtr.GetCount();
    deviceCreateInfo.ppEnabledExtensionNames = deviceExtensionsPtr.GetData();

    vk::PhysicalDeviceFeatures2 physicalDeviceFeatures = GetPhysicalDeviceFeatures();
    deviceCreateInfo.pEnabledFeatures = &physicalDeviceFeatures.features; // Enabling all available features for now
    deviceCreateInfo.queueCreateInfoCount = queues.GetCount();
    deviceCreateInfo.pQueueCreateInfos = queues.GetData();

    if (pInitInterface)
    {
      m_Device = pInitInterface->CreateDevice(deviceCreateInfo);
    }
    if (!m_Device)
    {
      VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_PhysicalDevice.createDevice(&deviceCreateInfo, nullptr, &m_Device));
    }
#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
    vk::detail::defaultDispatchLoaderDynamic.init(m_Device);
#endif
    m_Device.getQueue(m_GraphicsQueue.m_uiQueueFamily, m_GraphicsQueue.m_uiQueueIndex, &m_GraphicsQueue.m_queue);

    if (m_GraphicsQueue.m_uiQueueFamily != m_TransferQueue.m_uiQueueFamily && m_TransferQueue.m_uiQueueFamily != -1)
    {
      m_Device.getQueue(m_TransferQueue.m_uiQueueFamily, m_TransferQueue.m_uiQueueIndex, &m_TransferQueue.m_queue);
    }

    m_DispatchContext.InitDevice(m_Device, &m_Extensions);
  }

#if VULKAN_HPP_DISPATCH_LOADER_DYNAMIC == 1
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(ezMemoryAllocatorVulkan::Initialize(&m_Allocator, m_PhysicalDevice, m_Device, m_Instance, vk::detail::defaultDispatchLoaderDynamic.vkGetInstanceProcAddr, vk::detail::defaultDispatchLoaderDynamic.vkGetDeviceProcAddr));
#else
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(ezMemoryAllocatorVulkan::Initialize(&m_Allocator, m_PhysicalDevice, m_Device, m_Instance, vkGetInstanceProcAddr, vkGetDeviceProcAddr));
#endif
  m_MemoryProperties = m_PhysicalDevice.getMemoryProperties();

  // Fill lookup table
  FillFormatLookupTable();

  ezClipSpaceDepthRange::Default = ezClipSpaceDepthRange::ZeroToOne;
  // We use ezClipSpaceYMode::Regular and rely in the Vulkan 1.1 feature that a negative height performs y-inversion of the clip-space to framebuffer-space transform.
  // https://www.khronos.org/registry/vulkan/specs/1.3-extensions/man/html/VK_KHR_maintenance1.html
  ezClipSpaceYMode::RenderToTextureDefault = ezClipSpaceYMode::Regular;

  m_pCommandBufferPool = EZ_NEW(&m_Allocator, ezCommandBufferPoolVulkan, &m_Allocator);
  m_pCommandBufferPool->Initialize(m_Device, m_GraphicsQueue.m_uiQueueFamily);
  m_pStagingBufferPool = EZ_NEW(&m_Allocator, ezStagingBufferPoolVulkan);
  // This instance is only utilized when using ezGALUpdateMode::CopyToTempStorage. All other updates run in the instance of the ezInitContextVulkan so we don't expect a lot of memory to be used here.
  m_pStagingBufferPool->Initialize(this, 1 * 1024 * 1024);
  m_pQueryPool = EZ_NEW(&m_Allocator, ezQueryPoolVulkan, this);
  m_pQueryPool->Initialize(queueFamilyProperties[m_GraphicsQueue.m_uiQueueFamily].timestampValidBits);
  m_pFenceQueue = EZ_NEW(&m_Allocator, ezFenceQueueVulkan, this);
  m_pInitContext = EZ_NEW(&m_Allocator, ezInitContextVulkan, this);

  ezSemaphorePoolVulkan::Initialize(m_Device);
  ezFencePoolVulkan::Initialize(m_Device);
  ezResourceCacheVulkan::Initialize(this, m_Device);
  ezTransientDescriptorSetPoolVulkan::Initialize(m_Device);
  ezDescriptorSetPoolVulkan::Initialize(this);

  m_pCommandEncoderImpl = EZ_NEW(&m_Allocator, ezGALCommandEncoderImplVulkan, *this);
  m_pCommandEncoder = EZ_NEW(&m_Allocator, ezGALCommandEncoder, *this, *m_pCommandEncoderImpl);

  ezGALWindowSwapChain::SetFactoryMethod([this](const ezGALWindowSwapChainCreationDescription& desc) -> ezGALSwapChainHandle
    { return CreateSwapChain([this, &desc](ezAllocator* pAllocator) -> ezGALSwapChain*
        {
#if EZ_ENABLED(EZ_PLATFORM_LINUX)
          if (desc.m_pWindow->GetNativeWindowHandle().type == ezWindowHandle::Type::SharedImages)
            return EZ_NEW(pAllocator, ezGALSharedImageSwapChainVulkan, desc);
#endif
          return EZ_NEW(pAllocator, ezGALSwapChainVulkan, desc); }); });

  return EZ_SUCCESS;
}

void ezGALDeviceVulkan::SetDebugName(const vk::DebugUtilsObjectNameInfoEXT& info, ezVulkanAllocation pAllocation)
{
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  if (m_Extensions.m_bDebugUtils)
  {
    m_Device.setDebugUtilsObjectNameEXT(info, m_DispatchContext);
  }
  if (pAllocation)
    ezMemoryAllocatorVulkan::SetAllocationUserData(pAllocation, info.pObjectName);
#endif
}

void ezGALDeviceVulkan::ReportLiveGpuObjects()
{
  // This is automatically done in the validation layer and can't be easily done manually.
}

void ezGALDeviceVulkan::UploadBufferStaging(ezGALDeviceVulkan& ref_device, ezStagingBufferPoolVulkan* pStagingBufferPool, vk::CommandBuffer commandBuffer, const ezGALBufferVulkan* pBuffer, ezArrayPtr<const ezUInt8> initialData, vk::DeviceSize dstOffset)
{
  // #TODO_VULKAN Use transfer queue
  ezStagingBufferVulkan stagingBuffer = pStagingBufferPool->AllocateBuffer(initialData.GetCount());
  ezMemoryUtils::Copy(stagingBuffer.m_Data.GetPtr(), initialData.GetPtr(), initialData.GetCount());

  vk::BufferCopy region;
  region.srcOffset = stagingBuffer.m_uiOffset;
  region.dstOffset = dstOffset;
  region.size = initialData.GetCount();

  ezBarrierUtilsVulkan barriers(ref_device, commandBuffer);

  barriers.BufferBarrier(stagingBuffer.m_buffer,
    ezGALResourceState::CpuWrite, ezGALResourceState::CopySource);

  // #TODO_VULKAN atomic min size violation?
  commandBuffer.copyBuffer(stagingBuffer.m_buffer, pBuffer->GetVkBuffer(), 1, &region);
}

void ezGALDeviceVulkan::UploadTextureStaging(ezGALDeviceVulkan& ref_device, ezStagingBufferPoolVulkan* pStagingBufferPool, vk::CommandBuffer commandBuffer, const ezGALTextureVulkan* pTexture, const vk::ImageSubresourceLayers& subResource, const vk::Offset3D& imageOffset, const vk::Extent3D& imageExtent, const ezGALSystemMemoryDescription& data)
{
  const vk::ImageSubresourceRange subresourceRange = ezConversionUtilsVulkan::GetSubresourceRange(subResource);

  ezBarrierUtilsVulkan barriers(ref_device, commandBuffer);

  for (ezUInt32 i = 0; i < subResource.layerCount; i++)
  {
    const vk::Format format = pTexture->GetImageFormat();
    const TextureStagingLayout layout = ComputeTextureStagingLayout(format, imageExtent, data);
    EZ_ASSERT_DEV(data.m_pData.GetCount() >= (i + 1) * layout.m_uiUploadSize, "Not enough source data provided for the requested texture array layers.");
    auto pLayerData = data.m_pData.GetPtr() + i * layout.m_uiUploadSize;

    ezStagingBufferVulkan stagingBuffer = pStagingBufferPool->AllocateBuffer(layout.m_uiUploadSize);
    ezMemoryUtils::Copy(stagingBuffer.m_Data.GetPtr(), pLayerData, layout.m_uiUploadSize);

    vk::BufferImageCopy region = {};
    region.imageSubresource = subResource;
    region.imageOffset = imageOffset;
    region.imageExtent = imageExtent;

    region.bufferOffset = stagingBuffer.m_uiOffset;
    region.bufferRowLength = layout.m_uiBufferRowLength;
    region.bufferImageHeight = layout.m_uiBufferImageHeight;

    barriers.BufferBarrier(stagingBuffer.m_buffer,
      ezGALResourceState::CpuWrite, ezGALResourceState::CopySource);

    // #TODO_VULKAN atomic min size violation?
    commandBuffer.copyBufferToImage(stagingBuffer.m_buffer, pTexture->GetImage(), vk::ImageLayout::eTransferDstOptimal, 1, &region);
  }
}

ezResult ezGALDeviceVulkan::ShutdownPlatform()
{
  DestroyDeadObjects();

  ezGALWindowSwapChain::SetFactoryMethod({});
  if (m_LastCommandBufferFinished)
    ReclaimLater(m_LastCommandBufferFinished, m_pCommandBufferPool.Borrow());

  // We couldn't create a device in the first place, so early out of shutdown
  if (!m_Device)
  {
    return EZ_SUCCESS;
  }

  WaitIdleInternal(true);

  m_pStagingBufferPool->DeInitialize();
  m_pStagingBufferPool = nullptr;
  m_pCommandEncoder = nullptr;
  m_pCommandEncoderImpl = nullptr;
  m_pCommandBufferPool->DeInitialize();
  m_pCommandBufferPool = nullptr;

  m_pQueryPool->DeInitialize();
  m_pQueryPool = nullptr;
  m_pFenceQueue = nullptr;
  m_pInitContext = nullptr;

  ezSemaphorePoolVulkan::DeInitialize();
  ezFencePoolVulkan::DeInitialize();
  ezResourceCacheVulkan::DeInitialize();
  ezDescriptorSetPoolVulkan::DeInitialize();
  ezTransientDescriptorSetPoolVulkan::DeInitialize();
  ezMemoryAllocatorVulkan::DeInitialize();

  m_Device.waitIdle();
  m_Device.destroy();

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  if (m_Extensions.m_bDebugUtils && m_DispatchContext.vkDestroyDebugUtilsMessengerEXT != nullptr)
  {
    m_Instance.destroyDebugUtilsMessengerEXT(m_DebugMessenger, nullptr, m_DispatchContext);
  }
#endif

  m_Instance.destroy();
  ReportLiveGpuObjects();

  return EZ_SUCCESS;
}

// Pipeline & Pass functions

vk::CommandBuffer& ezGALDeviceVulkan::GetCurrentCommandBuffer()
{
  vk::CommandBuffer& commandBuffer = m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer;
  if (!commandBuffer)
  {
    // Restart new command buffer if none is active already.
    commandBuffer = m_pCommandBufferPool->RequestCommandBuffer();
    vk::CommandBufferBeginInfo beginInfo;
    VK_ASSERT_DEBUG(commandBuffer.begin(&beginInfo));

    m_pCommandEncoderImpl->SetCurrentCommandBuffer(&commandBuffer);
  }
  return commandBuffer;
}

ezQueryPoolVulkan& ezGALDeviceVulkan::GetQueryPool() const
{
  return *m_pQueryPool.Borrow();
}

ezFenceQueueVulkan& ezGALDeviceVulkan::GetFenceQueue() const
{
  return *m_pFenceQueue.Borrow();
}

ezStagingBufferPoolVulkan& ezGALDeviceVulkan::GetStagingBufferPool() const
{
  return *m_pStagingBufferPool.Borrow();
}

ezInitContextVulkan& ezGALDeviceVulkan::GetInitContext() const
{
  return *m_pInitContext.Borrow();
}

ezGALTextureHandle ezGALDeviceVulkan::CreateTextureInternal(const ezGALTextureCreationDescription& description, ezArrayPtr<ezGALSystemMemoryDescription> initialData)
{
  ezGALTextureVulkan* pTexture = EZ_NEW(&m_Allocator, ezGALTextureVulkan, description);

  if (!pTexture->InitPlatform(this, initialData).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pTexture);
    return ezGALTextureHandle();
  }

  return FinalizeTextureInternal(description, pTexture);
}

ezGALBufferHandle ezGALDeviceVulkan::CreateBufferInternal(const ezGALBufferCreationDescription& description, ezArrayPtr<const ezUInt8> initialData)
{
  ezGALBufferVulkan* pBuffer = EZ_NEW(&m_Allocator, ezGALBufferVulkan, description);

  if (!pBuffer->InitPlatform(this, initialData).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pBuffer);
    return ezGALBufferHandle();
  }

  ezGALBufferHandle hBuffer(m_Buffers.Insert(pBuffer));
  return hBuffer;
}

vk::Fence ezGALDeviceVulkan::Submit(bool bAddSignalSemaphore, bool bAddUpdateForNextFrameCommands)
{
  m_pCommandEncoderImpl->BeforeCommandBufferSubmit();
  m_pStagingBufferPool->BeforeCommandBufferSubmit();
  if (bAddUpdateForNextFrameCommands)
  {
    m_pInitContext->ExecutePendingCopies(m_PendingBufferCopies, m_PendingTextureCopies);
    m_PendingBufferCopies.Clear();
    m_PendingTextureCopies.Clear();
  }
  vk::CommandBuffer initCommandBuffer = m_pInitContext->GetFinishedCommandBuffer();

  bool bHasCmdBuffer = initCommandBuffer || m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer;

  ezHybridArray<vk::CommandBuffer, 3> buffers;
  vk::SubmitInfo submitInfo = {};
  if (bHasCmdBuffer)
  {
    vk::CommandBuffer mainCommandBuffer = m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer;
    if (initCommandBuffer)
    {
      // Any background loading that happened up to this point needs to be submitted first.
      // The main render command buffer assumes that all new resources are in their default state which is made sure by submitting this command buffer.
      buffers.PushBack(initCommandBuffer);
    }
    if (mainCommandBuffer)
    {
      mainCommandBuffer.end();
      buffers.PushBack(mainCommandBuffer);
    }
    submitInfo.commandBufferCount = buffers.GetCount();
    submitInfo.pCommandBuffers = buffers.GetData();
  }

  if (m_LastCommandBufferFinished)
  {
    AddWaitSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeWaitSemaphore(m_LastCommandBufferFinished, vk::PipelineStageFlagBits::eAllCommands));
    ReclaimLater(m_LastCommandBufferFinished);
  }

  if (bAddSignalSemaphore)
  {
    m_LastCommandBufferFinished = ezSemaphorePoolVulkan::RequestSemaphore();
    AddSignalSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeSignalSemaphore(m_LastCommandBufferFinished));
  }
  vk::Fence renderFence = ezFencePoolVulkan::RequestFence();

  ezHybridArray<vk::Semaphore, 3> waitSemaphores;
  ezHybridArray<vk::PipelineStageFlags, 3> waitStages;
  ezHybridArray<vk::Semaphore, 3> signalSemaphores;

  ezHybridArray<ezUInt64, 3> waitSemaphoreValues;
  ezHybridArray<ezUInt64, 3> signalSemaphoreValues;
  for (const SemaphoreInfo sem : m_WaitSemaphores)
  {
    waitSemaphores.PushBack(sem.m_semaphore);
    if (sem.m_type == vk::SemaphoreType::eTimeline)
    {
      waitSemaphoreValues.PushBack(sem.m_uiValue);
    }
    waitStages.PushBack(vk::PipelineStageFlagBits::eAllCommands);
  }
  m_WaitSemaphores.Clear();

  for (const SemaphoreInfo sem : m_SignalSemaphores)
  {
    signalSemaphores.PushBack(sem.m_semaphore);
    if (sem.m_type == vk::SemaphoreType::eTimeline)
    {
      signalSemaphoreValues.PushBack(sem.m_uiValue);
    }
  }
  m_SignalSemaphores.Clear();


  // If a timeline semaphore is present, all semaphores need a value, even binary ones because validation says so.
  if (waitSemaphoreValues.GetCount() > 0)
  {
    waitSemaphoreValues.SetCount(waitSemaphores.GetCount());
  }
  if (signalSemaphoreValues.GetCount() > 0)
  {
    signalSemaphoreValues.SetCount(signalSemaphores.GetCount());
  }

  vk::TimelineSemaphoreSubmitInfo timelineInfo;
  timelineInfo.waitSemaphoreValueCount = waitSemaphoreValues.GetCount();
  static_assert(sizeof(ezUInt64) == sizeof(uint64_t));
  timelineInfo.pWaitSemaphoreValues = reinterpret_cast<const uint64_t*>(waitSemaphoreValues.GetData());
  timelineInfo.signalSemaphoreValueCount = signalSemaphoreValues.GetCount();
  timelineInfo.pSignalSemaphoreValues = reinterpret_cast<const uint64_t*>(signalSemaphoreValues.GetData());

  if (timelineInfo.waitSemaphoreValueCount > 0 || timelineInfo.signalSemaphoreValueCount > 0)
  {
    // Only add timeline info if we have a timeline semaphore or validation layer complains.
    submitInfo.pNext = &timelineInfo;

    EZ_ASSERT_DEBUG(timelineInfo.waitSemaphoreValueCount == 0 || waitSemaphores.GetCount() == waitSemaphoreValues.GetCount(), "If a timeline semaphore is present, all semaphores need a wait value.");
    EZ_ASSERT_DEBUG(timelineInfo.signalSemaphoreValueCount == 0 || signalSemaphores.GetCount() == signalSemaphoreValues.GetCount(), "If a timeline semaphore is present, all semaphores need a signal value.");
  }
  EZ_ASSERT_DEBUG(waitSemaphores.GetCount() == waitStages.GetCount(), "Each wait semaphore needs a wait stage");

  submitInfo.waitSemaphoreCount = waitSemaphores.GetCount();
  submitInfo.pWaitSemaphores = waitSemaphores.GetData();
  submitInfo.pWaitDstStageMask = waitStages.GetData();
  submitInfo.signalSemaphoreCount = signalSemaphores.GetCount();
  submitInfo.pSignalSemaphores = signalSemaphores.GetData();

  {
    m_PerFrameData[m_uiCurrentPerFrameData].m_CommandBufferFences.PushBack(renderFence);
    VK_LOG_ERROR(m_GraphicsQueue.m_queue.submit(1, &submitInfo, renderFence));
  }

  m_pCommandEncoderImpl->AfterCommandBufferSubmit(renderFence);

  auto res = renderFence;
  ReclaimLater(renderFence);
  if (m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer)
  {
    ReclaimLater(m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer, m_pCommandBufferPool.Borrow());
  }
  return res;
}

ezGALCommandEncoder* ezGALDeviceVulkan::BeginCommandsPlatform(const char* szName)
{
  GetCurrentCommandBuffer();
#if EZ_ENABLED(EZ_USE_PROFILING)
  m_pPassTimingScope = ezProfilingScopeAndMarker::Start(m_pCommandEncoder.Borrow(), szName);
#endif
  m_pCommandEncoderImpl->Reset();
  m_pCommandEncoder->InvalidateState();
  return m_pCommandEncoder.Borrow();
}

void ezGALDeviceVulkan::EndCommandsPlatform(ezGALCommandEncoder* pPass)
{
#if EZ_ENABLED(EZ_USE_PROFILING)
  ezProfilingScopeAndMarker::Stop(m_pCommandEncoder.Borrow(), m_pPassTimingScope);
#endif
}


// State creation functions

ezGALBlendState* ezGALDeviceVulkan::CreateBlendStatePlatform(const ezGALBlendStateCreationDescription& Description)
{
  ezGALBlendStateVulkan* pState = EZ_NEW(&m_Allocator, ezGALBlendStateVulkan, Description);

  if (pState->InitPlatform(this).Succeeded())
  {
    return pState;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pState);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyBlendStatePlatform(ezGALBlendState* pBlendState)
{
  ezGALBlendStateVulkan* pState = static_cast<ezGALBlendStateVulkan*>(pBlendState);
  pState->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pState);
}

ezGALDepthStencilState* ezGALDeviceVulkan::CreateDepthStencilStatePlatform(const ezGALDepthStencilStateCreationDescription& Description)
{
  ezGALDepthStencilStateVulkan* pVulkanDepthStencilState = EZ_NEW(&m_Allocator, ezGALDepthStencilStateVulkan, Description);

  if (pVulkanDepthStencilState->InitPlatform(this).Succeeded())
  {
    return pVulkanDepthStencilState;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanDepthStencilState);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyDepthStencilStatePlatform(ezGALDepthStencilState* pDepthStencilState)
{
  ezGALDepthStencilStateVulkan* pVulkanDepthStencilState = static_cast<ezGALDepthStencilStateVulkan*>(pDepthStencilState);
  pVulkanDepthStencilState->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanDepthStencilState);
}

ezGALRasterizerState* ezGALDeviceVulkan::CreateRasterizerStatePlatform(const ezGALRasterizerStateCreationDescription& Description)
{
  ezGALRasterizerStateVulkan* pVulkanRasterizerState = EZ_NEW(&m_Allocator, ezGALRasterizerStateVulkan, Description);

  if (pVulkanRasterizerState->InitPlatform(this).Succeeded())
  {
    return pVulkanRasterizerState;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanRasterizerState);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyRasterizerStatePlatform(ezGALRasterizerState* pRasterizerState)
{
  ezGALRasterizerStateVulkan* pVulkanRasterizerState = static_cast<ezGALRasterizerStateVulkan*>(pRasterizerState);
  pVulkanRasterizerState->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanRasterizerState);
}

ezGALSamplerState* ezGALDeviceVulkan::CreateSamplerStatePlatform(const ezGALSamplerStateCreationDescription& Description)
{
  ezGALSamplerStateVulkan* pVulkanSamplerState = EZ_NEW(&m_Allocator, ezGALSamplerStateVulkan, Description);

  if (pVulkanSamplerState->InitPlatform(this).Succeeded())
  {
    return pVulkanSamplerState;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanSamplerState);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroySamplerStatePlatform(ezGALSamplerState* pSamplerState)
{
  ezGALSamplerStateVulkan* pVulkanSamplerState = static_cast<ezGALSamplerStateVulkan*>(pSamplerState);
  pVulkanSamplerState->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanSamplerState);
}

void ezGALDeviceVulkan::RecreateSamplerStatePlatform(ezGALSamplerState* pSamplerState)
{
  ezGALSamplerStateVulkan* pVulkanSamplerState = static_cast<ezGALSamplerStateVulkan*>(pSamplerState);
  pVulkanSamplerState->DeInitPlatform(this).AssertSuccess();
  pVulkanSamplerState->InitPlatform(this).AssertSuccess();
}

ezGALBindGroupLayout* ezGALDeviceVulkan::CreateBindGroupLayoutPlatform(const ezGALBindGroupLayoutCreationDescription& Description)
{
  ezGALBindGroupLayoutVulkan* pVulkanBindGroupLayout = EZ_NEW(&m_Allocator, ezGALBindGroupLayoutVulkan, Description);

  if (pVulkanBindGroupLayout->InitPlatform(this).Succeeded())
  {
    return pVulkanBindGroupLayout;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanBindGroupLayout);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyBindGroupLayoutPlatform(ezGALBindGroupLayout* pBindGroupLayout)
{
  ezGALBindGroupLayoutVulkan* pVulkanBindGroupLayout = static_cast<ezGALBindGroupLayoutVulkan*>(pBindGroupLayout);
  pVulkanBindGroupLayout->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanBindGroupLayout);
}

ezGALBindGroup* ezGALDeviceVulkan::CreateBindGroupPlatform(const ezGALBindGroupCreationDescription& Description)
{
  ezGALBindGroupVulkan* pVulkanBindGroup = EZ_NEW(&m_Allocator, ezGALBindGroupVulkan, Description);

  if (pVulkanBindGroup->InitPlatform(this).Succeeded())
  {
    return pVulkanBindGroup;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanBindGroup);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyBindGroupPlatform(ezGALBindGroup* pBindGroup)
{
  ezGALBindGroupVulkan* pVulkanBindGroup = static_cast<ezGALBindGroupVulkan*>(pBindGroup);
  pVulkanBindGroup->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanBindGroup);
}

void ezGALDeviceVulkan::RecreateBindGroupPlatform(ezGALBindGroup* pBindGroup)
{
  ezGALBindGroupVulkan* pVulkanBindGroup = static_cast<ezGALBindGroupVulkan*>(pBindGroup);
  pVulkanBindGroup->DeInitPlatform(this).AssertSuccess();
  pVulkanBindGroup->InitPlatform(this).AssertSuccess();
}

ezGALPipelineLayout* ezGALDeviceVulkan::CreatePipelineLayoutPlatform(const ezGALPipelineLayoutCreationDescription& Description)
{
  ezGALPipelineLayoutVulkan* pVulkanPipelineLayout = EZ_NEW(&m_Allocator, ezGALPipelineLayoutVulkan, Description);

  if (pVulkanPipelineLayout->InitPlatform(this).Succeeded())
  {
    return pVulkanPipelineLayout;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVulkanPipelineLayout);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyPipelineLayoutPlatform(ezGALPipelineLayout* pPipelineLayout)
{
  ezGALPipelineLayoutVulkan* pVulkanPipelineLayout = static_cast<ezGALPipelineLayoutVulkan*>(pPipelineLayout);
  pVulkanPipelineLayout->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanPipelineLayout);
}

// Resource creation functions

ezGALShader* ezGALDeviceVulkan::CreateShaderPlatform(const ezGALShaderCreationDescription& Description)
{
  ezGALShaderVulkan* pShader = EZ_NEW(&m_Allocator, ezGALShaderVulkan, Description);

  if (!pShader->InitPlatform(this).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pShader);
    return nullptr;
  }

  return pShader;
}

void ezGALDeviceVulkan::DestroyShaderPlatform(ezGALShader* pShader)
{
  ezGALShaderVulkan* pVulkanShader = static_cast<ezGALShaderVulkan*>(pShader);
  pVulkanShader->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanShader);
}

ezGALBuffer* ezGALDeviceVulkan::CreateBufferPlatform(
  const ezGALBufferCreationDescription& Description, ezArrayPtr<const ezUInt8> pInitialData)
{
  ezGALBufferVulkan* pBuffer = EZ_NEW(&m_Allocator, ezGALBufferVulkan, Description);

  if (!pBuffer->InitPlatform(this, pInitialData).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pBuffer);
    return nullptr;
  }

  return pBuffer;
}

void ezGALDeviceVulkan::DestroyBufferPlatform(ezGALBuffer* pBuffer)
{
  ezGALBufferVulkan* pVulkanBuffer = static_cast<ezGALBufferVulkan*>(pBuffer);
  for (ezUInt32 i = 0; i < m_PendingBufferCopies.GetCount();)
  {
    if (m_PendingBufferCopies[i].m_pDstBuffer == pVulkanBuffer)
    {
      m_PendingBufferCopies.RemoveAtAndSwap(i);
    }
    else
    {
      ++i;
    }
  }
  pVulkanBuffer->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanBuffer);
}

ezGALTexture* ezGALDeviceVulkan::CreateTexturePlatform(const ezGALTextureCreationDescription& Description, ezArrayPtr<ezGALSystemMemoryDescription> pInitialData)
{
  ezGALTextureVulkan* pTexture = EZ_NEW(&m_Allocator, ezGALTextureVulkan, Description);

  if (!pTexture->InitPlatform(this, pInitialData).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pTexture);
    return nullptr;
  }

  return pTexture;
}

void ezGALDeviceVulkan::DestroyTexturePlatform(ezGALTexture* pTexture)
{
  ezGALTextureVulkan* pVulkanTexture = static_cast<ezGALTextureVulkan*>(pTexture);
  for (ezInt32 i = (ezInt32)m_PendingTextureCopies.GetCount() - 1; i >= 0; --i)
  {
    if (m_PendingTextureCopies[i].m_pDstTexture == pTexture)
      m_PendingTextureCopies.RemoveAtAndSwap(i);
  }

  pVulkanTexture->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanTexture);
}

ezGALTexture* ezGALDeviceVulkan::CreateSharedTexturePlatform(const ezGALTextureCreationDescription& Description, ezArrayPtr<ezGALSystemMemoryDescription> pInitialData, ezEnum<ezGALSharedTextureType> sharedType, ezGALPlatformSharedHandle handle)
{
  ezGALSharedTextureVulkan* pTexture = EZ_NEW(&m_Allocator, ezGALSharedTextureVulkan, Description, sharedType, handle);

  if (!pTexture->InitPlatform(this, pInitialData).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pTexture);
    return nullptr;
  }

  return pTexture;
}

void ezGALDeviceVulkan::DestroySharedTexturePlatform(ezGALTexture* pTexture)
{
  ezGALSharedTextureVulkan* pVulkanTexture = static_cast<ezGALSharedTextureVulkan*>(pTexture);
  for (ezInt32 i = (ezInt32)m_PendingTextureCopies.GetCount() - 1; i >= 0; --i)
  {
    if (m_PendingTextureCopies[i].m_pDstTexture == pTexture)
      m_PendingTextureCopies.RemoveAtAndSwap(i);
  }
  pVulkanTexture->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanTexture);
}

ezGALReadbackBuffer* ezGALDeviceVulkan::CreateReadbackBufferPlatform(const ezGALBufferCreationDescription& Description)
{
  ezGALReadbackBufferVulkan* pReadbackBuffer = EZ_NEW(&m_Allocator, ezGALReadbackBufferVulkan, Description);

  if (!pReadbackBuffer->InitPlatform(this).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pReadbackBuffer);
    return nullptr;
  }

  return pReadbackBuffer;
}

void ezGALDeviceVulkan::DestroyReadbackBufferPlatform(ezGALReadbackBuffer* pReadbackBuffer)
{
  ezGALReadbackBufferVulkan* pVulkanReadbackBuffer = static_cast<ezGALReadbackBufferVulkan*>(pReadbackBuffer);

  pVulkanReadbackBuffer->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanReadbackBuffer);
}

ezGALReadbackTexture* ezGALDeviceVulkan::CreateReadbackTexturePlatform(const ezGALTextureCreationDescription& Description)
{
  ezGALReadbackTextureVulkan* pReadbackTexture = EZ_NEW(&m_Allocator, ezGALReadbackTextureVulkan, Description);

  if (!pReadbackTexture->InitPlatform(this).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pReadbackTexture);
    return nullptr;
  }

  return pReadbackTexture;
}

void ezGALDeviceVulkan::DestroyReadbackTexturePlatform(ezGALReadbackTexture* pReadbackTexture)
{
  ezGALReadbackTextureVulkan* pVulkanReadbackTexture = static_cast<ezGALReadbackTextureVulkan*>(pReadbackTexture);

  pVulkanReadbackTexture->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanReadbackTexture);
}

ezGALRenderTargetView* ezGALDeviceVulkan::CreateRenderTargetViewPlatform(
  ezGALTexture* pTexture, const ezGALRenderTargetViewCreationDescription& Description)
{
  ezGALRenderTargetViewVulkan* pRTView = EZ_NEW(&m_Allocator, ezGALRenderTargetViewVulkan, pTexture, Description);

  if (!pRTView->InitPlatform(this).Succeeded())
  {
    EZ_DELETE(&m_Allocator, pRTView);
    return nullptr;
  }

  return pRTView;
}

void ezGALDeviceVulkan::DestroyRenderTargetViewPlatform(ezGALRenderTargetView* pRenderTargetView)
{
  ezGALRenderTargetViewVulkan* pVulkanRenderTargetView = static_cast<ezGALRenderTargetViewVulkan*>(pRenderTargetView);
  pVulkanRenderTargetView->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVulkanRenderTargetView);
}

// Other rendering creation functions
ezGALVertexDeclaration* ezGALDeviceVulkan::CreateVertexDeclarationPlatform(const ezGALVertexDeclarationCreationDescription& Description)
{
  ezGALVertexDeclarationVulkan* pVertexDeclaration = EZ_NEW(&m_Allocator, ezGALVertexDeclarationVulkan, Description);

  if (pVertexDeclaration->InitPlatform(this).Succeeded())
  {
    return pVertexDeclaration;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pVertexDeclaration);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyVertexDeclarationPlatform(ezGALVertexDeclaration* pVertexDeclaration)
{
  ezGALVertexDeclarationVulkan* pVertexDeclarationVulkan = static_cast<ezGALVertexDeclarationVulkan*>(pVertexDeclaration);
  pVertexDeclarationVulkan->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pVertexDeclarationVulkan);
}

void ezGALDeviceVulkan::UpdateBufferForNextFramePlatform(const ezGALBuffer* pBuffer, ezConstByteArrayPtr sourceData, ezUInt32 uiDestOffset)
{
  const ezGALBufferVulkan* pBufferVulkan = static_cast<const ezGALBufferVulkan*>(pBuffer);

  ezPendingBufferCopyVulkan& copy = m_PendingBufferCopies.ExpandAndGetRef();
  // The staging pool is a frame allocator, but we explicitly allocate a buffer here that us used at the start of the next frame. To prevent race conditions, there is a delay of one frame inside ezStagingBufferPoolVulkan::AfterBeginFrame to accomodate this fact.
  copy.m_SrcBuffer = GetStagingBufferPool().AllocateBuffer(sourceData.GetCount());
  ezMemoryUtils::Copy(copy.m_SrcBuffer.m_Data.GetPtr(), sourceData.GetPtr(), sourceData.GetCount());

  copy.m_pDstBuffer = pBufferVulkan;
  copy.m_Region.srcOffset = copy.m_SrcBuffer.m_uiOffset;
  copy.m_Region.dstOffset = uiDestOffset;
  copy.m_Region.size = sourceData.GetCount();
}

void ezGALDeviceVulkan::UpdateTextureForNextFramePlatform(const ezGALTexture* pTexture, const ezGALSystemMemoryDescription& sourceData, const ezGALTextureSubresource& destinationSubResource, const ezBoundingBoxu32& destinationBox)
{
  const ezGALTextureVulkan* pTextureVulkan = static_cast<const ezGALTextureVulkan*>(pTexture);

  const ezVec3U32 boxExtents = destinationBox.GetExtents();
  const vk::Offset3D imageOffset = {(ezInt32)destinationBox.m_vMin.x, (ezInt32)destinationBox.m_vMin.y, (ezInt32)destinationBox.m_vMin.z};
  const vk::Extent3D imageExtent = {boxExtents.x, boxExtents.y, boxExtents.z};

  vk::ImageSubresourceLayers subresourceLayers;
  subresourceLayers.aspectMask = ezConversionUtilsVulkan::IsDepthFormat(pTextureVulkan->GetImageFormat()) ? vk::ImageAspectFlagBits::eDepth : vk::ImageAspectFlagBits::eColor;
  subresourceLayers.mipLevel = destinationSubResource.m_uiMipLevel;
  subresourceLayers.baseArrayLayer = destinationSubResource.m_uiArraySlice;
  subresourceLayers.layerCount = 1;

  const vk::Format format = pTextureVulkan->GetImageFormat();
  const TextureStagingLayout layout = ComputeTextureStagingLayout(format, imageExtent, sourceData);

  ezPendingTextureCopyVulkan& copy = m_PendingTextureCopies.ExpandAndGetRef();
  // The staging pool is a frame allocator, but we explicitly allocate a buffer here that us used at the start of the next frame. To prevent race conditions, there is a delay of one frame inside ezStagingBufferPoolVulkan::AfterBeginFrame to accomodate this fact.
  copy.m_SrcBuffer = m_pStagingBufferPool->AllocateBuffer(layout.m_uiUploadSize);

  ezMemoryUtils::Copy(copy.m_SrcBuffer.m_Data.GetPtr(), sourceData.m_pData.GetPtr(), layout.m_uiUploadSize);

  copy.m_pDstTexture = pTextureVulkan;
  copy.m_Region.imageSubresource = subresourceLayers;
  copy.m_Region.imageOffset = imageOffset;
  copy.m_Region.imageExtent = imageExtent;
  copy.m_Region.bufferOffset = copy.m_SrcBuffer.m_uiOffset;
  copy.m_Region.bufferRowLength = layout.m_uiBufferRowLength;
  copy.m_Region.bufferImageHeight = layout.m_uiBufferImageHeight;
  copy.m_uiTotalSize = layout.m_uiUploadSize;
}

ezEnum<ezGALAsyncResult> ezGALDeviceVulkan::GetTimestampResultPlatform(ezGALTimestampHandle hTimestamp, ezTime& result)
{
  return m_pQueryPool->GetTimestampResult(hTimestamp, result);
}

ezEnum<ezGALAsyncResult> ezGALDeviceVulkan::GetOcclusionResultPlatform(ezGALOcclusionHandle hOcclusion, ezUInt64& out_uiResult)
{
  return m_pQueryPool->GetOcclusionQueryResult(hOcclusion, out_uiResult);
}

ezEnum<ezGALAsyncResult> ezGALDeviceVulkan::GetFenceResultPlatform(ezGALFenceHandle hFence, ezTime timeout)
{
  if (m_pFenceQueue->GetCurrentFenceHandle() == hFence && timeout.IsPositive())
  {
    // Fence has not been submitted yet, force submit of the command buffer or we would deadlock here.
    Flush();
  }

  return m_pFenceQueue->GetFenceResult(hFence, timeout);
}

ezResult ezGALDeviceVulkan::LockBufferPlatform(const ezGALReadbackBuffer* pBuffer, ezArrayPtr<const ezUInt8>& out_Memory) const
{
  const ezGALReadbackBufferVulkan* pBufferVulkan = static_cast<const ezGALReadbackBufferVulkan*>(pBuffer);

  void* pData = nullptr;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(ezMemoryAllocatorVulkan::MapMemory(pBufferVulkan->GetAllocation(), &pData));
  ezMemoryAllocatorVulkan::InvalidateAllocation(pBufferVulkan->GetAllocation());
  out_Memory = ezArrayPtr<const ezUInt8>(reinterpret_cast<const ezUInt8*>(pData), pBuffer->GetDescription().m_uiTotalSize);
  return EZ_SUCCESS;
}

void ezGALDeviceVulkan::UnlockBufferPlatform(const ezGALReadbackBuffer* pBuffer) const
{
  const ezGALReadbackBufferVulkan* pBufferVulkan = static_cast<const ezGALReadbackBufferVulkan*>(pBuffer);
  ezMemoryAllocatorVulkan::UnmapMemory(pBufferVulkan->GetAllocation());
}

ezResult ezGALDeviceVulkan::LockTexturePlatform(const ezGALReadbackTexture* pTexture, const ezArrayPtr<const ezGALTextureSubresource>& subResources, ezDynamicArray<ezGALSystemMemoryDescription>& out_Memory) const
{
  out_Memory.Clear();
  // #TODO_VULKAN readback fence
  auto pVulkanTexture = static_cast<const ezGALReadbackTextureVulkan*>(pTexture->GetParentResource());
  const ezGALTextureCreationDescription& textureDesc = pVulkanTexture->GetDescription();

  const vk::Format stagingFormat = GetFormatLookupTable().GetFormatInfo(pVulkanTexture->GetDescription().m_Format).m_readback;

  ezHybridArray<ezGALTextureVulkan::SubResourceOffset, 8> subResourceOffsets;
  const ezUInt32 uiBufferSize = ezGALTextureVulkan::ComputeSubResourceOffsets(this, pVulkanTexture->GetDescription(), subResourceOffsets);

  const ezUInt32 uiSubResources = subResources.GetCount();

  void* pData = nullptr;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(ezMemoryAllocatorVulkan::MapMemory(pVulkanTexture->GetBufferAllocation(), &pData));
  ezMemoryAllocatorVulkan::InvalidateAllocation(pVulkanTexture->GetBufferAllocation());
  const ezUInt32 uiMipLevels = textureDesc.m_uiMipLevelCount;
  for (ezUInt32 i = 0; i < uiSubResources; i++)
  {
    const ezGALTextureSubresource& subRes = subResources[i];
    const ezUInt32 uiSubresourceIndex = subRes.m_uiMipLevel + subRes.m_uiArraySlice * uiMipLevels;
    const ezGALTextureVulkan::SubResourceOffset offset = subResourceOffsets[uiSubresourceIndex];
    ezGALSystemMemoryDescription& memDesc = out_Memory.ExpandAndGetRef();
    const vk::Extent3D imageExtent = ezGALTextureVulkan::GetMipLevelSize(textureDesc, subRes.m_uiMipLevel);
    const auto blockExtent = vk::blockExtent(stagingFormat);
    const ezUInt8 uiBlockSize = vk::blockSize(stagingFormat);
    const ezUInt32 uiBlockDepth = (imageExtent.depth + blockExtent[2] - 1) / blockExtent[2];

    const ezUInt32 uiRowPitch = (offset.m_uiRowLength / blockExtent[0]) * uiBlockSize;

    ezUInt8* pSubResourceData = reinterpret_cast<ezUInt8*>(pData) + offset.m_uiOffset;

    memDesc.m_pData = ezMakeByteBlobPtr(pSubResourceData, offset.m_uiSize);
    memDesc.m_uiRowPitch = uiRowPitch;
    memDesc.m_uiSlicePitch = uiRowPitch * (offset.m_uiImageHeight / blockExtent[1]);
    EZ_ASSERT_DEBUG(memDesc.m_uiSlicePitch * uiBlockDepth == offset.m_uiSize, "");
  }

  return EZ_SUCCESS;
}

void ezGALDeviceVulkan::UnlockTexturePlatform(const ezGALReadbackTexture* pTexture, const ezArrayPtr<const ezGALTextureSubresource>& subResources) const
{
  auto pVulkanTexture = static_cast<const ezGALReadbackTextureVulkan*>(pTexture->GetParentResource());

  ezMemoryAllocatorVulkan::UnmapMemory(pVulkanTexture->GetBufferAllocation());
}

// Misc functions

void ezGALDeviceVulkan::BeginFramePlatform(ezArrayPtr<ezGALSwapChain*> swapchains, const ezUInt64 uiAppFrame)
{
  auto& pCommandEncoder = m_pCommandEncoderImpl;

  {
    EZ_PROFILE_SCOPE("CheckFences");
    // check if fence is reached
    for (ezUInt64 uiFrame = m_uiSafeFrame + 1; uiFrame < m_uiFrameCounter; uiFrame++)
    {
      auto& perFrameData = m_PerFrameData[uiFrame % FRAMES];

      // if we accumulate more frames than we can hold in the ring buffer, force waiting for fences.
      const bool bForce = uiFrame % FRAMES == m_uiFrameCounter % FRAMES;

      if (perFrameData.m_uiFrame != ((ezUInt64)-1))
      {
        EZ_ASSERT_DEBUG(uiFrame == perFrameData.m_uiFrame, "Frame data was likely overwritten and no longer matches the expected previous frame index. This should have been prevented by bForce above.");
        bool bFencesReached = true;
        for (vk::Fence fence : perFrameData.m_CommandBufferFences)
        {
          vk::Result fenceStatus = m_Device.getFenceStatus(fence);
          if (fenceStatus == vk::Result::eNotReady)
          {
            if (bForce)
              VK_ASSERT_DEV(m_Device.waitForFences(1, &fence, true, ezMath::MaxValue<ezUInt64>()));
            else
            {
              bFencesReached = false;
              break;
            }
          }
        }

        if (bFencesReached)
        {
          EZ_PROFILE_SCOPE("FrameCleanup");
          perFrameData.m_CommandBufferFences.Clear();
          // Not pretty, but as the fences are already in the deletion queue, we need to flush then from the fence queue before we call ReclaimResources below.
          m_pFenceQueue->FlushReadyFences();

          {
            EZ_LOCK(perFrameData.m_pendingDeletionsMutex);
            DeletePendingResources(perFrameData.m_pendingDeletionsPrevious);
          }
          {
            EZ_LOCK(perFrameData.m_reclaimResourcesMutex);
            ReclaimResources(perFrameData.m_reclaimResourcesPrevious);
          }
          m_uiSafeFrame = uiFrame;
        }
        else
          break;
      }
    }
  }

  m_PerFrameData[m_uiCurrentPerFrameData].m_uiFrame = m_uiFrameCounter;

  // Must run after ReclaimResources above, which is what hands the descriptor sets of destroyed bind groups back to their pools.
  ezDescriptorSetPoolVulkan::BeginFrame();

  m_pStagingBufferPool->AfterBeginFrame();
  m_pInitContext->AfterBeginFrame();

  {
    EZ_PROFILE_SCOPE("QueryPool");
    m_pQueryPool->AfterBeginFrame(GetCurrentCommandBuffer());
  }
  GetCurrentCommandBuffer();

#if EZ_ENABLED(EZ_USE_PROFILING)
  ezStringBuilder sb;
  sb.SetFormat("RENDER FRAME {}", uiAppFrame);
  m_pFrameTimingScope = ezProfilingScopeAndMarker::Start(m_pCommandEncoder.Borrow(), sb);
#endif

  Submit(false, true);

  EZ_PROFILE_SCOPE("AcquireNextRenderTargets");
  for (ezGALSwapChain* pSwapChain : swapchains)
  {
    pSwapChain->AcquireNextRenderTarget(this);
  }
}

void ezGALDeviceVulkan::EndFramePlatform(ezArrayPtr<ezGALSwapChain*> swapchains)
{
  for (ezGALSwapChain* pSwapChain : swapchains)
  {
    pSwapChain->PresentRenderTarget(this);
  }

#if EZ_ENABLED(EZ_USE_PROFILING)
  {
    // In rare cases it could be that we submitted the command buffer already and don't have a new one allocated yet.
    GetCurrentCommandBuffer();
    ezProfilingScopeAndMarker::Stop(m_pCommandEncoder.Borrow(), m_pFrameTimingScope);
  }
#endif

  // We need to prevent the init context from starting any uploads between submit and the update of the current frame counter. Otherwise we can't use the device's safe frame counter as uploads could slip in for frame N which has already been submitted.
  EZ_LOCK(m_pInitContext->AccessLock());

  if (m_PerFrameData[m_uiCurrentPerFrameData].m_currentCommandBuffer)
  {
    Submit();
  }
  m_pCommandEncoderImpl->EndFrame();

  {
    // Resources can be added to deletion / reclaim outside of the render frame. These will not be covered by the fences. To handle this, we swap the resources arrays so for any newly added resources we know they are not part of the batch that is deleted / reclaimed with the frame.
    auto& currentFrameData = m_PerFrameData[m_uiCurrentPerFrameData];
    {
      EZ_LOCK(currentFrameData.m_pendingDeletionsMutex);
      currentFrameData.m_pendingDeletionsPrevious.Swap(currentFrameData.m_pendingDeletions);
    }
    {
      EZ_LOCK(currentFrameData.m_reclaimResourcesMutex);
      currentFrameData.m_reclaimResourcesPrevious.Swap(currentFrameData.m_reclaimResources);
    }

    EZ_ASSERT_DEBUG(currentFrameData.m_CommandBufferFences.GetCount() > 0, "Each frame must have at least one fence to guard pending resource deletions");
  }
  m_uiFrameCounter.Increment();
  m_uiCurrentPerFrameData = (m_uiFrameCounter) % FRAMES;

  {
    ezMemoryAllocatorVulkan::UpdateStats();

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
    ezGALCommandEncoderImplVulkan::Statistics encoderStats = m_pCommandEncoderImpl->GetAndResetStatistics();
    ezStats::SetStat("Vulkan/DescriptorSetsCreated", encoderStats.m_uiDescriptorSetsCreated);
    ezStats::SetStat("Vulkan/DescriptorSetsUpdated", encoderStats.m_uiDescriptorSetsUpdated);
    ezStats::SetStat("Vulkan/DescriptorSetsReused", encoderStats.m_uiDescriptorSetsReused);
    ezStats::SetStat("Vulkan/DescriptorWrites", encoderStats.m_uiDescriptorWrites);
    ezStats::SetStat("Vulkan/DynamicUniformBufferChanged", encoderStats.m_uiDynamicUniformBufferChanged);
    ezStats::SetStat("Vulkan/DescriptorSetPools", ezDescriptorSetPoolVulkan::GetPoolCount());
#else
    m_pCommandEncoderImpl->GetAndResetStatistics();
#endif
  }
}

ezUInt64 ezGALDeviceVulkan::GetCurrentFramePlatform() const
{
  return m_uiFrameCounter;
}
ezUInt64 ezGALDeviceVulkan::GetSafeFramePlatform() const
{
  return m_uiSafeFrame;
}

void ezGALDeviceVulkan::FillCapabilitiesPlatform()
{
  vk::PhysicalDeviceMemoryProperties memProperties = m_PhysicalDevice.getMemoryProperties();
  vk::PhysicalDeviceFeatures2 features = GetPhysicalDeviceFeatures();

  ezUInt64 dedicatedMemory = 0;
  ezUInt64 systemMemory = 0;
  for (uint32_t i = 0; i < memProperties.memoryHeapCount; ++i)
  {
    if (memProperties.memoryHeaps[i].flags & vk::MemoryHeapFlagBits::eDeviceLocal)
    {
      dedicatedMemory += memProperties.memoryHeaps[i].size;
    }
    else
    {
      systemMemory += memProperties.memoryHeaps[i].size;
    }
  }

  {
    m_Capabilities.m_sAdapterName = ezStringUtf8(m_Properties.properties.deviceName).GetData();
    m_Capabilities.m_uiDedicatedVRAM = static_cast<ezUInt64>(dedicatedMemory);
    m_Capabilities.m_uiDedicatedSystemRAM = static_cast<ezUInt64>(systemMemory);
    m_Capabilities.m_uiSharedSystemRAM = static_cast<ezUInt64>(0); // TODO
    m_Capabilities.m_bHardwareAccelerated = m_Properties.properties.deviceType != vk::PhysicalDeviceType::eCpu;
    m_Capabilities.m_bSupportsTexelBuffer = true;
    m_Capabilities.m_bSupportsMultiSampledArrays = true;
  }

  m_Capabilities.m_bSupportsMultithreadedResourceCreation = true;
  m_Capabilities.m_bSupportsMultipleBindGroups = true;
  m_Capabilities.m_materialBufferLayout = ezGALBufferLayout::Vulkan_Std430_relaxed;

  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::VertexShader] = true;
  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::HullShader] = features.features.tessellationShader;
  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::DomainShader] = features.features.tessellationShader;
  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::GeometryShader] = features.features.geometryShader;
  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::PixelShader] = true;
  m_Capabilities.m_bShaderStageSupported[ezGALShaderStage::ComputeShader] = true; // we check this when creating the queue, always has to be supported
  m_Capabilities.m_bSupportsIndirectDraw = true;
  m_Capabilities.m_uiMaxPushConstantsSize = ezMath::Min(m_Properties.properties.limits.maxPushConstantsSize, (ezUInt32)ezMath::MaxValue<ezUInt16>());
  ;
#if EZ_ENABLED(EZ_PLATFORM_LINUX) || EZ_ENABLED(EZ_PLATFORM_ANDROID)
  m_Capabilities.m_bSupportsSharedTextures = m_Extensions.m_bTimelineSemaphore && m_Extensions.m_bExternalMemoryFd && m_Extensions.m_bExternalSemaphoreFd;
#elif EZ_ENABLED(EZ_PLATFORM_WINDOWS)
  m_Capabilities.m_bSupportsSharedTextures = m_Extensions.m_bTimelineSemaphore && m_Extensions.m_bExternalMemoryWin32 && m_Extensions.m_bExternalSemaphoreWin32;
#else
  EZ_ASSERT_NOT_IMPLEMENTED;
#endif
  m_Capabilities.m_bSupportsVSRenderTargetArrayIndex = m_Extensions.m_bShaderViewportIndexLayer;

  m_Capabilities.m_bSupportsConservativeRasterization = m_Extensions.m_bConservativeRasterization;
  m_Capabilities.m_bSupportsDepthBiasClamp = features.features.depthBiasClamp;
  m_Capabilities.m_bSupportsWireframe = features.features.fillModeNonSolid;

  m_Capabilities.m_FormatSupport.SetCount(ezGALResourceFormat::ENUM_COUNT);
  for (ezUInt32 i = 0; i < ezGALResourceFormat::ENUM_COUNT; i++)
  {
    ezGALResourceFormat::Enum format = (ezGALResourceFormat::Enum)i;
    const ezGALFormatLookupEntryVulkan& entry = m_FormatLookupTable.GetFormatInfo(format);
    const vk::FormatProperties formatProps = GetVulkanPhysicalDevice().getFormatProperties(entry.m_format);

    if (formatProps.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImage)
    {
      m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::Texture);
      vk::ImageFormatProperties props;
      vk::Result res = GetVulkanPhysicalDevice().getImageFormatProperties(entry.m_format, vk::ImageType::e2D, vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eSampled, {}, &props);
      if (res == vk::Result::eSuccess)
      {
        if (props.sampleCounts & vk::SampleCountFlagBits::e2)
          m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::MSAA2x);
        if (props.sampleCounts & vk::SampleCountFlagBits::e4)
          m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::MSAA4x);
        if (props.sampleCounts & vk::SampleCountFlagBits::e8)
          m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::MSAA8x);
      }
    }
    if (formatProps.optimalTilingFeatures & vk::FormatFeatureFlagBits::eStorageImage)
      m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::TextureRW);
    if (formatProps.bufferFeatures & vk::FormatFeatureFlagBits::eVertexBuffer)
      m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::VertexAttribute);
    if (ezGALResourceFormat::IsDepthFormat(format))
    {
      if (formatProps.optimalTilingFeatures & vk::FormatFeatureFlagBits::eDepthStencilAttachment)
        m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::RenderTarget);
    }
    else
    {
      if (formatProps.optimalTilingFeatures & vk::FormatFeatureFlagBits::eColorAttachment)
        m_Capabilities.m_FormatSupport[i].Add(ezGALResourceFormatSupport::RenderTarget);
    }
  }
}

void ezGALDeviceVulkan::FlushPlatform()
{
  m_pCommandEncoderImpl->FlushPlatform();
}

void ezGALDeviceVulkan::WaitIdlePlatform()
{
  WaitIdleInternal(false);
}

void ezGALDeviceVulkan::WaitIdleInternal(bool bAddUpdateForNextFrameCommands)
{
  // Make sure command buffers get flushed. Also, no need to add a wait semaphore if we flush anyway, all commands will be done.
  Submit(false, bAddUpdateForNextFrameCommands);
  m_Device.waitIdle();

  DestroyDeadObjects();

  for (ezUInt32 i = 0; i < EZ_ARRAY_SIZE(m_PerFrameData); ++i)
  {
    // First, we wait for all fences for all submit calls. This is necessary to make sure no resources of the frame are still in use by the GPU.
    auto& perFrameData = m_PerFrameData[i];
    for (vk::Fence fence : perFrameData.m_CommandBufferFences)
    {
      vk::Result fenceStatus = m_Device.getFenceStatus(fence);
      if (fenceStatus == vk::Result::eNotReady)
      {
        m_Device.waitForFences(1, &fence, true, 1000000000);
      }
    }
    perFrameData.m_CommandBufferFences.Clear();
  }

  for (ezUInt32 i = 0; i < FRAMES; ++i)
  {
    // Not pretty, but as the fences are already in the deletion queue, we need to flush then from the fence queue before we call ReclaimResources below.
    m_pFenceQueue->FlushReadyFences();
    {
      EZ_LOCK(m_PerFrameData[i].m_pendingDeletionsMutex);
      DeletePendingResources(m_PerFrameData[i].m_pendingDeletionsPrevious);
      DeletePendingResources(m_PerFrameData[i].m_pendingDeletions);
    }
    {
      EZ_LOCK(m_PerFrameData[i].m_reclaimResourcesMutex);
      ReclaimResources(m_PerFrameData[i].m_reclaimResourcesPrevious);
      ReclaimResources(m_PerFrameData[i].m_reclaimResources);
    }
  }
}

vk::PhysicalDeviceFeatures2 ezGALDeviceVulkan::GetPhysicalDeviceFeatures(void* pNext) const
{
  vk::PhysicalDeviceFeatures2 features;
  features.pNext = pNext;
  m_PhysicalDevice.getFeatures2(&features);

  ezStringBuilder sDeviceName = ezStringUtf8(m_Properties.properties.deviceName).GetView();
  // Tessellation test crashes on Mali
  if (sDeviceName == "Mali-G610")
    features.features.tessellationShader = false;
  return features;
}

vk::PipelineStageFlags ezGALDeviceVulkan::GetSupportedStages() const
{
  return m_SupportedStages;
}

vk::PipelineStageFlags ezGALDeviceVulkan::GetUnsupportedStages() const
{
  return m_UnsupportedStages;
}

ezInt32 ezGALDeviceVulkan::GetMemoryIndex(vk::MemoryPropertyFlags properties, const vk::MemoryRequirements& requirements) const
{

  for (ezUInt32 i = 0; i < m_MemoryProperties.memoryTypeCount; ++i)
  {
    const vk::MemoryType& type = m_MemoryProperties.memoryTypes[i];
    if (requirements.memoryTypeBits & (1 << i) && (type.propertyFlags & properties))
    {
      return i;
    }
  }

  return -1;
}

void ezGALDeviceVulkan::DeleteLaterImpl(const PendingDeletion& deletion)
{
  EZ_LOCK(m_PerFrameData[m_uiCurrentPerFrameData].m_pendingDeletionsMutex);
  m_PerFrameData[m_uiCurrentPerFrameData].m_pendingDeletions.PushBack(deletion);
}

void ezGALDeviceVulkan::ReclaimLater(const ReclaimResource& reclaim)
{
  EZ_LOCK(m_PerFrameData[m_uiCurrentPerFrameData].m_reclaimResourcesMutex);
  m_PerFrameData[m_uiCurrentPerFrameData].m_reclaimResources.PushBack(reclaim);
}

void ezGALDeviceVulkan::DeletePendingResources(ezDeque<PendingDeletion>& pendingDeletions)
{
  for (PendingDeletion& deletion : pendingDeletions)
  {
    switch (deletion.m_type)
    {
      case vk::ObjectType::eUnknown:
        if (deletion.m_flags.IsSet(PendingDeletionFlags::IsFileDescriptor))
        {
#if EZ_ENABLED(EZ_PLATFORM_LINUX) || EZ_ENABLED(EZ_PLATFORM_ANDROID)
          int fileDescriptor = static_cast<int>(reinterpret_cast<size_t>(deletion.m_pObject));
          int res = close(fileDescriptor);
          if (res == -1)
          {
            ezLog::Error("close() failed on file descriptor with errno: {}", ezArgErrno(errno));
          }
#else
          EZ_ASSERT_NOT_IMPLEMENTED;
#endif
        }
        else
        {
          EZ_REPORT_FAILURE("Unknown pending deletion");
        }
        break;
      case vk::ObjectType::eImageView:
      {
        vk::ImageView imageView = reinterpret_cast<vk::ImageView&>(deletion.m_pObject);
        m_Device.destroyImageView(imageView);
      }
      break;
      case vk::ObjectType::eImage:
      {
        auto& image = reinterpret_cast<vk::Image&>(deletion.m_pObject);
        OnBeforeImageDestroyed.Broadcast(OnBeforeImageDestroyedData{image, *this});
        if (deletion.m_flags.IsSet(PendingDeletionFlags::UsesExternalMemory))
        {
          m_Device.destroyImage(image);
          auto& deviceMemory = reinterpret_cast<vk::DeviceMemory&>(deletion.m_pContext);
          m_Device.freeMemory(deviceMemory);
        }
        else
        {
          ezMemoryAllocatorVulkan::DestroyImage(image, deletion.m_allocation);
        }
      }
      break;
      case vk::ObjectType::eBuffer:
        ezMemoryAllocatorVulkan::DestroyBuffer(reinterpret_cast<vk::Buffer&>(deletion.m_pObject), deletion.m_allocation);
        break;
      case vk::ObjectType::eBufferView:
        m_Device.destroyBufferView(reinterpret_cast<vk::BufferView&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eFramebuffer:
        m_Device.destroyFramebuffer(reinterpret_cast<vk::Framebuffer&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eRenderPass:
        m_Device.destroyRenderPass(reinterpret_cast<vk::RenderPass&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eSampler:
        m_Device.destroySampler(reinterpret_cast<vk::Sampler&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eSemaphore:
        m_Device.destroySemaphore(reinterpret_cast<vk::Semaphore&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eSwapchainKHR:
        m_Device.destroySwapchainKHR(reinterpret_cast<vk::SwapchainKHR&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eSurfaceKHR:
        m_Instance.destroySurfaceKHR(reinterpret_cast<vk::SurfaceKHR&>(deletion.m_pObject));
        if (ezWindowBase* pWindow = reinterpret_cast<ezWindowBase*>(deletion.m_pContext))
        {
          pWindow->RemoveReference();
        }
        break;
      case vk::ObjectType::eShaderModule:
        m_Device.destroyShaderModule(reinterpret_cast<vk::ShaderModule&>(deletion.m_pObject));
        break;
      case vk::ObjectType::ePipeline:
        m_Device.destroyPipeline(reinterpret_cast<vk::Pipeline&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eDescriptorSetLayout:
        m_Device.destroyDescriptorSetLayout(reinterpret_cast<vk::DescriptorSetLayout&>(deletion.m_pObject));
        break;
      case vk::ObjectType::ePipelineLayout:
        m_Device.destroyPipelineLayout(reinterpret_cast<vk::PipelineLayout&>(deletion.m_pObject));
        break;
      case vk::ObjectType::eDescriptorPool:
        m_Device.destroyDescriptorPool(reinterpret_cast<vk::DescriptorPool&>(deletion.m_pObject));
        break;
      default:
        EZ_REPORT_FAILURE("This object type is not implemented");
        break;
    }
  }
  pendingDeletions.Clear();
}

void ezGALDeviceVulkan::ReclaimResources(ezDeque<ReclaimResource>& resources)
{
  for (ReclaimResource& resource : resources)
  {
    switch (resource.m_type)
    {
      case vk::ObjectType::eSemaphore:
        ezSemaphorePoolVulkan::ReclaimSemaphore(reinterpret_cast<vk::Semaphore&>(resource.m_pObject));
        break;
      case vk::ObjectType::eFence:
        ezFencePoolVulkan::ReclaimFence(reinterpret_cast<vk::Fence&>(resource.m_pObject));
        break;
      case vk::ObjectType::eCommandBuffer:
        static_cast<ezCommandBufferPoolVulkan*>(resource.m_pContext)->ReclaimCommandBuffer(reinterpret_cast<vk::CommandBuffer&>(resource.m_pObject));
        break;
      case vk::ObjectType::eDescriptorPool:
        ezTransientDescriptorSetPoolVulkan::ReclaimPool(reinterpret_cast<vk::DescriptorPool&>(resource.m_pObject));
        break;
      case vk::ObjectType::eDescriptorSet:
        static_cast<ezDescriptorSetPoolVulkan*>(resource.m_pContext)->ReclaimDescriptorSet(reinterpret_cast<vk::DescriptorSet&>(resource.m_pObject), {resource.m_Data});
        break;
      default:
        EZ_REPORT_FAILURE("This object type is not implemented");
        break;
    }
  }
  resources.Clear();
}

void ezGALDeviceVulkan::FillFormatLookupTable()
{
  /// The list below is in the same order as the ezGALResourceFormat enum. No format should be missing except the ones that are just different names for the same enum value.
  vk::Format R32G32B32A32_Formats[] = {vk::Format::eR32G32B32A32Sfloat, vk::Format::eR32G32B32A32Uint, vk::Format::eR32G32B32A32Sint};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAFloat, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32A32Sfloat, R32G32B32A32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32A32Uint, R32G32B32A32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32A32Sint, R32G32B32A32_Formats));

  vk::Format R32G32B32_Formats[] = {vk::Format::eR32G32B32Sfloat, vk::Format::eR32G32B32Uint, vk::Format::eR32G32B32Sint};
  // TODO 3-channel formats are not really supported under vulkan judging by experience
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBFloat, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32Sfloat, R32G32B32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBUInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32Uint, R32G32B32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32B32Sint, R32G32B32_Formats));

  // TODO dunno if these are actually supported for the respective Vulkan device
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::B5G6R5UNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR5G6B5UnormPack16));

  vk::Format B8G8R8A8_Formats[] = {vk::Format::eB8G8R8A8Unorm, vk::Format::eB8G8R8A8Srgb};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BGRAUByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eB8G8R8A8Unorm, B8G8R8A8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BGRAUByteNormalizedsRGB, ezGALFormatLookupEntryVulkan(vk::Format::eB8G8R8A8Srgb, B8G8R8A8_Formats));

  vk::Format R16G16B16A16_Formats[] = {vk::Format::eR16G16B16A16Sfloat, vk::Format::eR16G16B16A16Uint, vk::Format::eR16G16B16A16Unorm, vk::Format::eR16G16B16A16Sint, vk::Format::eR16G16B16A16Snorm};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAHalf, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16B16A16Sfloat, R16G16B16A16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16B16A16Uint, R16G16B16A16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16B16A16Unorm, R16G16B16A16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16B16A16Sint, R16G16B16A16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16B16A16Snorm, R16G16B16A16_Formats));

  vk::Format R32G32_Formats[] = {vk::Format::eR32G32Sfloat, vk::Format::eR32G32Uint, vk::Format::eR32G32Sint};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGFloat, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32Sfloat, R32G32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGUInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32Uint, R32G32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32G32Sint, R32G32_Formats));

  vk::Format R10G10B10A2_Formats[] = {vk::Format::eA2B10G10R10UintPack32, vk::Format::eA2B10G10R10UnormPack32};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGB10A2UInt, ezGALFormatLookupEntryVulkan(vk::Format::eA2B10G10R10UintPack32, R10G10B10A2_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGB10A2UIntNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eA2B10G10R10UnormPack32, R10G10B10A2_Formats));

  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RG11B10Float, ezGALFormatLookupEntryVulkan(vk::Format::eB10G11R11UfloatPack32));

  vk::Format R8G8B8A8_Formats[] = {vk::Format::eR8G8B8A8Unorm, vk::Format::eR8G8B8A8Srgb, vk::Format::eR8G8B8A8Uint, vk::Format::eR8G8B8A8Snorm, vk::Format::eR8G8B8A8Sint};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8B8A8Unorm, R8G8B8A8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUByteNormalizedsRGB, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8B8A8Srgb, R8G8B8A8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAUByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8B8A8Uint, R8G8B8A8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8B8A8Snorm, R8G8B8A8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGBAByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8B8A8Sint, R8G8B8A8_Formats));

  vk::Format R16G16_Formats[] = {vk::Format::eR16G16Sfloat, vk::Format::eR16G16Uint, vk::Format::eR16G16Unorm, vk::Format::eR16G16Sint, vk::Format::eR16G16Snorm};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGHalf, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16Sfloat, R16G16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGUShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16Uint, R16G16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGUShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16Unorm, R16G16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16Sint, R16G16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16G16Snorm, R16G16_Formats));

  vk::Format R8G8_Formats[] = {vk::Format::eR8G8Uint, vk::Format::eR8G8Unorm, vk::Format::eR8G8Sint, vk::Format::eR8G8Snorm};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGUByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8Uint, R8G8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGUByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8Unorm, R8G8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8Sint, R8G8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RGByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8G8Snorm, R8G8_Formats));

  vk::Format R32_Formats[] = {vk::Format::eR32Sfloat, vk::Format::eR32Uint, vk::Format::eR32Sint};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RFloat, ezGALFormatLookupEntryVulkan(vk::Format::eR32Sfloat, R32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RUInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32Uint, R32_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RInt, ezGALFormatLookupEntryVulkan(vk::Format::eR32Sint, R32_Formats));

  vk::Format R16_Formats[] = {vk::Format::eR16Sfloat, vk::Format::eR16Uint, vk::Format::eR16Unorm, vk::Format::eR16Sint, vk::Format::eR16Snorm};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RHalf, ezGALFormatLookupEntryVulkan(vk::Format::eR16Sfloat, R16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RUShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16Uint, R16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RUShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16Unorm, R16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RShort, ezGALFormatLookupEntryVulkan(vk::Format::eR16Sint, R16_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RShortNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR16Snorm, R16_Formats));

  vk::Format R8_Formats[] = {vk::Format::eR8Uint, vk::Format::eR8Unorm, vk::Format::eR8Sint, vk::Format::eR8Snorm};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RUByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8Uint, R8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RUByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8Unorm, R8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RByte, ezGALFormatLookupEntryVulkan(vk::Format::eR8Sint, R8_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::RByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8Snorm, R8_Formats));

  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::AUByteNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eR8Unorm));

  auto SelectDepthFormat = [&](ezArrayPtr<const vk::Format> formats) -> vk::Format
  {
    for (vk::Format format : formats)
    {
      vk::FormatProperties formatProperties;
      m_PhysicalDevice.getFormatProperties(format, &formatProperties);
      if (formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eDepthStencilAttachment)
        return format;
    }
    return vk::Format::eUndefined;
  };

  auto SelectStorageFormat = [](vk::Format depthFormat) -> vk::Format
  {
    switch (depthFormat)
    {
      case vk::Format::eD16Unorm:
        return vk::Format::eR16Unorm;
      case vk::Format::eD16UnormS8Uint:
        return vk::Format::eUndefined;
      case vk::Format::eD24UnormS8Uint:
        return vk::Format::eUndefined;
      case vk::Format::eD32Sfloat:
        return vk::Format::eR32Sfloat;
      case vk::Format::eD32SfloatS8Uint:
        return vk::Format::eR32Sfloat;
      default:
        return vk::Format::eUndefined;
    }
  };

  // Select smallest available depth format.  #TODO_VULKAN support packed eX8D24UnormPack32?
  vk::Format depthFormat = SelectDepthFormat(ezMakeArrayPtr<vk::Format>({vk::Format::eD16Unorm, vk::Format::eD24UnormS8Uint, vk::Format::eD32Sfloat, vk::Format::eD32SfloatS8Uint}));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::D16, ezGALFormatLookupEntryVulkan(depthFormat).R(SelectStorageFormat(depthFormat)));

  // Select closest depth stencil format.
  depthFormat = SelectDepthFormat(ezMakeArrayPtr<vk::Format>({vk::Format::eD24UnormS8Uint, vk::Format::eD32SfloatS8Uint, vk::Format::eD16UnormS8Uint}));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::D24S8, ezGALFormatLookupEntryVulkan(depthFormat).R(SelectStorageFormat(depthFormat)));

  // Select biggest depth format.
  depthFormat = SelectDepthFormat(ezMakeArrayPtr<vk::Format>({vk::Format::eD32Sfloat, vk::Format::eD32SfloatS8Uint, vk::Format::eD24UnormS8Uint, vk::Format::eD16Unorm}));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::DFloat, ezGALFormatLookupEntryVulkan(depthFormat).R(SelectStorageFormat(depthFormat)));

  // Select biggest depth stencil format.
  depthFormat = SelectDepthFormat(ezMakeArrayPtr<vk::Format>({vk::Format::eD32SfloatS8Uint, vk::Format::eD24UnormS8Uint, vk::Format::eD16UnormS8Uint}));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::DFloatS8, ezGALFormatLookupEntryVulkan(depthFormat).R(SelectStorageFormat(depthFormat)));

  vk::Format BC1_Formats[] = {vk::Format::eBc1RgbaUnormBlock, vk::Format::eBc1RgbaSrgbBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC1, ezGALFormatLookupEntryVulkan(vk::Format::eBc1RgbaUnormBlock, BC1_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC1sRGB, ezGALFormatLookupEntryVulkan(vk::Format::eBc1RgbaSrgbBlock, BC1_Formats));

  vk::Format BC2_Formats[] = {vk::Format::eBc2UnormBlock, vk::Format::eBc2SrgbBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC2, ezGALFormatLookupEntryVulkan(vk::Format::eBc2UnormBlock, BC2_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC2sRGB, ezGALFormatLookupEntryVulkan(vk::Format::eBc2SrgbBlock, BC2_Formats));

  vk::Format BC3_Formats[] = {vk::Format::eBc3UnormBlock, vk::Format::eBc3SrgbBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC3, ezGALFormatLookupEntryVulkan(vk::Format::eBc3UnormBlock, BC3_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC3sRGB, ezGALFormatLookupEntryVulkan(vk::Format::eBc3SrgbBlock, BC3_Formats));

  vk::Format BC4_Formats[] = {vk::Format::eBc4UnormBlock, vk::Format::eBc4SnormBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC4UNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eBc4UnormBlock, BC4_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC4Normalized, ezGALFormatLookupEntryVulkan(vk::Format::eBc4SnormBlock, BC4_Formats));

  vk::Format BC5_Formats[] = {vk::Format::eBc5UnormBlock, vk::Format::eBc5SnormBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC5UNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eBc5UnormBlock, BC5_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC5Normalized, ezGALFormatLookupEntryVulkan(vk::Format::eBc5SnormBlock, BC5_Formats));

  vk::Format BC6_Formats[] = {vk::Format::eBc6HUfloatBlock, vk::Format::eBc6HSfloatBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC6UFloat, ezGALFormatLookupEntryVulkan(vk::Format::eBc6HUfloatBlock, BC6_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC6Float, ezGALFormatLookupEntryVulkan(vk::Format::eBc6HSfloatBlock, BC6_Formats));

  vk::Format BC7_Formats[] = {vk::Format::eBc7UnormBlock, vk::Format::eBc7SrgbBlock};
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC7UNormalized, ezGALFormatLookupEntryVulkan(vk::Format::eBc7UnormBlock, BC7_Formats));
  m_FormatLookupTable.SetFormatInfo(ezGALResourceFormat::BC7UNormalizedsRGB, ezGALFormatLookupEntryVulkan(vk::Format::eBc7SrgbBlock, BC7_Formats));

  if (false)
  {
    EZ_LOG_BLOCK("GAL Resource Formats");
    for (ezUInt32 i = 1; i < ezGALResourceFormat::ENUM_COUNT; i++)
    {
      const ezGALFormatLookupEntryVulkan& entry = m_FormatLookupTable.GetFormatInfo((ezGALResourceFormat::Enum)i);

      vk::FormatProperties formatProperties;
      m_PhysicalDevice.getFormatProperties(entry.m_format, &formatProperties);

      const bool bSampled = static_cast<bool>(formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImage);
      const bool bColorAttachment = static_cast<bool>(formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eColorAttachment);
      const bool bDepthAttachment = static_cast<bool>(formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eDepthStencilAttachment);
      const bool bStorageImage = static_cast<bool>(formatProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eStorageImage);

      const bool bTexel = static_cast<bool>(formatProperties.bufferFeatures & vk::FormatFeatureFlagBits::eUniformTexelBuffer);
      const bool bStorageTexel = static_cast<bool>(formatProperties.bufferFeatures & vk::FormatFeatureFlagBits::eStorageTexelBuffer);
      const bool bVertex = static_cast<bool>(formatProperties.bufferFeatures & vk::FormatFeatureFlagBits::eVertexBuffer);

      ezStringBuilder sTemp;
      ezReflectionUtils::EnumerationToString(ezGetStaticRTTI<ezGALResourceFormat>(), i, sTemp, ezReflectionUtils::EnumConversionMode::ValueNameOnly);

      ezLog::Info("OptTiling S: {}, UAV: {}, CA: {}, DA: {}. Buffer: T: {}, ST: {}, V: {}, Format {} -> {}", bSampled ? 1 : 0, bStorageImage ? 1 : 0, bColorAttachment ? 1 : 0, bDepthAttachment ? 1 : 0, bTexel ? 1 : 0, bStorageTexel ? 1 : 0, bVertex ? 1 : 0, sTemp, vk::to_string(entry.m_format).c_str());
    }
  }
}

const ezGALSharedTexture* ezGALDeviceVulkan::GetSharedTexture(ezGALTextureHandle hTexture) const
{
  auto pTexture = GetTexture(hTexture);
  if (pTexture == nullptr)
  {
    return nullptr;
  }

  // Resolve proxy texture if any
  return static_cast<const ezGALSharedTextureVulkan*>(pTexture->GetParentResource());
}

void ezGALDeviceVulkan::AddWaitSemaphore(const SemaphoreInfo& waitSemaphore)
{
  // #TODO_VULKAN Assert is in render pipeline, thread safety
  if (waitSemaphore.m_type == vk::SemaphoreType::eTimeline)
    m_WaitSemaphores.InsertAt(0, waitSemaphore);
  else
    m_WaitSemaphores.PushBack(waitSemaphore);
}

void ezGALDeviceVulkan::AddSignalSemaphore(const SemaphoreInfo& signalSemaphore)
{
  // #TODO_VULKAN Assert is in render pipeline, thread safety
  if (signalSemaphore.m_type == vk::SemaphoreType::eTimeline)
    m_SignalSemaphores.InsertAt(0, signalSemaphore);
  else
    m_SignalSemaphores.PushBack(signalSemaphore);
}

ezGALGraphicsPipeline* ezGALDeviceVulkan::CreateGraphicsPipelinePlatform(const ezGALGraphicsPipelineCreationDescription& Description)
{
  ezGALGraphicsPipelineVulkan* pGraphicsPipeline = EZ_NEW(&m_Allocator, ezGALGraphicsPipelineVulkan, Description);

  if (pGraphicsPipeline->InitPlatform(this).Succeeded())
  {
    return pGraphicsPipeline;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pGraphicsPipeline);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyGraphicsPipelinePlatform(ezGALGraphicsPipeline* pGraphicsPipeline)
{
  ezGALGraphicsPipelineVulkan* pGraphicsPipelineVulkan = static_cast<ezGALGraphicsPipelineVulkan*>(pGraphicsPipeline);
  pGraphicsPipelineVulkan->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pGraphicsPipelineVulkan);
}

ezGALComputePipeline* ezGALDeviceVulkan::CreateComputePipelinePlatform(const ezGALComputePipelineCreationDescription& Description)
{
  ezGALComputePipelineVulkan* pComputePipeline = EZ_NEW(&m_Allocator, ezGALComputePipelineVulkan, Description);

  if (pComputePipeline->InitPlatform(this).Succeeded())
  {
    return pComputePipeline;
  }
  else
  {
    EZ_DELETE(&m_Allocator, pComputePipeline);
    return nullptr;
  }
}

void ezGALDeviceVulkan::DestroyComputePipelinePlatform(ezGALComputePipeline* pComputePipeline)
{
  ezGALComputePipelineVulkan* pComputePipelineVulkan = static_cast<ezGALComputePipelineVulkan*>(pComputePipeline);
  pComputePipelineVulkan->DeInitPlatform(this).IgnoreResult();
  EZ_DELETE(&m_Allocator, pComputePipelineVulkan);
}

ezDescriptorWritePoolVulkan& ezGALDeviceVulkan::GetDescriptorWritePool() const
{
  return m_pCommandEncoderImpl->GetDescriptorWritePool();
}

EZ_STATICLINK_FILE(RendererVulkan, RendererVulkan_Device_Implementation_DeviceVulkan);
