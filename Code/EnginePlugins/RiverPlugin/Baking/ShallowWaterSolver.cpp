#include <RiverPlugin/RiverPluginPCH.h>

#include <Foundation/Time/Stopwatch.h>
#include <RendererCore/RenderContext/BindGroupBuilder.h>
#include <RendererCore/Shader/ShaderPermutationResource.h>
#include <RendererCore/Shader/ShaderResource.h>
#include <RendererCore/ShaderCompiler/ShaderManager.h>
#include <RendererFoundation/CommandEncoder/CommandEncoder.h>
#include <RendererFoundation/Device/Device.h>
#include <RendererFoundation/Resources/ReadbackHelper.h>
#include <RendererFoundation/Shader/BindGroupLayout.h>
#include <RendererFoundation/Shader/Shader.h>
#include <RendererFoundation/State/PipelineCache.h>
#include <RiverPlugin/Baking/ShallowWaterSolver.h>

#include <Shaders/River/Bake/RiverBakeConstants.h>

namespace
{
  // the same as in RiverBake.h
  constexpr float DryDepth = 0.001f; ///< shallower cells do not move

  /// The average takes every 8th step, batches are multiples of that. So the result does not depend on their size.
  constexpr ezUInt32 StepsPerSample = 8;

  struct Pass
  {
    enum Enum
    {
      Control,
      Tiles,
      Step,
      Boundary,
      Average,
      Scale,
      Volume,
      COUNT
    };
  };
  constexpr const char* PassNames[Pass::COUNT] = {"Control", "Tiles", "Step", "Boundary", "Average", "Scale", "Volume"};

  struct Buffer
  {
    enum Enum
    {
      Constants,
      Cells0,
      Cells1,
      TileWet,
      TileList,
      TileDispatch,
      Control,
      Boundary,
      Removed,
      Sums,
      TileDepth,
      COUNT
    };
  };
} // namespace

/// Shaders, buffers and the recording of the passes. Only used on the main thread.
struct ezShallowWaterSolver::Gpu
{
  struct Use
  {
    EZ_DECLARE_POD_TYPE();
    Buffer::Enum m_Buffer;
    ezGALResourceState::Enum m_State;
  };

  struct PassData
  {
    ezShaderPermutationResourceHandle m_hPermutation; ///< keeps the shader
    ezGALComputePipelineHandle m_hPipeline;           ///< belongs to the cache
    ezGALBindGroupLayoutHandle m_hLayout;
    // one for each of the two buffers of cells as input
    ezGALBindGroupHandle m_hBindGroup[2];
    ezHybridArray<Use, 8> m_Uses[2];
  };

  ezGALDevice* m_pDevice = ezGALDevice::GetDefaultDevice();
  PassData m_Passes[Pass::COUNT];
  ezGALBufferHandle m_hBuffers[Buffer::COUNT];
  ezBitflags<ezGALResourceState> m_DefaultStates[Buffer::COUNT];
  ezBitflags<ezGALResourceState> m_States[Buffer::COUNT];
  ezGALReadbackBufferHelper m_Readback[Buffer::COUNT];
  ezGALCommandEncoder* m_pEncoder = nullptr;
  ezHybridArray<ezGALBufferBarrier, 8> m_Barriers;
  ezRiverBakePass m_Constants = {};

  ezUInt32 m_uiTiles = 0;
  ezUInt32 m_uiBoundaryCells = 0;
  ezUInt32 m_uiCurrent = 0;    ///< buffer with the newest cells
  ezUInt32 m_uiLastSteps = 0;  ///< done by the last batch
  double m_fOutflowVolume = 0; ///< that left before the buffers were created

  ~Gpu()
  {
    for (PassData& pass : m_Passes)
    {
      for (ezGALBindGroupHandle& hBindGroup : pass.m_hBindGroup)
      {
        if (!hBindGroup.IsInvalidated())
          m_pDevice->DestroyBindGroup(hBindGroup);
      }
    }
    for (ezGALBufferHandle& hBuffer : m_hBuffers)
    {
      if (!hBuffer.IsInvalidated())
        m_pDevice->DestroyBuffer(hBuffer);
    }
  }

