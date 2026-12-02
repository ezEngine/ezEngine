#include <RendererCore/RendererCorePCH.h>

#include <Core/Console/ConsoleFunction.h>
#include <Core/World/World.h>
#include <Foundation/Application/Application.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/Memory/CommonAllocators.h>
#include <Foundation/Utilities/DGMLWriter.h>
#include <RendererCore/Pipeline/RenderPipeline.h>
#include <RendererCore/Pipeline/View.h>
#include <RendererCore/RenderGraph/RenderGraphManager.h>
#include <RendererCore/RenderWorld/RenderWorld.h>

#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Profiling/Profiling.h>

ezCVarBool cvar_RenderingMultithreading("Rendering.Multithreading", true, ezCVarFlags::Default, "Enables multi-threaded update and rendering");
ezCVarBool cvar_RenderingCachingStaticObjects("Rendering.Caching.StaticObjects", true, ezCVarFlags::Default, "Enables render data caching of static objects");

ezEvent<ezView*, ezMutex> ezRenderWorld::s_ViewCreatedEvent;
ezEvent<ezView*, ezMutex> ezRenderWorld::s_ViewDeletedEvent;

ezEvent<void*> ezRenderWorld::s_CameraConfigsModifiedEvent;
bool ezRenderWorld::s_bModifyingCameraConfigs = false;
ezMap<ezString, ezRenderWorld::CameraConfig> ezRenderWorld::s_CameraConfigs;

ezEvent<const ezRenderWorldExtractionEvent&, ezMutex> ezRenderWorld::s_ExtractionEvent;
ezEvent<const ezRenderWorldRenderEvent&, ezMutex> ezRenderWorld::s_RenderEvent;
ezUInt64 ezRenderWorld::s_uiFrameCounter;
float ezRenderWorld::s_fDisplayScale = 1.0f;
ezUInt32 ezRenderWorld::s_uiAutoRenderScaleMaxPixels = 1920 * 1080;

namespace
{
  static bool s_bInExtract;
  static ezThreadID s_RenderingThreadID;

  static ezMutex s_ExtractTasksMutex;
  static ezDynamicArray<ezTaskGroupID> s_ExtractTasks;

  static ezMutex s_ViewsMutex;
  static ezIdTable<ezViewId, ezView*> s_Views;

  static ezDynamicArray<ezViewHandle> s_MainViews;

  static ezMutex s_ViewsToRenderMutex;
  static ezDynamicArray<ezView*> s_ViewsToRender;

  static ezDynamicArray<ezSharedPtr<ezRenderPipeline>> s_FilteredRenderPipelines[2];

  struct PipelineToRebuild
  {
    EZ_DECLARE_POD_TYPE();

    ezRenderPipeline* m_pPipeline;
    ezViewHandle m_hView;
  };

  static ezMutex s_PipelinesToRebuildMutex;
  static ezDynamicArray<PipelineToRebuild> s_PipelinesToRebuild;

  static ezProxyAllocator* s_pCacheAllocator;

  static ezMutex s_CachedRenderDataMutex;
  using CachedRenderDataPerComponent = ezHybridArray<const ezRenderData*, 4>;
  static ezHashTable<ezComponentHandle, CachedRenderDataPerComponent> s_CachedRenderData;
  static ezDynamicArray<const ezRenderData*> s_DeletedRenderData;

  enum
  {
    MaxNumNewCacheEntries = 32 * 1024 // EXPERIMENT: was 32
  };

  static bool s_bWriteRenderPipelineDgml = false;
  static ezConsoleFunction<void()> s_ConFunc_WriteRenderPipelineDgml("WriteRenderPipelineDgml", "()", []()
    { s_bWriteRenderPipelineDgml = true; });
} // namespace

namespace ezInternal
{
  struct RenderDataCache
  {
    RenderDataCache(ezAllocator* pAllocator)
      : m_PerObjectCaches(pAllocator)
    {
      for (ezUInt32 i = 0; i < MaxNumNewCacheEntries; ++i)
      {
        m_NewEntriesPerComponent.PushBack(NewEntryPerComponent(pAllocator));
      }
    }

    struct PerObjectCache
    {
      PerObjectCache() = default;

      PerObjectCache(ezAllocator* pAllocator)
        : m_Entries(pAllocator)
      {
      }

      ezHybridArray<RenderDataCacheEntry, 4> m_Entries;
      ezUInt16 m_uiVersion = 0;
      bool m_bHasDependencies = false;
    };

    struct PerObjectDependenciesCache
    {
      ezSmallArray<ezTextureDependency, 4> m_TextureDependencies;
      ezSmallArray<ezBufferDependency, 4> m_BufferDependencies;
      ezUInt16 m_uiVersion = 0;
    };

    ezDynamicArray<PerObjectCache> m_PerObjectCaches;
    ezHashTable<ezUInt32, PerObjectDependenciesCache> m_PerObjectDependenciesCache;

