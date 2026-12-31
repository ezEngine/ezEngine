#include <EnginePluginRiver/EnginePluginRiverPCH.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <EditorEngineProcessFramework/EngineProcess/EngineProcessDocumentContext.h>
#include <EnginePluginRiver/LongOps/BakeRiverWorker.h>
#include <Foundation/IO/FileSystem/DeferredFileWriter.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/Threading/ThreadSignal.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Utilities/GraphicsUtils.h>
#include <Foundation/Utilities/Progress.h>
#include <RendererCore/Meshes/CpuMeshResource.h>
#include <RendererCore/Utils/WorldGeoExtractionUtil.h>
#include <RiverPlugin/Baking/RiverMeshBuilder.h>
#include <RiverPlugin/Components/RiverComponent.h>
#include <RiverPlugin/Components/RiverMarkerComponents.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezLongOpWorker_BakeRiver, 1, ezRTTIDefaultAllocator<ezLongOpWorker_BakeRiver>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  enum class BedPart
  {
    None,   ///< not part of the river bed
    Ground, ///< carries everything else, taken as it is drawn
    Solid,  ///< stands on the ground, taken as it collides
  };

  /// Tags also count for the children of an object.
  BedPart GetBedPart(const ezGameObject* pObject, const ezRiverComponent& river)
  {
    // what moves is somewhere else in the game, children of dynamic objects are dynamic too
    if (pObject->IsDynamic())
      return BedPart::None;

    BedPart part = BedPart::Solid;
    for (; pObject != nullptr; pObject = pObject->GetParent())
    {
      if (pObject == river.GetOwner() || pObject->GetTags().IsAnySet(river.m_ExcludeTags))
        return BedPart::None;
      if (pObject->GetTags().IsAnySet(river.m_GroundTags))
        part = BedPart::Ground;
    }
    return part;
  }

  /// World space triangles of one mesh, x and y relative to vOrigin.
  bool GetTriangles(const ezWorldGeoExtractionUtil::MeshObject& object, const ezVec2& vOrigin, ezDynamicArray<ezVec3>& out_positions, ezDynamicArray<ezUInt32>& out_indices)
  {
    ezResourceLock<ezCpuMeshResource> pMesh(object.m_hMeshResource, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
    if (pMesh.GetAcquireResult() != ezResourceAcquireResult::Final)
      return false;
    const auto& buffer = pMesh->GetDescriptor().MeshBufferDesc();
    const ezArrayPtr<const ezVec3> positions = buffer.GetPositionData();
    if (positions.IsEmpty())
      return false;

    const ezMat4 transform = object.m_GlobalTransform.GetAsMat4();
    const bool bFlip = ezGraphicsUtils::IsTriangleFlipRequired(transform.GetRotationalPart());
    out_positions.SetCountUninitialized(positions.GetCount());
    for (ezUInt32 i = 0; i < positions.GetCount(); ++i)
    {
      out_positions[i] = transform.TransformPosition(positions[i]) - vOrigin.GetAsVec3(0);
    }

    const ezUInt32 uiCount = buffer.HasIndexBuffer() ? buffer.GetPrimitiveCount() * 3 : positions.GetCount() / 3 * 3;
    out_indices.SetCountUninitialized(uiCount);
    for (ezUInt32 i = 0; i < uiCount; ++i)
    {
      if (!buffer.HasIndexBuffer())
        out_indices[i] = i;
      else if (buffer.Uses32BitIndices())
        out_indices[i] = reinterpret_cast<const ezUInt32*>(buffer.GetIndexBufferData().GetPtr())[i];
      else
        out_indices[i] = reinterpret_cast<const ezUInt16*>(buffer.GetIndexBufferData().GetPtr())[i];
    }
    if (bFlip)
    {
      for (ezUInt32 i = 0; i + 2 < uiCount; i += 3)
        ezMath::Swap(out_indices[i], out_indices[i + 2]);
    }
    return true;
  }

  /// Runs functions of the bakes on the main thread, where alone the graphics device may be used.
  ///
  /// The engine process only draws frames when the editor asks for them and sleeps otherwise, for instance while the editor is
  /// minimized. The one thing it always does before it goes to sleep is to ask m_HasPendingExternalWork, so that is where the
  /// work is done. It is outside of a frame, as the solver needs it.
  class MainThreadWork
  {
  public:
    /// Main thread: from now on there may be work. Call Stop() when it is over, from any thread.
    static void Start()
    {
      s_iBakes.Increment();
      ezDelegate<bool()>& hook = ezGameApplicationBase::GetGameApplicationBaseInstance()->m_HasPendingExternalWork;
      const ezDelegate<bool()> ours(&MainThreadWork::Execute);
      if (!hook.IsEqualIfComparable(ours))
      {
        s_PreviousHook = hook;
        hook = ours;
      }
    }

    static void Stop() { s_iBakes.Decrement(); }

    /// Worker thread: returns when the main thread has run the function. Fails if the bake was canceled before that.
    static ezResult Run(const ezDelegate<void()>& func, const ezProgress& progress)
    {
      ezSharedPtr<Job> pJob = EZ_DEFAULT_NEW(Job);
      pJob->m_pFunc = &func;
      {
        EZ_LOCK(s_Mutex);
        s_Jobs.PushBack(pJob);
      }
      s_NewJob.RaiseSignal();

      while (pJob->m_Done.WaitForSignal(ezTime::MakeFromMilliseconds(100)) == ezThreadSignal::WaitResult::Timeout)
      {
        if (progress.WasCanceled() || ezApplication::GetApplicationInstance()->ShouldApplicationQuit())
        {
          EZ_LOCK(s_Mutex);
          if (s_Jobs.RemoveAndCopy(pJob))
            return EZ_FAILURE;
          // otherwise it runs right now and still needs the function
        }
      }
      return EZ_SUCCESS;
    }

  private:
    struct Job : public ezRefCounted
    {
      const ezDelegate<void()>* m_pFunc = nullptr;
      ezThreadSignal m_Done;
    };

    static bool Execute()
    {
      // some batches of the solver, then the editor gets its turn
      const ezTime tEnd = ezTime::Now() + ezTime::MakeFromMilliseconds(30);
      while (s_iBakes > 0 && ezTime::Now() < tEnd)
      {
        ezSharedPtr<Job> pJob;
        {
          EZ_LOCK(s_Mutex);
          if (!s_Jobs.IsEmpty())
          {
            pJob = s_Jobs[0];
            s_Jobs.RemoveAtAndCopy(0);
          }
        }
        if (pJob != nullptr)
        {
          (*pJob->m_pFunc)();
          pJob->m_Done.RaiseSignal();
        }
        else if (s_NewJob.WaitForSignal(ezTime::MakeFromMilliseconds(2)) == ezThreadSignal::WaitResult::Timeout)
        {
          break;
        }
      }
      const bool bPrevious = s_PreviousHook.IsValid() && s_PreviousHook();
      return s_iBakes > 0 || bPrevious;
    }

    static ezAtomicInteger32 s_iBakes;
    static ezMutex s_Mutex;
    static ezHybridArray<ezSharedPtr<Job>, 4> s_Jobs;
    static ezThreadSignal s_NewJob;
    static ezDelegate<bool()> s_PreviousHook;
  };

  ezAtomicInteger32 MainThreadWork::s_iBakes;
  ezMutex MainThreadWork::s_Mutex;
  ezHybridArray<ezSharedPtr<MainThreadWork::Job>, 4> MainThreadWork::s_Jobs;
  ezThreadSignal MainThreadWork::s_NewJob;
  ezDelegate<bool()> MainThreadWork::s_PreviousHook;
} // namespace