  ezResult LoadShaders()
  {
    if (m_pDevice == nullptr)
    {
      ezLog::Error("River: there is no graphics device to compute the flow with.");
      return EZ_FAILURE;
    }
    for (ezUInt32 i = 0; i < Pass::COUNT; ++i)
    {
      ezStringBuilder sFile;
      sFile.SetFormat("Shaders/River/Bake/RiverBake{0}.ezShader", PassNames[i]);
      const ezShaderResourceHandle hShader = ezResourceManager::LoadResource<ezShaderResource>(sFile);
      PassData& pass = m_Passes[i];
      pass.m_hPermutation = ezShaderManager::PreloadSinglePermutation(hShader, ezHashTable<ezHashedString, ezHashedString>(), false);
      if (pass.m_hPermutation.IsValid())
      {
        ezResourceLock<ezShaderPermutationResource> pPermutation(pass.m_hPermutation, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
        if (pPermutation.GetAcquireResult() == ezResourceAcquireResult::Final && pPermutation->IsShaderValid())
        {
          ezGALComputePipelineCreationDescription desc;
          desc.m_hShader = pPermutation->GetGALShader();
          pass.m_hPipeline = ezGALPipelineCache::GetPipeline(desc);
          pass.m_hLayout = m_pDevice->GetShader(desc.m_hShader)->GetBindGroupLayout(BG_FRAME);
        }
      }
      if (pass.m_hPipeline.IsInvalidated())
      {
        ezLog::Error("River: the shader '{0}' could not be loaded, computing the flow needs the Vulkan renderer.", sFile);
        return EZ_FAILURE;
      }
    }
    return EZ_SUCCESS;
  }

  template <typename T>
  ezResult CreateBuffer(Buffer::Enum buffer, ezArrayPtr<const T> data, ezBitflags<ezGALBufferUsageFlags> flags = ezGALBufferUsageFlags::StructuredBuffer | ezGALBufferUsageFlags::ShaderResource | ezGALBufferUsageFlags::UnorderedAccess)
  {
    ezGALBufferCreationDescription desc;
    desc.m_uiStructSize = sizeof(T);
    desc.m_uiTotalSize = data.GetCount() * sizeof(T);
    desc.m_BufferFlags = flags;
    desc.m_ResourceAccess.m_bImmutable = buffer == Buffer::Constants;
    m_hBuffers[buffer] = m_pDevice->CreateBuffer(desc, data.ToByteArray());
    m_DefaultStates[buffer] = m_States[buffer] = desc.GetDefaultState();
    if (m_hBuffers[buffer].IsInvalidated())
    {
      ezLog::Error("River: could not create a buffer of {0} on the graphics card.", ezArgFileSize(desc.m_uiTotalSize));
      return EZ_FAILURE;
    }
    return EZ_SUCCESS;
  }

  /// The bindings of a shader decide which buffers it gets and in which state they have to be.
  void CreateBindGroup(PassData& inout_pass, ezUInt32 uiInput)
  {
    struct Binding
    {
      const char* m_szName;
      Buffer::Enum m_Buffer;
    };
    const Binding known[] = {
      {"ezRiverBakeConstants", Buffer::Constants},
      {"Cells0", Buffer::Cells0},
      {"Cells1", Buffer::Cells1},
      {"CellsIn", uiInput == 0 ? Buffer::Cells0 : Buffer::Cells1},
      {"CellsOut", uiInput == 0 ? Buffer::Cells1 : Buffer::Cells0},
      {"TileWet", Buffer::TileWet},
      {"TileList", Buffer::TileList},
      {"TileListOut", Buffer::TileList},
      {"TileDispatch", Buffer::TileDispatch},
      {"Control", Buffer::Control},
      {"ControlIn", Buffer::Control},
      {"Boundary", Buffer::Boundary},
      {"Removed", Buffer::Removed},
      {"Sums", Buffer::Sums},
      {"TileDepth", Buffer::TileDepth},
    };

    ezBindGroupBuilder builder;
    builder.ResetBoundResources(m_pDevice);
    for (const ezShaderResourceBinding& binding : m_pDevice->GetBindGroupLayout(inout_pass.m_hLayout)->GetDescription().m_ResourceBindings)
    {
      for (const Binding& b : known)
      {
        if (binding.m_sName != ezTempHashedString(b.m_szName))
          continue;
        builder.BindBuffer(binding.m_sName, m_hBuffers[b.m_Buffer]);
        if (b.m_Buffer != Buffer::Constants)
        {
          const bool bWrite = binding.m_ResourceType == ezGALShaderResourceType::StructuredBufferRW || binding.m_ResourceType == ezGALShaderResourceType::ByteAddressBufferRW;
          inout_pass.m_Uses[uiInput].PushBack({b.m_Buffer, bWrite ? ezGALResourceState::UnorderedAccess : ezGALResourceState::ShaderResource});
        }
      }
    }
    ezGALBindGroupCreationDescription desc;
    ezBitflags<ezGALBindGroupItemFlags> metaFlags;
    builder.CreateBindGroup(inout_pass.m_hLayout, desc, metaFlags);
    inout_pass.m_hBindGroup[uiInput] = m_pDevice->CreateBindGroup(desc);
  }

  void Transition(Buffer::Enum buffer, ezBitflags<ezGALResourceState> state)
  {
    // what one pass writes is read or written by the next one, even if the state stays the same
    if (m_States[buffer] == state && !state.IsSet(ezGALResourceState::UnorderedAccess))
      return;
    m_Barriers.PushBack({m_hBuffers[buffer], m_States[buffer], state});
    m_States[buffer] = state;
  }

  void FlushTransitions()
  {
    if (!m_Barriers.IsEmpty())
      m_pEncoder->BufferBarrier(m_Barriers);
    m_Barriers.Clear();
  }

  /// uiInput: which buffer is CellsIn, the other one is CellsOut. Without a number of groups: one per listed tile.
  void Dispatch(Pass::Enum type, ezUInt32 uiInput, ezUInt32 uiGroups = 0)
  {
    PassData& pass = m_Passes[type];
    if (pass.m_hBindGroup[uiInput].IsInvalidated())
      CreateBindGroup(pass, uiInput);
    for (const Use& use : pass.m_Uses[uiInput])
      Transition(use.m_Buffer, use.m_State);
    if (uiGroups == 0)
      Transition(Buffer::TileDispatch, ezGALResourceState::DrawIndirect);
    FlushTransitions();

    m_pEncoder->BeginCompute(PassNames[type]);
    m_pEncoder->SetComputePipeline(pass.m_hPipeline);
    m_pEncoder->SetBindGroup(BG_FRAME, pass.m_hBindGroup[uiInput]);
    m_pEncoder->SetPushConstants(ezMakeArrayPtr(&m_Constants, 1).ToByteArray());
    if (uiGroups == 0)
      m_pEncoder->DispatchIndirect(m_hBuffers[Buffer::TileDispatch], 0).IgnoreResult();
    else
      m_pEncoder->Dispatch(uiGroups, 1, 1).IgnoreResult();
    m_pEncoder->EndCompute();
  }

  void Begin()
  {
    m_pDevice->BeginFrame();
    m_pEncoder = m_pDevice->BeginCommands("River");
  }

  void Readback(Buffer::Enum buffer)
  {
    Transition(buffer, ezGALResourceState::CopySource);
    FlushTransitions();
    m_Readback[buffer].ReadbackBuffer(*m_pEncoder, m_hBuffers[buffer]);
  }

  void End()
  {
    // the engine expects every resource in its default state between frames
    for (ezUInt32 i = 0; i < Buffer::COUNT; ++i)
    {
      if (m_States[i] != m_DefaultStates[i])
        Transition(static_cast<Buffer::Enum>(i), m_DefaultStates[i]);
    }
    FlushTransitions();
    m_pDevice->EndCommands(m_pEncoder);
    m_pEncoder = nullptr;
    m_pDevice->EndFrame();
  }

  /// Waits for the graphics card.
  template <typename T, typename Func>
  ezResult Read(Buffer::Enum buffer, Func&& func)
  {
    const ezTime tDeadline = ezTime::Now() + ezTime::MakeFromSeconds(20);
    while (true)
    {
      const ezEnum<ezGALAsyncResult> result = m_Readback[buffer].GetReadbackResult(ezTime::MakeFromMilliseconds(100));
      if (result == ezGALAsyncResult::Ready)
        break;
      if (result == ezGALAsyncResult::Expired || ezTime::Now() > tDeadline)
      {
        ezLog::Error("River: the graphics card did not return a result.");
        return EZ_FAILURE;
      }
    }
    ezArrayPtr<const ezUInt8> memory;
    ezReadbackBufferLock lock = m_Readback[buffer].LockBuffer(memory);
    if (!lock)
    {
      ezLog::Error("River: could not read a result of the graphics card.");
      return EZ_FAILURE;
    }
    func(ezArrayPtr<const T>(reinterpret_cast<const T*>(memory.GetPtr()), memory.GetCount() / sizeof(T)));
    return EZ_SUCCESS;
  }

  ezResult ReadVolume(float fCellArea, double& out_fVolume)
  {
    return Read<float>(Buffer::TileDepth, [&](ezArrayPtr<const float> tiles)
      {
        double fSum = 0;
        for (float f : tiles)
          fSum += f;
        out_fVolume = fSum * fCellArea; //
      });
  }
};

ezShallowWaterSolver::ezShallowWaterSolver() = default;

ezShallowWaterSolver::~ezShallowWaterSolver()
{
  if (m_pGpu != nullptr)
  {
    RunOnMainThread([this]()
      {
        m_pGpu = nullptr;
        return EZ_SUCCESS; //
      })
      .IgnoreResult();
  }
}

ezUInt32 ezShallowWaterSolver::Index(ezUInt32 x, ezUInt32 y) const
{
  return (y + RIVER_BORDER) * m_uiStride + x + RIVER_BORDER;
}

ezResult ezShallowWaterSolver::RunOnMainThread(ezDelegate<ezResult()> func) const
{
  if (!m_Settings.m_RunOnMainThread.IsValid())
    return func();

  ezResult result = EZ_FAILURE;
  EZ_SUCCEED_OR_RETURN(m_Settings.m_RunOnMainThread([&]()
    { result = func(); }));
  return result;
}

void ezShallowWaterSolver::Init(const ezRiverBed& bed, const ezRiverFlowSettings& settings)
{
  m_Settings = settings;
  m_uiWidth = bed.m_uiWidth;
  m_uiHeight = bed.m_uiHeight;
  m_fDx = bed.m_fCellSize;
  m_uiTilesX = (m_uiWidth + RIVER_TILE_SIZE - 1) / RIVER_TILE_SIZE;
  m_uiTilesY = (m_uiHeight + RIVER_TILE_SIZE - 1) / RIVER_TILE_SIZE;
  m_uiStride = m_uiTilesX * RIVER_TILE_SIZE + 2 * RIVER_BORDER;
  m_fTime = m_fOutflowVolume = m_fVolume = m_fInflow = 0;
  m_uiCellUpdates = 0;
  m_bCellsOutdated = false;
  m_bCellsChanged = true;
  m_bAverage = false;
  m_fMaxSpeed = 3.0f;
  for (const ezRiverInflow& inflow : settings.m_Inflows)
    m_fMaxSpeed = ezMath::Max(m_fMaxSpeed, ezMath::Abs(inflow.m_fSpeed) + 3.0f);

  // heights relative to the lowest point, to keep the precision of floats
  m_fZOffset = ezRiverBed::WallHeight;
  for (float z : bed.m_Height)
    m_fZOffset = ezMath::Min(m_fZOffset, z);
  if (m_fZOffset >= ezRiverBed::WallHeight)
    m_fZOffset = 0;

  m_Cells.Clear();
  m_Cells.SetCount(m_uiStride * (m_uiTilesY * RIVER_TILE_SIZE + 2 * RIVER_BORDER), ezVec4(0, 0, 0, ezRiverBed::WallHeight));
  for (ezUInt32 y = 0; y < m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < m_uiWidth; ++x)
    {
      const float z = bed.At(x, y);
      if (z < ezRiverBed::WallHeight * 0.5f)
        m_Cells[Index(x, y)].w = z - m_fZOffset;
    }
  }
}