    struct NewEntryPerComponent
    {
      NewEntryPerComponent(ezAllocator* pAllocator)
        : m_Cache(pAllocator)
      {
      }

      ezGameObjectHandle m_hOwnerObject;
      ezComponentHandle m_hOwnerComponent;
      PerObjectCache m_Cache;
      ezSmallArray<ezTextureDependency, 2> m_TextureDependencies;
      ezSmallArray<ezBufferDependency, 2> m_BufferDependencies;
    };

    ezStaticArray<NewEntryPerComponent, MaxNumNewCacheEntries> m_NewEntriesPerComponent;
    ezAtomicInteger32 m_NewEntriesCount;
  };

#if EZ_ENABLED(EZ_PLATFORM_64BIT)
  static_assert(sizeof(RenderDataCacheEntry) == 16);
#endif
} // namespace ezInternal

// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(RendererCore, RenderWorld)

  BEGIN_SUBSYSTEM_DEPENDENCIES
    "Foundation",
    "Core"
  END_SUBSYSTEM_DEPENDENCIES

  ON_HIGHLEVELSYSTEMS_STARTUP
  {
    ezRenderWorld::OnEngineStartup();
  }

  ON_HIGHLEVELSYSTEMS_SHUTDOWN
  {
    ezRenderWorld::OnEngineShutdown();
  }

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

ezViewHandle ezRenderWorld::CreateView(ezStringView sName, ezView*& out_pView)
{
  ezView* pView = EZ_DEFAULT_NEW(ezView);

  {
    EZ_LOCK(s_ViewsMutex);
    pView->m_InternalId = s_Views.Insert(pView);
  }

  pView->SetName(sName);

  pView->m_pRenderDataCache = EZ_NEW(s_pCacheAllocator, ezInternal::RenderDataCache, s_pCacheAllocator);

  s_ViewCreatedEvent.Broadcast(pView);

  out_pView = pView;
  return pView->GetHandle();
}

void ezRenderWorld::DeleteView(const ezViewHandle& hView)
{
  ezView* pView = nullptr;

  {
    EZ_LOCK(s_ViewsMutex);
    if (!s_Views.Remove(hView, &pView))
      return;
  }

  s_ViewDeletedEvent.Broadcast(pView);

  EZ_DELETE(s_pCacheAllocator, pView->m_pRenderDataCache);

  {
    EZ_LOCK(s_PipelinesToRebuildMutex);

    for (ezUInt32 i = s_PipelinesToRebuild.GetCount(); i-- > 0;)
    {
      if (s_PipelinesToRebuild[i].m_hView == hView)
      {
        s_PipelinesToRebuild.RemoveAtAndCopy(i);
      }
    }
  }

  RemoveMainView(hView);

  EZ_DEFAULT_DELETE(pView);
}

bool ezRenderWorld::TryGetView(const ezViewHandle& hView, ezView*& out_pView)
{
  EZ_LOCK(s_ViewsMutex);
  return s_Views.TryGetValue(hView, out_pView);
}

ezView* ezRenderWorld::GetViewByUsageHint(ezCameraUsageHint::Enum usageHint, ezCameraUsageHint::Enum alternativeUsageHint /*= ezCameraUsageHint::None*/, const ezWorld* pWorld /*= nullptr*/)
{
  EZ_LOCK(s_ViewsMutex);

  ezView* pAlternativeView = nullptr;

  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    if (pWorld != nullptr && pView->GetWorld() != pWorld)
      continue;

    if (pView->GetCameraUsageHint() == usageHint)
    {
      return pView;
    }
    else if (alternativeUsageHint != ezCameraUsageHint::None && pView->GetCameraUsageHint() == alternativeUsageHint)
    {
      pAlternativeView = pView;
    }
  }

  return pAlternativeView;
}

void ezRenderWorld::AddMainView(const ezViewHandle& hView)
{
  EZ_ASSERT_DEV(!s_bInExtract, "Cannot add main view during extraction");

  if (!s_MainViews.Contains(hView))
    s_MainViews.PushBack(hView);
}

void ezRenderWorld::RemoveMainView(const ezViewHandle& hView)
{
  ezUInt32 uiIndex = s_MainViews.IndexOf(hView);
  if (uiIndex != ezInvalidIndex)
  {
    EZ_ASSERT_DEV(!s_bInExtract, "Cannot remove main view during extraction");
    s_MainViews.RemoveAtAndCopy(uiIndex);
  }
}

void ezRenderWorld::ClearMainViews()
{
  EZ_ASSERT_DEV(!s_bInExtract, "Cannot clear main views during extraction");

  s_MainViews.Clear();
}

ezArrayPtr<ezViewHandle> ezRenderWorld::GetMainViews()
{
  return s_MainViews;
}

bool ezRenderWorld::IsRenderingScheduled()
{
  return !s_MainViews.IsEmpty() || !s_FilteredRenderPipelines[GetDataIndexForRendering()].IsEmpty();
}

