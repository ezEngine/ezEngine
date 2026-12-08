#include <CoreTest/CoreTestPCH.h>

#include <Core/Collection/CollectionResource.h>
#include <Core/ResourceManager/ResourceManager.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Threading/Thread.h>
#include <Foundation/Types/ScopeExit.h>
#include <TestFramework/Utilities/TestLogInterface.h>

EZ_CREATE_SIMPLE_TEST_GROUP(CollectionResource);

namespace
{
  ezResourceLoadDesc MakeLoadDesc(ezResourceState state)
  {
    ezResourceLoadDesc ld;
    ld.m_State = state;
    ld.m_uiQualityLevelsDiscardable = 0;
    ld.m_uiQualityLevelsLoadable = 0;
    return ld;
  }

  /// Resource that is loaded on any thread. A null stream (see CollectionTestLoader) makes it a missing resource.
  class CollectionTestResource : public ezResource
  {
    EZ_ADD_DYNAMIC_REFLECTION(CollectionTestResource, ezResource);
    EZ_RESOURCE_DECLARE_COMMON_CODE(CollectionTestResource);

  public:
    CollectionTestResource()
      : ezResource(ezResource::DoUpdate::OnAnyThread, 1)
    {
    }

  protected:
    virtual ezResourceLoadDesc UnloadData(Unload WhatToUnload) override { return MakeLoadDesc(ezResourceState::Unloaded); }
    virtual ezResourceLoadDesc UpdateContent(ezStreamReader* pStream) override { return MakeLoadDesc(pStream ? ezResourceState::Loaded : ezResourceState::LoadedResourceMissing); }
    virtual void UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage) override
    {
      out_NewMemoryUsage.m_uiMemoryCPU = sizeof(*this);
      out_NewMemoryUsage.m_uiMemoryGPU = 0;
    }
  };

  EZ_RESOURCE_IMPLEMENT_COMMON_CODE(CollectionTestResource);
  EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(CollectionTestResource, 1, ezRTTIDefaultAllocator<CollectionTestResource>)
  EZ_END_DYNAMIC_REFLECTED_TYPE;

  /// Resource whose content update runs on the main thread, which also means a reload from another thread unloads it on the main thread later.
  class CollectionTestMainThreadResource : public ezResource
  {
    EZ_ADD_DYNAMIC_REFLECTION(CollectionTestMainThreadResource, ezResource);
    EZ_RESOURCE_DECLARE_COMMON_CODE(CollectionTestMainThreadResource);

  public:
    CollectionTestMainThreadResource()
      : ezResource(ezResource::DoUpdate::OnMainThread, 1)
    {
    }

  protected:
    virtual ezResourceLoadDesc UnloadData(Unload WhatToUnload) override { return MakeLoadDesc(ezResourceState::Unloaded); }
    virtual ezResourceLoadDesc UpdateContent(ezStreamReader* pStream) override { return MakeLoadDesc(pStream ? ezResourceState::Loaded : ezResourceState::LoadedResourceMissing); }
    virtual void UpdateMemoryUsage(MemoryUsage& out_NewMemoryUsage) override
    {
      out_NewMemoryUsage.m_uiMemoryCPU = sizeof(*this);
      out_NewMemoryUsage.m_uiMemoryGPU = 0;
    }
  };

  EZ_RESOURCE_IMPLEMENT_COMMON_CODE(CollectionTestMainThreadResource);
  EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(CollectionTestMainThreadResource, 1, ezRTTIDefaultAllocator<CollectionTestMainThreadResource>)
  EZ_END_DYNAMIC_REFLECTED_TYPE;

  /// Resource IDs starting with "Missing-" get no data stream.
  /// Resource IDs starting with "Gated-" block in OpenDataStream until m_bOpenGate is set.
  class CollectionTestLoader : public ezResourceTypeLoader
  {
  public:
    struct LoadedData
    {
      ezDefaultMemoryStreamStorage m_StreamData;
      ezMemoryStreamReader m_Reader;
    };

    virtual ezResourceLoadData OpenDataStream(const ezResource* pResource) override
    {
      ezResourceLoadData ld;
      ld.m_sResourceDescription = pResource->GetResourceID();

      if (pResource->GetResourceID().StartsWith("Missing-"))
        return ld;

      if (pResource->GetResourceID().StartsWith("Gated-"))
      {
        while (!m_bOpenGate)
        {
          ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(1));
        }
      }

      LoadedData* pData = EZ_DEFAULT_NEW(LoadedData);
      pData->m_Reader.SetStorage(&pData->m_StreamData);

      ld.m_pCustomLoaderData = pData;
      ld.m_pDataStream = &pData->m_Reader;
      return ld;
    }

    virtual void CloseDataStream(const ezResource* pResource, const ezResourceLoadData& loaderData) override
    {
      LoadedData* pData = static_cast<LoadedData*>(loaderData.m_pCustomLoaderData);
      EZ_DEFAULT_DELETE(pData);
    }

    ezAtomicBool m_bOpenGate = true;
  };

  class CollectionTestThread : public ezThread
  {
  public:
    CollectionTestThread()
      : ezThread("Collection Test Thread")
    {
    }

    virtual ezUInt32 Run() override
    {
      m_Func();
      return 0;
    }

    ezDelegate<void()> m_Func;
  };

  constexpr const char* s_szAssetType = "CollectionTestAsset";
  constexpr const char* s_szMainThreadAssetType = "CollectionTestMainThreadAsset";

  ezCollectionEntry MakeEntry(ezStringView sResourceID, ezStringView sAssetType, ezUInt64 uiFileSize = 0)
  {
    ezCollectionEntry e;
    e.m_sResourceID = sResourceID;
    e.m_sAssetTypeName.Assign(sAssetType);
    e.m_uiFileSize = uiFileSize;
    return e;
  }

  ezCollectionResourceHandle CreateCollection(ezStringView sID, ezArrayPtr<const ezCollectionEntry> entries)
  {
    ezCollectionResourceDescriptor desc;
    desc.m_Resources = entries;
    return ezResourceManager::CreateResource<ezCollectionResource>(sID, std::move(desc));
  }

  /// Calls IsLoadingFinished() until it returns true, while running the main thread tasks that some resources need for loading.
  /// Returns false on timeout, which means the collection got stuck.
  bool WaitForCollection(const ezCollectionResource* pCollection, float* out_pProgress = nullptr)
  {
    const ezTime tEnd = ezTime::Now() + ezTime::MakeFromSeconds(10);

    while (ezTime::Now() < tEnd)
    {
      if (pCollection->IsLoadingFinished(out_pProgress))
        return true;

      ezTaskSystem::FinishFrameTasks();
      ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(1));
    }

    return false;
  }

  /// Runs main thread tasks for a while, without triggering any loading.
  void RunFrames(ezUInt32 uiNumFrames)
  {
    for (ezUInt32 i = 0; i < uiNumFrames; ++i)
    {
      ezTaskSystem::FinishFrameTasks();
      ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(2));
    }
  }

  void FreeTestResources()
  {
    for (ezUInt32 i = 0; i < 100; ++i)
    {
      ezTaskSystem::FinishFrameTasks();
      ezResourceManager::FreeAllUnusedResources();

      if (!ezResourceManager::IsAnyLoadingInProgress() &&
          ezResourceManager::GetAllResourcesOfType<CollectionTestResource>()->GetCount() == 0 &&
          ezResourceManager::GetAllResourcesOfType<CollectionTestMainThreadResource>()->GetCount() == 0)
        break;

      ezThreadUtils::Sleep(ezTime::MakeFromMilliseconds(10));
    }

    EZ_TEST_INT(ezResourceManager::GetAllResourcesOfType<CollectionTestResource>()->GetCount(), 0);
    EZ_TEST_INT(ezResourceManager::GetAllResourcesOfType<CollectionTestMainThreadResource>()->GetCount(), 0);
  }
} // namespace