void ezShallowWaterSolver::SetCell(ezUInt32 x, ezUInt32 y, float fDepth, const ezVec2& vVelocity)
{
  EZ_ASSERT_DEV(!m_bCellsOutdated, "Call Fetch() first");
  if (IsWall(x, y))
    return;
  ezVec4& cell = m_Cells[Index(x, y)];
  cell = ezVec4(fDepth, fDepth * vVelocity.x, fDepth * vVelocity.y, cell.w);
  m_bCellsChanged = true;
  m_fMaxSpeed = ezMath::Max(m_fMaxSpeed, ezMath::Sqrt(ezRiverBaking::Gravity * fDepth) + ezMath::Max(ezMath::Abs(vVelocity.x), ezMath::Abs(vVelocity.y)));
}

ezVec2 ezShallowWaterSolver::GetVelocity(ezUInt32 x, ezUInt32 y) const
{
  const float h = GetDepth(x, y);
  return h > DryDepth ? GetDischargePerWidth(x, y) / ezMath::Max(h, 0.01f) : ezVec2::MakeZero();
}

void ezShallowWaterSolver::InitFromCoarse(const ezShallowWaterSolver& coarse)
{
  const ezUInt32 uiFactor = static_cast<ezUInt32>(ezMath::RoundToInt(coarse.m_fDx / m_fDx));
  for (ezUInt32 y = 0; y < m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < m_uiWidth; ++x)
    {
      const ezUInt32 cx = ezMath::Min(x / uiFactor, coarse.m_uiWidth - 1);
      const ezUInt32 cy = ezMath::Min(y / uiFactor, coarse.m_uiHeight - 1);
      const float hc = coarse.GetDepth(cx, cy);
      if (hc <= DryDepth || IsWall(x, y))
        continue;
      // the level carries over, not the depth
      const float h = coarse.GetBed(cx, cy) + hc - GetBed(x, y);
      if (h > 0)
        SetCell(x, y, h, coarse.GetVelocity(cx, cy));
    }
  }
}