void ezRenderWorld::CacheRenderData(const ezView& view, const ezGameObjectHandle& hOwnerObject, const ezComponentHandle& hOwnerComponent, ezUInt16 uiComponentVersion, ezArrayPtr<ezInternal::RenderDataCacheEntry> cacheEntries, ezArrayPtr<const ezTextureDependency> textureDependencies, ezArrayPtr<const ezBufferDependency> bufferDependencies)
{
  if (cvar_RenderingCachingStaticObjects)
  {
    ezUInt32 uiNewEntriesCount = view.m_pRenderDataCache->m_NewEntriesCount;
    if (uiNewEntriesCount >= MaxNumNewCacheEntries)
    {
      return;
    }

    uiNewEntriesCount = view.m_pRenderDataCache->m_NewEntriesCount.Increment();
    if (uiNewEntriesCount <= MaxNumNewCacheEntries)
    {
      auto& newEntry = view.m_pRenderDataCache->m_NewEntriesPerComponent[uiNewEntriesCount - 1];
      newEntry.m_hOwnerObject = hOwnerObject;
      newEntry.m_hOwnerComponent = hOwnerComponent;
      newEntry.m_Cache.m_Entries = cacheEntries;
      newEntry.m_Cache.m_uiVersion = uiComponentVersion;
      newEntry.m_TextureDependencies = textureDependencies;
      newEntry.m_BufferDependencies = bufferDependencies;
    }
  }
}

void ezRenderWorld::DeleteAllCachedRenderData()
{
  EZ_PROFILE_SCOPE("DeleteAllCachedRenderData");

  EZ_ASSERT_DEV(!s_bInExtract, "Cannot delete cached render data during extraction");

  {
    EZ_LOCK(s_ViewsMutex);

    for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
    {
      ezView* pView = it.Value();
      pView->m_pRenderDataCache->m_PerObjectCaches.Clear();
      pView->m_pRenderDataCache->m_PerObjectDependenciesCache.Clear();
    }
  }

  {
    EZ_LOCK(s_CachedRenderDataMutex);

    for (auto it = s_CachedRenderData.GetIterator(); it.IsValid(); ++it)
    {
      auto& cachedRenderDataPerComponent = it.Value();

      for (auto pCachedRenderData : cachedRenderDataPerComponent)
      {
        s_DeletedRenderData.PushBack(pCachedRenderData);
      }

      cachedRenderDataPerComponent.Clear();
    }
  }
}

void ezRenderWorld::DeleteCachedRenderData(const ezGameObjectHandle& hOwnerObject, const ezComponentHandle& hOwnerComponent)
{
  EZ_ASSERT_DEV(!s_bInExtract, "Cannot delete cached render data during extraction");

  DeleteCachedRenderDataInternal(hOwnerObject);

  EZ_LOCK(s_CachedRenderDataMutex);

  CachedRenderDataPerComponent* pCachedRenderDataPerComponent = nullptr;
  if (s_CachedRenderData.TryGetValue(hOwnerComponent, pCachedRenderDataPerComponent))
  {
    for (auto pCachedRenderData : *pCachedRenderDataPerComponent)
    {
      s_DeletedRenderData.PushBack(pCachedRenderData);
    }

    s_CachedRenderData.Remove(hOwnerComponent);
  }
}

void ezRenderWorld::ResetRenderDataCache(ezView& ref_view)
{
  ref_view.m_pRenderDataCache->m_PerObjectCaches.Clear();
  ref_view.m_pRenderDataCache->m_PerObjectDependenciesCache.Clear();
  ref_view.m_pRenderDataCache->m_NewEntriesCount = 0;

  if (ref_view.GetWorld() != nullptr)
  {
    if (ref_view.GetWorld()->GetObjectDeletionEvent().HasEventHandler(&ezRenderWorld::DeleteCachedRenderDataForObject) == false)
    {
      ref_view.GetWorld()->GetObjectDeletionEvent().AddEventHandler(&ezRenderWorld::DeleteCachedRenderDataForObject);
    }
  }
}

void ezRenderWorld::DeleteCachedRenderDataForObject(const ezGameObject* pOwnerObject)
{
  EZ_ASSERT_DEV(!s_bInExtract, "Cannot delete cached render data during extraction");

  DeleteCachedRenderDataInternal(pOwnerObject->GetHandle());

  EZ_LOCK(s_CachedRenderDataMutex);

  auto components = pOwnerObject->GetComponents();
  for (auto pComponent : components)
  {
    ezComponentHandle hComponent = pComponent->GetHandle();

    CachedRenderDataPerComponent* pCachedRenderDataPerComponent = nullptr;
    if (s_CachedRenderData.TryGetValue(hComponent, pCachedRenderDataPerComponent))
    {
      for (auto pCachedRenderData : *pCachedRenderDataPerComponent)
      {
        s_DeletedRenderData.PushBack(pCachedRenderData);
      }

      s_CachedRenderData.Remove(hComponent);
    }
  }
}