EZ_CREATE_SIMPLE_TEST(CollectionResource, IsLoadingFinished)
{
  CollectionTestLoader loader;
  ezResourceManager::SetResourceTypeLoader<CollectionTestResource>(&loader);
  ezResourceManager::SetResourceTypeLoader<CollectionTestMainThreadResource>(&loader);
  EZ_SCOPE_EXIT(ezResourceManager::SetResourceTypeLoader<CollectionTestResource>(nullptr); ezResourceManager::SetResourceTypeLoader<CollectionTestMainThreadResource>(nullptr));

  ezResourceManager::RegisterResourceForAssetType(s_szAssetType, ezGetStaticRTTI<CollectionTestResource>());
  ezResourceManager::RegisterResourceForAssetType(s_szMainThreadAssetType, ezGetStaticRTTI<CollectionTestMainThreadResource>());

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Empty Collection")
  {
    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-Empty", {});
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    float fProgress = 0.0f;
    EZ_TEST_BOOL(pCollection->IsLoadingFinished(&fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);

    EZ_TEST_BOOL(!pCollection->PreloadResources());

    fProgress = 0.0f;
    EZ_TEST_BOOL(pCollection->IsLoadingFinished(&fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);
  }

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Nothing Preloaded")
  {
    const ezCollectionEntry entries[] = {MakeEntry("NothingPreloaded-0", s_szAssetType)};
    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-NothingPreloaded", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    // nothing was queued, so there is nothing to wait for, but also no progress
    float fProgress = 1.0f;
    EZ_TEST_BOOL(pCollection->IsLoadingFinished(&fProgress));
    EZ_TEST_FLOAT(fProgress, 0.0f, 0.0f);
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Load All")
  {
    ezHybridArray<ezCollectionEntry, 16> entries;
    for (ezUInt32 i = 0; i < 16; ++i)
    {
      ezStringBuilder sID;
      sID.SetFormat("LoadAll-{}", i);
      entries.PushBack(MakeEntry(sID, (i % 2) == 0 ? s_szAssetType : s_szMainThreadAssetType, i * 100));
    }

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-LoadAll", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue
    EZ_TEST_INT(pCollection->GetPreloadedResources().GetCount(), entries.GetCount());

    float fProgress = 0.0f;
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);

    for (const ezTypelessResourceHandle& hResource : pCollection->GetPreloadedResources())
    {
      EZ_TEST_BOOL(ezResourceManager::GetLoadingState(hResource) == ezResourceState::Loaded);
    }
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Unknown Asset Type")
  {
    // entries without a known resource type are skipped, they must not block completion
    const ezCollectionEntry entries[] = {
      MakeEntry("UnknownType-0", "CollectionTestUnregisteredAsset", 1000),
      MakeEntry("UnknownType-1", s_szAssetType, 10),
    };

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-UnknownType", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue
    EZ_TEST_BOOL(!pCollection->GetPreloadedResources()[0].IsValid());

    float fProgress = 0.0f;
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Missing Resource")
  {
    const ezCollectionEntry entries[] = {
      MakeEntry("Missing-0", s_szAssetType),
      MakeEntry("Missing-1", s_szMainThreadAssetType),
      MakeEntry("Present-0", s_szAssetType),
    };

    // loaded on worker threads, so the messages have to be caught globally
    ezTestLogInterface log;
    log.ExpectMessage("Missing Resource of Type", ezLogMsgType::SeriousWarningMsg, 2);
    ezTestLogSystemScope logSystemScope(&log, true);

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-Missing", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue

    float fProgress = 0.0f;
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);

    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(pCollection->GetPreloadedResources()[0]) == ezResourceState::LoadedResourceMissing);
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(pCollection->GetPreloadedResources()[1]) == ezResourceState::LoadedResourceMissing);
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(pCollection->GetPreloadedResources()[2]) == ezResourceState::Loaded);
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Partial Preload")
  {
    const ezCollectionEntry entries[] = {
      MakeEntry("Partial-0", s_szAssetType),
      MakeEntry("Partial-1", s_szAssetType),
      MakeEntry("Partial-2", s_szAssetType),
      MakeEntry("Partial-3", s_szAssetType),
    };

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-Partial", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    EZ_TEST_BOOL(pCollection->PreloadResources(2));
    EZ_TEST_INT(pCollection->GetPreloadedResources().GetCount(), 2);

    // finished refers to the queued resources only, the progress is capped by the fraction that was queued
    float fProgress = 0.0f;
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 0.5f, 0.0001f);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue
    EZ_TEST_INT(pCollection->GetPreloadedResources().GetCount(), 4);
    EZ_TEST_BOOL(!pCollection->PreloadResources());

    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Weighted Progress")
  {
    // resources still in flight must count towards the total weight, otherwise the collection reports completion too early
    const ezCollectionEntry entries[] = {
      MakeEntry("Weighted-0", s_szAssetType, 10),
      MakeEntry("Gated-Weighted-1", s_szAssetType, 30),
    };

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-Weighted", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    // load the first resource on its own, the gated one would otherwise block it in the single data load task
    EZ_TEST_BOOL(pCollection->PreloadResources(1));
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer()));

    loader.m_bOpenGate = false;
    EZ_SCOPE_EXIT(loader.m_bOpenGate = true);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue

    float fProgress = 0.0f;
    EZ_TEST_BOOL(!pCollection->IsLoadingFinished(&fProgress));
    EZ_TEST_FLOAT(fProgress, 0.25f, 0.0001f);

    loader.m_bOpenGate = true;

    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);
  }

  FreeTestResources();

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Unloaded After Preload")
  {
    // A reload of a main thread resource from another thread only schedules the unload for the next ezResourceManager::PerFrameUpdate().
    // The resource is still loaded at the time of the reload, so it is not put into the loading queue again.
    // Once it is unloaded, nothing would load it anymore, unless the collection queues it again.
    const ezCollectionEntry entries[] = {
      MakeEntry("Reload-0", s_szMainThreadAssetType),
      MakeEntry("Reload-1", s_szAssetType),
    };

    ezCollectionResourceHandle hCollection = CreateCollection("CollectionTest-Reload", entries);
    ezResourceLock<ezCollectionResource> pCollection(hCollection, ezResourceAcquireMode::BlockTillLoaded);

    EZ_TEST_BOOL(!pCollection->PreloadResources()); // false: nothing left to queue
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer()));

    const ezTypelessResourceHandle hResource = pCollection->GetPreloadedResources()[0];
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(hResource) == ezResourceState::Loaded);

    bool bReloaded = false;
    CollectionTestThread thread;
    thread.m_Func = [&]()
    { bReloaded = ezResourceManager::ReloadResource(ezGetStaticRTTI<CollectionTestMainThreadResource>(), hResource, true); };
    thread.Start();
    thread.Join();

    EZ_TEST_BOOL(bReloaded);

    ezResourceManager::PerFrameUpdate();
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(hResource) == ezResourceState::Unloaded);

    // nothing else loads the resource again
    RunFrames(50);
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(hResource) == ezResourceState::Unloaded);

    float fProgress = 0.0f;
    EZ_TEST_BOOL(WaitForCollection(pCollection.GetPointer(), &fProgress));
    EZ_TEST_FLOAT(fProgress, 1.0f, 0.0f);
    EZ_TEST_BOOL(ezResourceManager::GetLoadingState(hResource) == ezResourceState::Loaded);
  }

  FreeTestResources();
}