ezLongOpWorker_BakeRiver::~ezLongOpWorker_BakeRiver()
{
  if (m_bServed)
    MainThreadWork::Stop();
}

ezResult ezLongOpWorker_BakeRiver::CollectBed(const ezWorld& world, const ezRiverComponent& river, ezRiverBedBuilder& ref_builder) const
{
  ezDynamicArray<ezVec3> positions;
  ezDynamicArray<ezUInt32> indices;
  ezUInt32 uiGroundMeshes = 0, uiSolidMeshes = 0;

  // the ground first, then everything that stands on it
  for (const BedPart part : {BedPart::Ground, BedPart::Solid})
  {
    ezUInt32& uiMeshes = part == BedPart::Ground ? uiGroundMeshes : uiSolidMeshes;
    for (auto it = world.GetObjects(); it.IsValid(); ++it)
    {
      const ezGameObject* pObject = it;
      if (GetBedPart(pObject, river) != part)
        continue;

      const bool bRenderMesh = part == BedPart::Ground || pObject->GetTags().IsAnySet(river.m_IncludeTags);
      ezWorldGeoExtractionUtil::MeshObjectList meshes;
      ezMsgExtractGeometry msg;
      msg.m_pMeshObjects = &meshes;
      msg.m_Mode = bRenderMesh ? ezWorldGeoExtractionUtil::ExtractionMode::RenderMesh : ezWorldGeoExtractionUtil::ExtractionMode::CollisionMesh;
      pObject->SendMessage(msg);

      for (const auto& mesh : meshes)
      {
        if (!GetTriangles(mesh, m_vOrigin, positions, indices))
          continue;
        if (part == BedPart::Ground)
          ref_builder.AddGround(positions, indices);
        else
          ref_builder.AddSolid(positions, indices);
        ++uiMeshes;
      }
    }
  }
  ezLog::Info("River bake: {0} ground meshes and {1} other meshes", uiGroundMeshes, uiSolidMeshes);
  if (uiGroundMeshes == 0)
  {
    ezLog::Error("River bake: there is no ground. The terrain or one of its parents needs one of the GroundTags of the river. If it has one, bring the scene to the front first: it is only set up when it is drawn.");
    return EZ_FAILURE;
  }
  return EZ_SUCCESS;
}