void ezRenderWorld::DeleteCachedRenderDataForObjectRecursive(const ezGameObject* pOwnerObject)
{
  DeleteCachedRenderDataForObject(pOwnerObject);

  for (auto it = pOwnerObject->GetChildren(); it.IsValid(); ++it)
  {
    DeleteCachedRenderDataForObjectRecursive(it);
  }
}

ezArrayPtr<const ezInternal::RenderDataCacheEntry> ezRenderWorld::GetCachedRenderData(const ezView& view, const ezGameObjectHandle& hOwner, ezUInt16 uiComponentVersion, ezArrayPtr<const ezTextureDependency>& out_textureDependencies, ezArrayPtr<const ezBufferDependency>& out_bufferDependencies)
{
  if (cvar_RenderingCachingStaticObjects)
  {
    const auto& perObjectCaches = view.m_pRenderDataCache->m_PerObjectCaches;
    ezUInt32 uiCacheIndex = hOwner.GetInternalID().m_InstanceIndex;
    if (uiCacheIndex < perObjectCaches.GetCount())
    {
      auto& perObjectCache = perObjectCaches[uiCacheIndex];
      if (perObjectCache.m_uiVersion == uiComponentVersion)
      {
        if (perObjectCache.m_bHasDependencies)
        {
          const auto& perObjectDependenciesCaches = view.m_pRenderDataCache->m_PerObjectDependenciesCache;
          ezUInt32 uiCacheIndex = hOwner.GetInternalID().m_InstanceIndex;

          auto it = perObjectDependenciesCaches.Find(uiCacheIndex);
          if (it.IsValid() && it.Value().m_uiVersion == uiComponentVersion)
          {
            out_textureDependencies = it.Value().m_TextureDependencies;
            out_bufferDependencies = it.Value().m_BufferDependencies;
          }
        }

        return perObjectCache.m_Entries;
      }
    }
  }

  return ezArrayPtr<const ezInternal::RenderDataCacheEntry>();
}

void ezRenderWorld::AddViewToRender(const ezViewHandle& hView)
{
  ezView* pView = nullptr;
  if (!TryGetView(hView, pView))
    return;

  if (!pView->IsValid())
    return;

  {
    EZ_LOCK(s_ViewsToRenderMutex);
    EZ_ASSERT_DEV(s_bInExtract, "Render views need to be collected during extraction");

    // make sure the view is put at the end of the array, if it is already there, reorder it
    // this ensures that the views that have been referenced by the last other view, get rendered first
    ezUInt32 uiIndex = s_ViewsToRender.IndexOf(pView);
    if (uiIndex != ezInvalidIndex)
    {
      s_ViewsToRender.RemoveAtAndCopy(uiIndex);
      s_ViewsToRender.PushBack(pView);
      return;
    }

    s_ViewsToRender.PushBack(pView);
  }

  if (cvar_RenderingMultithreading)
  {
    ezTaskGroupID extractTaskID = ezTaskSystem::StartSingleTask(pView->GetExtractTask(), ezTaskPriority::EarlyThisFrame);

    {
      EZ_LOCK(s_ExtractTasksMutex);
      s_ExtractTasks.PushBack(extractTaskID);
    }
  }
  else
  {
    pView->ExtractData();
  }
}

void ezRenderWorld::AddViewDependency(const ezView& consumerView, ezGALTextureHandle hTexture, ezBitflags<ezGALResourceState> requiredState, ezBitflags<ezGALShaderStageFlags> stage)
{
  EZ_ASSERT_DEV(s_bInExtract, "AddViewDependency must be called during extraction");

  if (consumerView.m_pRenderPipeline)
  {
    consumerView.m_pRenderPipeline->AddViewDependency(hTexture, requiredState, stage);
  }
}

void ezRenderWorld::AddViewDependency(const ezView& consumerView, ezGALBufferHandle hBuffer, ezBitflags<ezGALResourceState> requiredState, ezBitflags<ezGALShaderStageFlags> stage)
{
  EZ_ASSERT_DEV(s_bInExtract, "AddViewDependency must be called during extraction");

  if (consumerView.m_pRenderPipeline)
  {
    consumerView.m_pRenderPipeline->AddViewDependency(hBuffer, requiredState, stage);
  }
}