double ezShallowWaterSolver::GetVolume() const
{
  if (m_bCellsOutdated)
    return m_fVolume;

  double fSum = 0;
  for (ezUInt32 y = 0; y < m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < m_uiWidth; ++x)
      fSum += GetDepth(x, y);
  }
  return fSum * m_fDx * m_fDx;
}

ezResult ezShallowWaterSolver::Upload()
{
  if (!m_bCellsChanged)
    return EZ_SUCCESS;

  m_pGpu = EZ_DEFAULT_NEW(Gpu);
  EZ_SUCCEED_OR_RETURN(m_pGpu->LoadShaders());
  m_pGpu->m_uiTiles = m_uiTilesX * m_uiTilesY;
  m_pGpu->m_fOutflowVolume = m_fOutflowVolume;

  ezRiverBakeConstants constants = {};
  constants.TileGrid = ezVec2U32(m_uiTilesX, m_uiTilesY);
  constants.Stride = m_uiStride;
  constants.CellSize = m_fDx;
  constants.Cfl = m_Settings.m_fCfl;
  constants.SlowestWave = 2.0f;
  for (const ezRiverInflow& inflow : m_Settings.m_Inflows)
    constants.SlowestWave = ezMath::Max(constants.SlowestWave, ezMath::Abs(inflow.m_fSpeed) + 2.0f);
  constants.Friction = ezRiverBaking::Gravity * m_Settings.m_fManning * m_Settings.m_fManning;
  constants.Viscosity = m_Settings.m_fViscosity;
  constants.MixingLengthSq = ezMath::Square(m_Settings.m_fSmagorinsky * m_fDx);

  ezDynamicArray<ezUInt32> tileWet, noTiles;
  tileWet.SetCount(m_pGpu->m_uiTiles);
  noTiles.SetCount(m_pGpu->m_uiTiles);
  for (ezUInt32 y = 0; y < m_uiHeight; ++y)
  {
    for (ezUInt32 x = 0; x < m_uiWidth; ++x)
    {
      if (GetDepth(x, y) > 0)
        tileWet[y / RIVER_TILE_SIZE * m_uiTilesX + x / RIVER_TILE_SIZE] = 2;
    }
  }

  // cells of the inflows and outflows, each one once
  ezDynamicArray<ezRiverBakeBoundary> boundary;
  ezHashTable<ezUInt32, ezUInt32> boundaryOfCell;
  auto addCells = [&](const ezRiverRect& rect, float fHighest, auto&& func)
  {
    for (ezUInt32 y = 0; y < m_uiHeight; ++y)
    {
      for (ezUInt32 x = 0; x < m_uiWidth; ++x)
      {
        const ezUInt32 uiCell = Index(x, y);
        if (!rect.Contains(ezVec2((x + 0.5f) * m_fDx, (y + 0.5f) * m_fDx)) || IsWall(x, y) || m_Cells[uiCell].w > fHighest)
          continue;
        ezUInt32 uiIndex = boundary.GetCount();
        if (!boundaryOfCell.TryGetValue(uiCell, uiIndex))
        {
          boundaryOfCell[uiCell] = uiIndex;
          ezRiverBakeBoundary& b = boundary.ExpandAndGetRef();
          b.Cell = uiCell;
          b.Tile = y / RIVER_TILE_SIZE * m_uiTilesX + x / RIVER_TILE_SIZE;
          b.Outflow = RIVER_OUTFLOW_NONE;
          b.OutflowValue = 0;
          b.Inflow.SetZero();
          b.Unused = 0;
        }
        func(boundary[uiIndex]);
      }
    }
  };
  m_fInflow = 0;
  for (const ezRiverInflow& inflow : m_Settings.m_Inflows)
  {
    // the low part of the rectangle, not the banks
    float fLowest = ezRiverBed::WallHeight;
    ezUInt32 uiCount = 0;
    addCells(inflow.m_Rect, ezRiverBed::WallHeight, [&](ezRiverBakeBoundary& b)
      { fLowest = ezMath::Min(fLowest, m_Cells[b.Cell].w); });
    addCells(inflow.m_Rect, fLowest + 1.5f, [&](ezRiverBakeBoundary& b)
      { ++uiCount; });
    if (uiCount == 0)
      continue;
    const float fRate = inflow.m_fDischarge / (uiCount * m_fDx * m_fDx);
    const ezVec2 vVelocity = inflow.m_Rect.m_vAxis * inflow.m_fSpeed;
    addCells(inflow.m_Rect, fLowest + 1.5f, [&](ezRiverBakeBoundary& b)
      { b.Inflow += ezVec3(1, vVelocity.x, vVelocity.y) * fRate; });
    m_fInflow += inflow.m_fDischarge;
  }
  for (const ezRiverOutflow& outflow : m_Settings.m_Outflows)
  {
    addCells(outflow.m_Rect, ezRiverBed::WallHeight, [&](ezRiverBakeBoundary& b)
      {
        b.Outflow = outflow.m_bFree ? RIVER_OUTFLOW_FREE : RIVER_OUTFLOW_LEVEL;
        b.OutflowValue = outflow.m_bFree ? 1.0f / ezMath::Max(2.0f * outflow.m_Rect.m_vHalfSize.x, m_fDx) : ezMath::Max(0.0f, outflow.m_fLevel - m_fZOffset - m_Cells[b.Cell].w); //
      });
  }
  m_pGpu->m_uiBoundaryCells = boundary.GetCount();
  if (boundary.IsEmpty())
    boundary.SetCount(1); // there is no empty buffer
  ezDynamicArray<ezVec2> removed;
  removed.SetCount(boundary.GetCount(), ezVec2::MakeZero());

  ezRiverBakeControl control = {};
  control.FastestWave = *reinterpret_cast<const ezUInt32*>(&m_fMaxSpeed);
  const ezUInt32 noDispatch[4] = {0, 1, 1, 0};

  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer(Buffer::Constants, ezMakeArrayPtr<const ezRiverBakeConstants>(&constants, 1), ezGALBufferUsageFlags::ConstantBuffer));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezVec4>(Buffer::Cells0, m_Cells));
  // Both buffers are the same: tiles without water around them are not written.
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezVec4>(Buffer::Cells1, m_Cells));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezUInt32>(Buffer::TileWet, tileWet));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezUInt32>(Buffer::TileList, noTiles));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer(Buffer::TileDispatch, ezMakeArrayPtr(noDispatch), ezGALBufferUsageFlags::ByteAddressBuffer | ezGALBufferUsageFlags::ShaderResource | ezGALBufferUsageFlags::UnorderedAccess | ezGALBufferUsageFlags::DrawIndirect));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer(Buffer::Control, ezMakeArrayPtr<const ezRiverBakeControl>(&control, 1)));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezRiverBakeBoundary>(Buffer::Boundary, boundary));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezVec2>(Buffer::Removed, removed));
  EZ_SUCCEED_OR_RETURN(m_pGpu->CreateBuffer<ezUInt32>(Buffer::TileDepth, noTiles));
  m_bCellsChanged = false;
  return EZ_SUCCESS;
}

