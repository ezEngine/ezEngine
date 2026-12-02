#pragma once

// EXPERIMENT: timing instrumentation of render data extraction, used with the RenderStressTest sample.
//
// EZ_XSTAT_BEGIN / EZ_XSTAT_END add CPU ticks to thread-local counters, which ezExtractStats::FlushThreadLocal() adds to
// g_Totals. RenderStressTest resets the totals when it starts measuring and prints them in its -measure report.
// The timers cost time themselves (frame times go up by roughly 15-30%), so leave them switched off for real numbers.

#include <Foundation/Threading/AtomicInteger.h>
#include <RendererCore/RendererCoreDLL.h>

#if EZ_ENABLED(EZ_PLATFORM_ARCH_X86)
#  if EZ_ENABLED(EZ_COMPILER_MSVC)
#    include <intrin.h>
#  else
#    include <x86intrin.h>
#  endif
#else
#  include <Foundation/Time/Time.h>
#endif

// Compiled into Dev builds, switched on at runtime with ezExtractStats::g_bEnabled (RenderStressTest: -xstat), so that measuring with and
// without instrumentation needs no rebuild. Shipping builds don't contain it.
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
#  define EZ_XSTAT_ENABLED 1
#else
#  define EZ_XSTAT_ENABLED 0
#endif

namespace ezExtractStats
{
  EZ_ALWAYS_INLINE ezUInt64 ReadTicks()
  {
#if EZ_ENABLED(EZ_PLATFORM_ARCH_X86)
    return __rdtsc();
#else
    return static_cast<ezUInt64>(ezTime::Now().GetNanoseconds());
#endif
  }

  enum Slot
  {
    DynTotal,      ///< ezExtractor::ExtractRenderData for dynamic objects
    SendMessage,   ///< pObject->SendMessage(ezMsgExtractRenderData)
    Handler,       ///< inside ezMeshComponentBase::OnMsgExtractRenderData
    InstData,      ///< GetOrCreateInstanceDataAndFill
    InstAlloc,     ///< GetOrCreateInstanceData (locks, allocation, mapping)
    InstLockWait,  ///< waiting for ezRenderDataManager::m_Mutex
    InstFill,      ///< FillPerInstanceData
    MeshLock,      ///< ezResourceLock of the mesh
    CreateFill,    ///< CreateRenderDataForThisFrame and filling the render data
    MatCategory,   ///< ezMaterialResource::GetRenderDataCategory
    MsgAdd,        ///< ezMsgExtractRenderData::AddRenderData
    ExtractAdd,    ///< adding the message's render data to ezExtractedRenderData
    StaticTotal,   ///< ezExtractor::ExtractRenderData for static objects
    Sort,          ///< sorting in SortAndBatchCategory
    Batch,         ///< finding batches and filling data offsets in SortAndBatchCategory
    OffsetsUpload, ///< creating or updating the data offsets buffer in SortAndBatchCategory
    BufferUpload,  ///< ezRenderDataManager uploading the instance data buffers at the end of extraction

    // render side
    RenderBatch,        ///< ezMeshRenderer::RenderBatch
    RB_Setup,           ///< RenderBatch up to DrawMeshBuffer: mesh lock, binding mesh buffer, material and buffers, permutation variables
    RB_Draw,            ///< ezRenderContext::DrawMeshBuffer, including ApplyContextStates
    AC_Material,        ///< ApplyContextStates: ApplyMaterialState
    AC_Shader,          ///< ApplyContextStates: ApplyShaderState
    AC_Constants,       ///< ApplyContextStates: UploadConstants
    AC_BindGroups,      ///< ApplyContextStates: all ApplyBindGroup calls
    AC_BindGroupCreate, ///< ApplyBindGroup: ezBindGroupBuilder::CreateBindGroup or the material's bind group lookup
    AC_SetBindGroup,    ///< ApplyBindGroup: ezGALCommandEncoder::SetBindGroup
    AC_VertexDecl,      ///< ApplyContextStates: vertex buffers and vertex declaration
    AC_Pipeline,        ///< ApplyContextStates: pipeline cache lookup and SetGraphicsPipeline
    AC_Total,           ///< ApplyContextStates as a whole
    EncoderDraw,        ///< the command encoder's draw call

    Objects,            ///< number of objects passed to ExtractRenderData (a count, not a time)
    Batches,            ///< number of ezMeshRenderer::RenderBatch calls (a count, not a time)
    Count
  };

  inline const char* g_szSlotNames[Count] = {"DynTotal", "SendMessage", "Handler", "InstData", "InstAlloc", "InstLockWait", "InstFill", "MeshLock", "CreateFill", "MatCategory", "MsgAdd", "ExtractAdd", "StaticTotal", "Sort", "Batch", "OffsetsUpload", "BufferUpload", "RenderBatch", "RB_Setup", "RB_Draw", "AC_Material", "AC_Shader", "AC_Constants", "AC_BindGroups", "AC_BindGroupCreate", "AC_SetBindGroup", "AC_VertexDecl", "AC_Pipeline", "AC_Total", "EncoderDraw", "Objects", "Batches"};

  EZ_RENDERERCORE_DLL extern ezAtomicInteger64 g_Totals[Count];
  EZ_RENDERERCORE_DLL extern bool g_bEnabled; ///< Whether the timers record anything. Off by default.
  EZ_RENDERERCORE_DLL ezUInt64* GetThreadLocal();
  EZ_RENDERERCORE_DLL void FlushThreadLocal();
  EZ_RENDERERCORE_DLL void Reset();
} // namespace ezExtractStats

#if EZ_XSTAT_ENABLED
#  define EZ_XSTAT_BEGIN(name) const ezUInt64 _xs_##name = ezExtractStats::g_bEnabled ? ezExtractStats::ReadTicks() : 0
#  define EZ_XSTAT_END(slot, name)                                                                        \
    if (ezExtractStats::g_bEnabled)                                                                       \
    {                                                                                                     \
      ezExtractStats::GetThreadLocal()[ezExtractStats::slot] += ezExtractStats::ReadTicks() - _xs_##name; \
    }
#  define EZ_XSTAT_COUNT(slot)                                     \
    if (ezExtractStats::g_bEnabled)                                \
    {                                                              \
      ezExtractStats::GetThreadLocal()[ezExtractStats::slot] += 1; \
    }
#else
#  define EZ_XSTAT_BEGIN(name)
#  define EZ_XSTAT_END(slot, name)
#  define EZ_XSTAT_COUNT(slot)
#endif