void ezRenderWorld::ExtractMainViews()
{
  EZ_ASSERT_DEV(!s_bInExtract, "ExtractMainViews must not be called from multiple threads.");

  s_bInExtract = true;

  // must happen before the BeginExtraction broadcast, since listeners may call AddViewToRender,
  // which appends the tasks that we have to wait for below
  if (cvar_RenderingMultithreading)
  {
    EZ_LOCK(s_ExtractTasksMutex);
    s_ExtractTasks.Clear();
  }

  ezRenderWorldExtractionEvent extractionEvent;
  extractionEvent.m_Type = ezRenderWorldExtractionEvent::Type::BeginExtraction;
  extractionEvent.m_uiFrameCounter = s_uiFrameCounter;
  s_ExtractionEvent.Broadcast(extractionEvent);

  if (cvar_RenderingMultithreading)
  {
    ezTaskGroupID extractTaskID = ezTaskSystem::CreateTaskGroup(ezTaskPriority::EarlyThisFrame);
    s_ExtractTasks.PushBack(extractTaskID);

    {
      EZ_LOCK(s_ViewsMutex);

      for (ezUInt32 i = 0; i < s_MainViews.GetCount(); ++i)
      {
        ezView* pView = nullptr;
        if (s_Views.TryGetValue(s_MainViews[i], pView) && pView->IsValid())
        {
          s_ViewsToRender.PushBack(pView);
          ezTaskSystem::AddTaskToGroup(extractTaskID, pView->GetExtractTask());
        }
      }
    }

    ezTaskSystem::StartTaskGroup(extractTaskID);

    {
      EZ_PROFILE_SCOPE("Wait for Extraction");

      while (true)
      {
        ezTaskGroupID taskID;

        {
          EZ_LOCK(s_ExtractTasksMutex);
          if (s_ExtractTasks.IsEmpty())
            break;

          taskID = s_ExtractTasks.PeekBack();
          s_ExtractTasks.PopBack();
        }

        ezTaskSystem::WaitForGroup(taskID);
      }
    }
  }
  else
  {
    for (ezUInt32 i = 0; i < s_MainViews.GetCount(); ++i)
    {
      ezView* pView = nullptr;
      if (s_Views.TryGetValue(s_MainViews[i], pView) && pView->IsValid())
      {
        s_ViewsToRender.PushBack(pView);
        pView->ExtractData();
      }
    }
  }

  extractionEvent.m_Type = ezRenderWorldExtractionEvent::Type::EndExtraction;
  s_ExtractionEvent.Broadcast(extractionEvent);

  // filter out duplicates and reverse order so that dependent views are rendered first
  {
    auto& filteredRenderPipelines = s_FilteredRenderPipelines[GetDataIndexForExtraction()];
    filteredRenderPipelines.Clear();

    for (ezUInt32 i = s_ViewsToRender.GetCount(); i-- > 0;)
    {
      auto& pView = s_ViewsToRender[i];
      if (!pView->IsValid())
        continue;

      auto& pRenderPipeline = pView->m_pRenderPipeline;
      if (!filteredRenderPipelines.Contains(pRenderPipeline))
      {
        filteredRenderPipelines.PushBack(pRenderPipeline);
      }
    }

    s_ViewsToRender.Clear();
  }

  s_bInExtract = false;
}

void ezRenderWorld::Render(ezRenderContext* pRenderContext)
{
  const ezUInt64 uiRenderFrame = ezRenderWorld::GetUseMultithreadedRendering() ? ezRenderWorld::GetFrameCounter() - 1 : ezRenderWorld::GetFrameCounter();
  ezStringBuilder sb;
  sb.SetFormat("RENDER FRAME {}", uiRenderFrame);
  EZ_PROFILE_SCOPE(sb.GetData());

  ezRenderWorldRenderEvent renderEvent;
  renderEvent.m_Type = ezRenderWorldRenderEvent::Type::BeginRender;
  renderEvent.m_uiFrameCounter = s_uiFrameCounter;
  {
    EZ_PROFILE_SCOPE("BeginRender");
    s_RenderEvent.Broadcast(renderEvent);
  }

  if (!cvar_RenderingMultithreading)
  {
    RebuildPipelines();
  }

  auto& filteredRenderPipelines = s_FilteredRenderPipelines[GetDataIndexForRendering()];

  if (s_bWriteRenderPipelineDgml)
  {
    // Executed via WriteRenderPipelineDgml console command.
    s_bWriteRenderPipelineDgml = false;
    const ezDateTime dt = ezDateTime::MakeFromTimestamp(ezTimestamp::CurrentTimestamp());
    for (ezUInt32 i = 0; i < filteredRenderPipelines.GetCount(); ++i)
    {
      auto& pRenderPipeline = filteredRenderPipelines[i];
      ezStringBuilder sPath(":appdata/Profiling/", ezApplication::GetApplicationInstance()->GetApplicationName());
      sPath.AppendFormat("_{0}-{1}-{2}_{3}-{4}-{5}_Pipeline{}_{}.dgml", dt.GetYear(), ezArgU(dt.GetMonth(), 2, true), ezArgU(dt.GetDay(), 2, true), ezArgU(dt.GetHour(), 2, true), ezArgU(dt.GetMinute(), 2, true), ezArgU(dt.GetSecond(), 2, true), i, pRenderPipeline->GetViewName().GetData());

      ezDGMLGraph graph(ezDGMLGraph::Direction::TopToBottom);
      pRenderPipeline->CreateDgmlGraph(graph);
      if (ezDGMLGraphWriter::WriteGraphToFile(sPath, graph).Failed())
      {
        ezLog::Error("Failed to write render pipeline dgml: {}", sPath);
      }
    }
  }

  for (auto& pRenderPipeline : filteredRenderPipelines)
  {
    // If we are the only one holding a reference to the pipeline skip rendering. The pipeline is not needed anymore and will be deleted soon.
    if (pRenderPipeline->GetRefCount() > 1 && pRenderPipeline->ShouldRender())
    {
      pRenderPipeline->EnqueueRenderGraph(pRenderContext);
    }
    pRenderPipeline = nullptr;
  }
  ezRenderGraphManager::ExecuteRenderGraphs(ezGALDevice::GetDefaultDevice());

  filteredRenderPipelines.Clear();
  /// NOTE: (Only Applies When Tracy is Enabled.)Tracy Seems to declare Timers in the same scope, so dual profile macros can throw: '__tracy_scoped_zone' : redefinition; multitple initalization, so we must scope the two events.
  {
    renderEvent.m_Type = ezRenderWorldRenderEvent::Type::EndRender;
    EZ_PROFILE_SCOPE("EndRender");
    s_RenderEvent.Broadcast(renderEvent);
  }
}