ezResult ezLongOpWorker_BakeRiver::InitializeExecution(ezStreamReader& ref_config, const ezUuid& documentGuid)
{
  ezUuid componentGuid;
  ref_config >> componentGuid;

  ezEngineProcessDocumentContext* pContext = ezEngineProcessDocumentContext::GetDocumentContext(documentGuid);
  if (pContext == nullptr)
    return EZ_FAILURE;

  ezWorld* pWorld = pContext->GetWorld();
  EZ_LOCK(pWorld->GetWriteMarker());

  ezRiverComponent* pRiver = nullptr;
  if (!pWorld->TryGetComponent(pContext->m_Context.m_ComponentMap.GetHandle(componentGuid), pRiver))
  {
    ezLog::Error("River bake: the river component is not part of the scene.");
    return EZ_FAILURE;
  }
  pRiver->SetBakeId(componentGuid);

  const ezGameObject* pOwner = pRiver->GetOwner();
  const ezVec3 vExtents = pRiver->m_vExtents;
  const ezVec3 vCenter = pOwner->GetGlobalPosition();
  const float fCell = ezMath::Max(pRiver->m_fCellSize, 0.1f);
  const ezUInt32 uiWidth = static_cast<ezUInt32>(ezMath::CeilToInt(vExtents.x / fCell));
  const ezUInt32 uiHeight = static_cast<ezUInt32>(ezMath::CeilToInt(vExtents.y / fCell));
  if (uiWidth < 8 || uiHeight < 8 || static_cast<ezUInt64>(uiWidth) * uiHeight > 8000000)
  {
    ezLog::Error("River bake: a grid of {0} x {1} cells is not possible, change Extents or CellSize.", uiWidth, uiHeight);
    return EZ_FAILURE;
  }
  m_vOrigin = vCenter.GetAsVec2() - vExtents.GetAsVec2() * 0.5f;

  m_Settings.m_Flow.m_fManning = pRiver->m_fRoughness;
  m_Settings.m_fSettleTime = pRiver->m_fSettleTime;
  m_Settings.m_fAverageTime = pRiver->m_fAverageTime;
  m_fMeshError = pRiver->m_fMeshError;
  // the coarsest grid, which fills the river, has cells of about a metre
  m_Settings.m_uiLevels = 1;
  while (m_Settings.m_uiLevels < 4 && fCell * (1u << m_Settings.m_uiLevels) < 1.5f)
    ++m_Settings.m_uiLevels;

  // inflows, outflows and waterfalls among the children
  float fInflowArea = 0;
  ezDynamicArray<const ezGameObject*> children;
  children.PushBack(pOwner);
  for (ezUInt32 i = 0; i < children.GetCount(); ++i)
  {
    for (auto child = children[i]->GetChildren(); child.IsValid(); ++child)
      children.PushBack(&(*child));
  }
  for (const ezGameObject* pChild : children)
  {
    const ezVec3 vPos = pChild->GetGlobalPosition();
    const ezVec3 vForward = pChild->GetGlobalRotation() * ezVec3(1, 0, 0);
    ezRiverRect rect;
    rect.m_vCenter = vPos.GetAsVec2() - m_vOrigin;
    rect.m_vAxis = vForward.GetAsVec2();
    rect.m_vAxis.NormalizeIfNotZero(ezVec2(1, 0)).IgnoreResult();

    for (const ezComponent* pComponent : pChild->GetComponents())
    {
      if (!pComponent->IsActive())
        continue;
      if (const auto* pInflow = ezDynamicCast<const ezRiverInflowComponent*>(pComponent))
      {
        rect.m_vHalfSize = pInflow->m_vExtents.GetAsVec2() * 0.5f;
        m_Settings.m_Flow.m_Inflows.PushBack({rect, rect.m_vHalfSize.y, pInflow->m_fSpeed}); // width for now
        fInflowArea += rect.m_vHalfSize.y;
      }
      else if (const auto* pOutflow = ezDynamicCast<const ezRiverOutflowComponent*>(pComponent))
      {
        rect.m_vHalfSize = pOutflow->m_vExtents.GetAsVec2() * 0.5f;
        m_Settings.m_Flow.m_Outflows.PushBack({rect, !pOutflow->m_bHoldLevel, vPos.z});
      }
      else if (const auto* pWaterfall = ezDynamicCast<const ezRiverWaterfallComponent*>(pComponent))
      {
        rect.m_vHalfSize = ezVec2(0, pWaterfall->m_fWidth * 0.5f);
        m_Settings.m_Flow.m_Waterfalls.PushBack(rect);
      }
    }
  }
  if (m_Settings.m_Flow.m_Inflows.IsEmpty() || m_Settings.m_Flow.m_Outflows.IsEmpty())
  {
    ezLog::Error("River bake: child objects with a ezRiverInflowComponent and a ezRiverOutflowComponent are needed.");
    return EZ_FAILURE;
  }
  // the discharge is shared by the widths of the inflows
  for (ezRiverInflow& inflow : m_Settings.m_Flow.m_Inflows)
    inflow.m_fDischarge = pRiver->m_fDischarge * inflow.m_fDischarge / fInflowArea;

  ezRiverBedBuilder builder;
  builder.Init(uiWidth, uiHeight, fCell, vCenter.z + vExtents.z * 0.5f);
  EZ_SUCCEED_OR_RETURN(CollectBed(*pWorld, *pRiver, builder));
  builder.Finalize(m_Bed);

  ezStringBuilder sFile, sPath(":project/");
  pRiver->GetFlowFile(sFile);
  sPath.Append(sFile.GetView());
  m_sOutputFile = sPath;

  MainThreadWork::Start();
  m_bServed = true;
  return EZ_SUCCESS;
}