ezResult ezShallowWaterSolver::Run(double fSeconds, ezDelegate<bool(double)> onBatch)
{
  const double fStart = m_fTime;
  double fDone = 0;
  ezRiverBakeControl control = {};

  auto batch = [&]() -> ezResult
  {
    EZ_SUCCEED_OR_RETURN(Upload());
    Gpu& gpu = *m_pGpu;
    if (m_bAverage && gpu.m_hBuffers[Buffer::Sums].IsInvalidated())
    {
      ezDynamicArray<ezRiverBakeSum> sums;
      sums.SetCount(m_Cells.GetCount());
      EZ_SUCCEED_OR_RETURN(gpu.CreateBuffer<ezRiverBakeSum>(Buffer::Sums, sums));
    }

    ezStopwatch sw;
    const ezUInt32 uiFirstInput = gpu.m_uiCurrent;
    gpu.m_Constants = {};
    gpu.m_Constants.FirstInput = uiFirstInput;
    gpu.m_Constants.FirstStep = 1;
    gpu.m_Constants.RunTime = fDone == 0 ? static_cast<float>(fSeconds) : 0.0f;
    gpu.Begin();
    for (ezUInt32 i = 0; i < m_uiBatchSteps; ++i)
    {
      const ezUInt32 uiInput = (uiFirstInput + i) & 1;
      gpu.Dispatch(Pass::Control, uiInput, 1);
      gpu.Dispatch(Pass::Tiles, uiInput, (gpu.m_uiTiles + 63) / 64);
      gpu.Dispatch(Pass::Step, uiInput);
      if (gpu.m_uiBoundaryCells > 0)
        gpu.Dispatch(Pass::Boundary, uiInput, (gpu.m_uiBoundaryCells + 63) / 64);
      if (m_bAverage && (i + 1) % StepsPerSample == 0)
        gpu.Dispatch(Pass::Average, 1 - uiInput);
      gpu.m_Constants.RunTime = 0;
      gpu.m_Constants.FirstStep = 0;
    }
    gpu.Dispatch(Pass::Volume, 0, (gpu.m_uiTiles + 63) / 64);
    gpu.Readback(Buffer::Control);
    gpu.Readback(Buffer::Removed);
    gpu.Readback(Buffer::TileDepth);
    gpu.End();

    EZ_SUCCEED_OR_RETURN(gpu.Read<ezRiverBakeControl>(Buffer::Control, [&](ezArrayPtr<const ezRiverBakeControl> data)
      { control = data[0]; }));
    gpu.m_uiLastSteps = control.Steps;
    gpu.m_uiCurrent = (uiFirstInput + control.Steps) & 1;
    EZ_SUCCEED_OR_RETURN(gpu.Read<ezVec2>(Buffer::Removed, [&](ezArrayPtr<const ezVec2> removed)
      {
        double fSum = 0;
        for (const ezVec2& v : removed)
          fSum += static_cast<double>(v.x) - v.y;
        m_fOutflowVolume = gpu.m_fOutflowVolume + fSum * m_fDx * m_fDx; //
      }));
    EZ_SUCCEED_OR_RETURN(gpu.ReadVolume(m_fDx * m_fDx, m_fVolume));
    m_bCellsOutdated = true;

    // Batches of about 25 ms: the editor keeps drawing in between. Do not record many more steps than are left.
    double fSteps = m_uiBatchSteps;
    if (control.Steps == m_uiBatchSteps)
      fSteps *= ezMath::Clamp(0.025 / sw.GetRunningTotal().GetSeconds(), 0.25, 2.0);
    if (control.TimeStep > 0)
      fSteps = ezMath::Min(fSteps, 1.2 * control.TimeLeft / control.TimeStep + 1);
    m_uiBatchSteps = ezMath::Clamp<ezUInt32>(ezMemoryUtils::AlignSize(static_cast<ezUInt32>(fSteps), StepsPerSample), StepsPerSample, 1024);
    return EZ_SUCCESS;
  };

  do
  {
    EZ_SUCCEED_OR_RETURN(RunOnMainThread(batch));
    if (control.Steps == 0 || !ezMath::IsFinite(control.Elapsed) || !ezMath::IsFinite(m_fVolume))
    {
      ezLog::Error("River: the flow could not be computed.");
      return EZ_FAILURE;
    }
    fDone += control.Elapsed;
    m_fTime = fStart + fDone;
    m_uiSamples += control.Samples;
    m_uiCellUpdates += static_cast<ezUInt64>(control.TileUpdates) * RIVER_TILE_SIZE * RIVER_TILE_SIZE;
    if (onBatch.IsValid() && !onBatch(fDone))
      return EZ_FAILURE;
  } while (control.TimeLeft > 0);

  m_fTime = fStart + fSeconds; // without the rounding errors of many short steps
  return EZ_SUCCESS;
}