void ezRenderWorld::BeginFrame()
{
  EZ_PROFILE_SCOPE("BeginFrame");

  s_RenderingThreadID = ezThreadUtils::GetCurrentThreadID();
  ezGALDevice* pDevice = ezGALDevice::GetDefaultDevice();


  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    pView->EnsureUpToDate();
  }


  auto& filteredRenderPipelines = s_FilteredRenderPipelines[GetDataIndexForRendering()];
  for (auto& pRenderPipeline : filteredRenderPipelines)
  {
    ezGALSwapChainHandle hSwapChain = pRenderPipeline->GetRenderData().GetViewData().m_hSwapChain;
    if (!hSwapChain.IsInvalidated())
    {
      pDevice->EnqueueFrameSwapChain(hSwapChain);
    }
  }

  const ezUInt64 uiRenderFrame = ezRenderWorld::GetUseMultithreadedRendering() ? ezRenderWorld::GetFrameCounter() - 1 : ezRenderWorld::GetFrameCounter();
  // This will acquire swap-chain textures and may have changed size
  {
    ezLogBlock b("Device::BeginFrame");
    pDevice->BeginFrame(uiRenderFrame);
  }
  RebuildPipelines();
}

void ezRenderWorld::EndFrame()
{
  EZ_PROFILE_SCOPE("ezRenderWorld::EndFrame");
  ezGALDevice::GetDefaultDevice()->EndFrame();

  ++s_uiFrameCounter;

  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    if (pView->IsValid())
    {
      pView->ReadBackPassProperties();
    }
  }

  ClearRenderDataCache();
  UpdateRenderDataCache();

  s_RenderingThreadID = (ezThreadID)0;
}

bool ezRenderWorld::GetUseMultithreadedRendering()
{
  return cvar_RenderingMultithreading;
}


bool ezRenderWorld::IsRenderingThread()
{
  return s_RenderingThreadID == ezThreadUtils::GetCurrentThreadID();
}

float ezRenderWorld::GetEffectiveRenderScale(const ezView* pView, float fRequestedScale)
{
  if (fRequestedScale > 0.0f)
  {
    return ezMath::Clamp<float>(fRequestedScale, 0.1f, 1.0f);
  }

  if (pView == nullptr)
    return 1.0f;

  const ezRectFloat& viewport = pView->GetViewport();
  const float fPixels = viewport.width * viewport.height;
  if (fPixels <= 0.0f)
    return 1.0f;

  const float fScale = ezMath::Sqrt(static_cast<float>(s_uiAutoRenderScaleMaxPixels) / fPixels);

  // With 1/n every rendered pixel covers the same number of screen pixels, other scales blur some rows and columns more than others.
  for (ezUInt32 n = 1; n <= 4; ++n)
  {
    const float fIntegerScale = 1.0f / n;
    if (fScale >= fIntegerScale * 0.9f && (n == 1 || fScale <= fIntegerScale * 1.15f))
      return fIntegerScale;
  }

  // Steps of 5% match the slider in the settings menu.
  return ezMath::Clamp(ezMath::RoundToMultiple(fScale, 0.05f), 0.25f, 1.0f);
}

void ezRenderWorld::SetAutoRenderScaleMaxPixels(ezUInt32 uiMaxPixels)
{
  EZ_ASSERT_DEV(uiMaxPixels > 0, "The pixel count must not be zero.");
  s_uiAutoRenderScaleMaxPixels = uiMaxPixels;
}