ezResult ezLongOpWorker_BakeRiver::Execute(ezProgress& ref_progress, ezStreamWriter& ref_proxydata)
{
  ezStopwatch sw;
  ezRiverFlow flow;
  m_Settings.m_Flow.m_RunOnMainThread = [&ref_progress](const ezDelegate<void()>& func)
  { return MainThreadWork::Run(func, ref_progress); };
  EZ_SUCCEED_OR_RETURN(ezRiverBaking::ComputeFlow(m_Bed, m_Settings, flow, &ref_progress));

  // the surface is made here, on the processor
  ezRiverData data;
  EZ_SUCCEED_OR_RETURN(ezRiverBaking::BuildMesh(flow, m_Bed, m_Settings.m_Flow, m_vOrigin, m_fMeshError, data, nullptr, &ref_progress));

  ezContiguousMemoryStreamStorage storage;
  ezMemoryStreamWriter writer(&storage);
  EZ_SUCCEED_OR_RETURN(data.Write(writer));

  ezDeferredFileWriter file;
  file.SetOutput(m_sOutputFile);
  if (storage.CopyToStream(file).Failed() || file.Close().Failed())
  {
    ezLog::Error("River bake: cannot write '{0}'.", m_sOutputFile);
    return EZ_FAILURE;
  }

  ezStringBuilder sInfo;
  sInfo.SetFormat("{0} x {1} cells, {2} m^2 of water, {3} m^3/s in, {4} m^3/s out, fastest {5} m/s, {6} triangles, {7} MB, {8} s", flow.m_uiWidth, flow.m_uiHeight,
    ezArgF(flow.m_uiWetCells * flow.m_fCellSize * flow.m_fCellSize, 0), ezArgF(flow.m_fInflow, 2), ezArgF(flow.m_fOutflow, 2), ezArgF(flow.m_fMaxSpeed, 2),
    data.m_Indices.GetCount() / 3, ezArgF(storage.GetStorageSize64() / 1048576.0, 2), ezArgF(sw.GetRunningTotal().GetSeconds(), 1));
  ref_proxydata.WriteBytes(sInfo.GetData(), sInfo.GetElementCount()).IgnoreResult();
  return EZ_SUCCESS;
}