ezResult ezShallowWaterSolver::ScaleDepth(float fFactor, float fKeepBelow)
{
  return RunOnMainThread([&]() -> ezResult
    {
      EZ_SUCCEED_OR_RETURN(Upload());
      Gpu& gpu = *m_pGpu;
      gpu.m_Constants = {};
      gpu.m_Constants.Factor = fFactor;
      gpu.m_Constants.KeepBelow = fKeepBelow - m_fZOffset;
      gpu.Begin();
      gpu.Dispatch(Pass::Scale, 1 - gpu.m_uiCurrent, gpu.m_uiTiles);
      gpu.m_Constants.FirstInput = (gpu.m_uiCurrent + gpu.m_uiLastSteps) & 1;
      gpu.Dispatch(Pass::Volume, 0, (gpu.m_uiTiles + 63) / 64);
      gpu.Readback(Buffer::TileDepth);
      gpu.End();
      m_bCellsOutdated = true;
      return gpu.ReadVolume(m_fDx * m_fDx, m_fVolume); //
    });
}

void ezShallowWaterSolver::StartAverage()
{
  m_bAverage = true;
  m_uiSamples = 0;
}

ezResult ezShallowWaterSolver::GetAverage(ezDynamicArray<ezRiverBakeSum>& out_sums, ezUInt32& out_uiSamples)
{
  out_uiSamples = m_uiSamples;
  out_sums.SetCount(m_uiWidth * m_uiHeight);
  return RunOnMainThread([&]() -> ezResult
    {
      if (m_pGpu == nullptr || m_pGpu->m_hBuffers[Buffer::Sums].IsInvalidated())
        return EZ_FAILURE;
      m_pGpu->Begin();
      m_pGpu->Readback(Buffer::Sums);
      m_pGpu->End();
      return m_pGpu->Read<ezRiverBakeSum>(Buffer::Sums, [&](ezArrayPtr<const ezRiverBakeSum> sums)
        {
          for (ezUInt32 y = 0; y < m_uiHeight; ++y)
          {
            for (ezUInt32 x = 0; x < m_uiWidth; ++x)
            {
              ezRiverBakeSum& s = out_sums[y * m_uiWidth + x];
              s = sums[Index(x, y)];
              s.Level += s.Wet * m_fZOffset;
            }
          } //
        }); //
    });
}

ezResult ezShallowWaterSolver::Fetch()
{
  if (!m_bCellsOutdated)
    return EZ_SUCCESS;
  return RunOnMainThread([&]() -> ezResult
    {
      const Buffer::Enum cells = m_pGpu->m_uiCurrent == 0 ? Buffer::Cells0 : Buffer::Cells1;
      m_pGpu->Begin();
      m_pGpu->Readback(cells);
      m_pGpu->End();
      EZ_SUCCEED_OR_RETURN(m_pGpu->Read<ezVec4>(cells, [&](ezArrayPtr<const ezVec4> data)
        { m_Cells = data; }));
      m_bCellsOutdated = false;
      return EZ_SUCCESS; //
    });
}