void ezRenderWorld::DeleteCachedRenderDataInternal(const ezGameObjectHandle& hOwnerObject)
{
  ezUInt32 uiCacheIndex = hOwnerObject.GetInternalID().m_InstanceIndex;
  ezWorld* pWorld = ezWorld::GetWorld(hOwnerObject);

  EZ_LOCK(s_ViewsMutex);

  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    if (pView->GetWorld() != nullptr && pView->GetWorld() == pWorld)
    {
      auto& perObjectCaches = pView->m_pRenderDataCache->m_PerObjectCaches;

      if (uiCacheIndex < perObjectCaches.GetCount())
      {
        perObjectCaches[uiCacheIndex].m_Entries.Clear();
        perObjectCaches[uiCacheIndex].m_uiVersion = 0;
      }

      pView->m_pRenderDataCache->m_PerObjectDependenciesCache.Remove(uiCacheIndex);
    }
  }
}

void ezRenderWorld::ClearRenderDataCache()
{
  EZ_PROFILE_SCOPE("Clear Render Data Cache");

  for (auto pRenderData : s_DeletedRenderData)
  {
    ezRenderData* ptr = const_cast<ezRenderData*>(pRenderData);
    EZ_DELETE(s_pCacheAllocator, ptr);
  }

  s_DeletedRenderData.Clear();
}

void ezRenderWorld::UpdateRenderDataCache()
{
  EZ_PROFILE_SCOPE("Update Render Data Cache");

  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    ezUInt32 uiNumNewEntries = ezMath::Min<ezInt32>(pView->m_pRenderDataCache->m_NewEntriesCount, MaxNumNewCacheEntries);
    pView->m_pRenderDataCache->m_NewEntriesCount = 0;

    auto& perObjectCaches = pView->m_pRenderDataCache->m_PerObjectCaches;

    for (ezUInt32 uiNewEntryIndex = 0; uiNewEntryIndex < uiNumNewEntries; ++uiNewEntryIndex)
    {
      auto& newEntries = pView->m_pRenderDataCache->m_NewEntriesPerComponent[uiNewEntryIndex];
      EZ_ASSERT_DEV(!newEntries.m_hOwnerObject.IsInvalidated(), "Implementation error");

      // find or create cached render data
      auto& cachedRenderDataPerComponent = s_CachedRenderData[newEntries.m_hOwnerComponent];

      const ezUInt32 uiNumCachedRenderData = cachedRenderDataPerComponent.GetCount();
      if (uiNumCachedRenderData == 0) // Nothing cached yet
      {
        cachedRenderDataPerComponent = CachedRenderDataPerComponent(s_pCacheAllocator);
      }

      ezUInt32 uiCachedRenderDataIndex = 0;
      for (auto& newEntry : newEntries.m_Cache.m_Entries)
      {
        if (newEntry.m_pRenderData != nullptr)
        {
          if (uiCachedRenderDataIndex >= cachedRenderDataPerComponent.GetCount())
          {
            const ezRTTI* pRtti = newEntry.m_pRenderData->GetDynamicRTTI();
            newEntry.m_pRenderData = pRtti->GetAllocator()->Clone<ezRenderData>(newEntry.m_pRenderData, s_pCacheAllocator);

            cachedRenderDataPerComponent.PushBack(newEntry.m_pRenderData);
          }
          else
          {
            // replace with cached render data
            newEntry.m_pRenderData = cachedRenderDataPerComponent[uiCachedRenderDataIndex];
          }

          ++uiCachedRenderDataIndex;
        }
      }

      // add entry for this view
      const ezUInt32 uiCacheIndex = newEntries.m_hOwnerObject.GetInternalID().m_InstanceIndex;
      perObjectCaches.EnsureCount(uiCacheIndex + 1);
      const bool bHasDependencies = !newEntries.m_TextureDependencies.IsEmpty() || !newEntries.m_BufferDependencies.IsEmpty();
      auto& perObjectCache = perObjectCaches[uiCacheIndex];
      perObjectCache.m_bHasDependencies = bHasDependencies;
      if (perObjectCache.m_uiVersion != newEntries.m_Cache.m_uiVersion)
      {
        perObjectCache.m_Entries.Clear();
        perObjectCache.m_uiVersion = newEntries.m_Cache.m_uiVersion;
      }

      for (auto& newEntry : newEntries.m_Cache.m_Entries)
      {
        if (!perObjectCache.m_Entries.Contains(newEntry))
        {
          perObjectCache.m_Entries.PushBack(newEntry);
        }
      }

      // Dependencies are sparse, so they are stored in a separate map keyed by the object's cache index.
      if (bHasDependencies)
      {
        auto& perObjectDependenciesCache = pView->m_pRenderDataCache->m_PerObjectDependenciesCache[uiCacheIndex];
        if (perObjectDependenciesCache.m_uiVersion != newEntries.m_Cache.m_uiVersion)
        {
          perObjectDependenciesCache.m_TextureDependencies.Clear();
          perObjectDependenciesCache.m_BufferDependencies.Clear();
          perObjectDependenciesCache.m_uiVersion = newEntries.m_Cache.m_uiVersion;
        }

        for (const ezTextureDependency& dep : newEntries.m_TextureDependencies)
        {
          perObjectDependenciesCache.m_TextureDependencies.PushBack(dep);
        }

        for (const ezBufferDependency& dep : newEntries.m_BufferDependencies)
        {
          perObjectDependenciesCache.m_BufferDependencies.PushBack(dep);
        }
      }

      // keep entries sorted, otherwise the logic ezExtractor::ExtractRenderData doesn't work
      perObjectCache.m_Entries.Sort();
    }
  }
}

// static
void ezRenderWorld::AddRenderPipelineToRebuild(ezRenderPipeline* pRenderPipeline, const ezViewHandle& hView)
{
  EZ_ASSERT_DEV(pRenderPipeline != nullptr, "Pipeline must not be null");

  EZ_LOCK(s_PipelinesToRebuildMutex);

  for (auto& pipelineToRebuild : s_PipelinesToRebuild)
  {
    if (pipelineToRebuild.m_hView == hView)
    {
      pipelineToRebuild.m_pPipeline = pRenderPipeline;
      return;
    }
  }

  auto& pipelineToRebuild = s_PipelinesToRebuild.ExpandAndGetRef();
  pipelineToRebuild.m_pPipeline = pRenderPipeline;
  pipelineToRebuild.m_hView = hView;
}

// static
void ezRenderWorld::RebuildPipelines()
{
  EZ_PROFILE_SCOPE("RebuildPipelines");

  for (auto& pipelineToRebuild : s_PipelinesToRebuild)
  {
    ezView* pView = nullptr;
    if (s_Views.TryGetValue(pipelineToRebuild.m_hView, pView))
    {
      if (pView->IsValid() == false)
        continue;

      if (pipelineToRebuild.m_pPipeline->Rebuild(*pView) == ezRenderPipeline::PipelineState::RebuildError)
      {
        ezLog::Error("Failed to rebuild pipeline '{}' for view '{}'", pipelineToRebuild.m_pPipeline->m_sName, pView->GetName());
      }
    }
  }

  s_PipelinesToRebuild.Clear();
}

void ezRenderWorld::OnEngineStartup()
{
  s_pCacheAllocator = EZ_DEFAULT_NEW(ezProxyAllocator, "Cached Render Data", ezFoundation::GetDefaultAllocator());

  s_CachedRenderData = ezHashTable<ezComponentHandle, CachedRenderDataPerComponent>(s_pCacheAllocator);
}

void ezRenderWorld::OnEngineShutdown()
{
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  for (auto it : s_CachedRenderData)
  {
    auto& cachedRenderDataPerComponent = it.Value();
    if (cachedRenderDataPerComponent.IsEmpty() == false)
    {
      EZ_REPORT_FAILURE("Leaked cached render data of type '{}'", cachedRenderDataPerComponent[0]->GetDynamicRTTI()->GetTypeName());
    }
  }
#endif

  ClearRenderDataCache();

  EZ_DEFAULT_DELETE(s_pCacheAllocator);

  s_FilteredRenderPipelines[0].Clear();
  s_FilteredRenderPipelines[1].Clear();

  ClearMainViews();

  for (auto it = s_Views.GetIterator(); it.IsValid(); ++it)
  {
    ezView* pView = it.Value();
    EZ_DEFAULT_DELETE(pView);
  }

  s_Views.Clear();
  s_CameraConfigs.Clear();
}

void ezRenderWorld::BeginModifyCameraConfigs()
{
  EZ_ASSERT_DEBUG(!s_bModifyingCameraConfigs, "Recursive call not allowed.");
  s_bModifyingCameraConfigs = true;
}

void ezRenderWorld::EndModifyCameraConfigs()
{
  EZ_ASSERT_DEBUG(s_bModifyingCameraConfigs, "You have to call ezRenderWorld::BeginModifyCameraConfigs first");
  s_bModifyingCameraConfigs = false;
  s_CameraConfigsModifiedEvent.Broadcast(nullptr);
}

void ezRenderWorld::ClearCameraConfigs()
{
  EZ_ASSERT_DEBUG(s_bModifyingCameraConfigs, "You have to call ezRenderWorld::BeginModifyCameraConfigs first");
  s_CameraConfigs.Clear();
}

void ezRenderWorld::SetCameraConfig(const char* szName, const CameraConfig& config)
{
  EZ_ASSERT_DEBUG(s_bModifyingCameraConfigs, "You have to call ezRenderWorld::BeginModifyCameraConfigs first");
  s_CameraConfigs[szName] = config;
}

const ezRenderWorld::CameraConfig* ezRenderWorld::FindCameraConfig(const char* szName)
{
  auto it = s_CameraConfigs.Find(szName);

  if (!it.IsValid())
    return nullptr;

  return &it.Value();
}

EZ_STATICLINK_FILE(RendererCore, RendererCore_RenderWorld_Implementation_RenderWorld);
