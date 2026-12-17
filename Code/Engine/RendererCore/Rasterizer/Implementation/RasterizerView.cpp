#include <RendererCore/RendererCorePCH.h>

#include <Core/Graphics/Camera.h>
#include <Foundation/Configuration/CVar.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/SimdMath/SimdBBox.h>
#include <Foundation/SimdMath/SimdConversion.h>
#include <Foundation/Threading/AtomicInteger.h>
#include <Foundation/Time/Stopwatch.h>
#include <Foundation/Utilities/Stats.h>
#include <RendererCore/Rasterizer/RasterizerObject.h>
#include <RendererCore/Rasterizer/RasterizerView.h>
#include <RendererCore/RenderWorld/RenderWorld.h>

#include <Foundation/System/SystemInformation.h>

#include <MaskedOcclusionCulling.h>
#include <RendererCore/Rasterizer/MaskedOcclusionCulling/GenericMOC.h>

#define EZ_RASTERIZER_NATIVE_MOC_AVAILABLE \
  EZ_ENABLED(EZ_PLATFORM_ARCH_X86) && (EZ_ENABLED(EZ_PLATFORM_WINDOWS_DESKTOP) || EZ_ENABLED(EZ_PLATFORM_LINUX))

ezCVarInt cvar_SpatialCullingOcclusionMaxResolution("Spatial.Occlusion.MaxResolution", 512, ezCVarFlags::Default, "Max resolution for occlusion buffers.");
ezCVarInt cvar_SpatialCullingOcclusionMaxOccluders("Spatial.Occlusion.MaxOccluders", 64, ezCVarFlags::Default, "Max number of occluders to rasterize per frame.");
ezCVarInt cvar_SpatialCullingOcclusionImplementation("Spatial.Occlusion.Implementation", 4, ezCVarFlags::Default, "Actual ezRasterizerImplementation to use for ezRasterizerView set to `Auto`");
ezCVarFloat cvar_SpatialCullingOcclusionReadbackFarDistance("Spatial.Occlusion.ReadbackFarDistance", 100.0f, ezCVarFlags::Default, "View distance in meters at which the occlusion buffer debug view reaches black.");

static_assert((int)ezRasterizerImplementation::SSE2 == MaskedOcclusionCulling::SSE2);
static_assert((int)ezRasterizerImplementation::SSE41 == MaskedOcclusionCulling::SSE41);
static_assert((int)ezRasterizerImplementation::AVX2 == MaskedOcclusionCulling::AVX2);

ezAtomicInteger64 ezRasterizerView::s_iRasterizeObjectsTimeNS;
ezAtomicInteger64 ezRasterizerView::s_iNumVisibleQueries;
ezAtomicInteger64 ezRasterizerView::s_iNumOccludedQueries;

namespace
{
  /// Adjusts a requested implementation to one that is actually available in this build.
  ezRasterizerImplementation NormalizeRasterizerImplementation(ezRasterizerImplementation impl)
  {
    EZ_ASSERT_RELEASE((ezUInt32)impl < (ezUInt32)ezRasterizerImplementation::Auto, "Invalid rasterizer implementation: {0}", (ezInt32)impl);

    // The native implementations are only compiled for desktop x86.
#if !EZ_RASTERIZER_NATIVE_MOC_AVAILABLE
    impl = ezRasterizerImplementation::Generic;
#endif

    return impl;
  }

  /// Turns the `Spatial.Occlusion.Implementation` CVar into a concrete rasterizer implementation.
  ///
  /// Values 0 to 3 map directly to ezRasterizerImplementation. Any other value, in particular Auto,
  /// selects the fastest implementation that this CPU supports.
  ezRasterizerImplementation ResolveAutoRasterizerImplementation()
  {
    const ezInt32 iCVarValue = cvar_SpatialCullingOcclusionImplementation.GetValue();

    if (iCVarValue >= 0 && iCVarValue < (ezInt32)ezRasterizerImplementation::Auto)
      return static_cast<ezRasterizerImplementation>(iCVarValue);

    for (ezInt32 i = (ezInt32)ezRasterizerImplementation::AVX2; i >= (ezInt32)ezRasterizerImplementation::SSE2; --i)
    {
      if (ezRasterizerView::IsImplementationSupported(static_cast<ezRasterizerImplementation>(i)))
        return static_cast<ezRasterizerImplementation>(i);
    }

    return ezRasterizerImplementation::Generic;
  }

#if EZ_RASTERIZER_NATIVE_MOC_AVAILABLE
  void* MOCAlignedAlloc(size_t uiAlignment, size_t uiSize)
  {
    return ezFoundation::GetAlignedAllocator()->Allocate(uiSize, static_cast<ezUInt32>(uiAlignment));
  }

  void MOCAlignedFree(void* pPtr)
  {
    ezFoundation::GetAlignedAllocator()->Deallocate(pPtr);
  }
#endif

  EZ_ALWAYS_INLINE ezColorLinearUB DistanceToGray(float fDistance, float fNearDistance, float fFarDistance)
  {
    const float fRange = ezMath::Max(fFarDistance - fNearDistance, 0.001f);
    const float fBrightness = 1.0f - ezMath::Saturate((fDistance - fNearDistance) / fRange);
    const ezUInt8 uiGray = static_cast<ezUInt8>(fBrightness * 255.0f + 0.5f);
    return ezColorLinearUB(uiGray, uiGray, uiGray, 255);
  }
} // namespace

// clang-format off
EZ_BEGIN_SUBSYSTEM_DECLARATION(RendererCore, RasterizerViewStats)

  BEGIN_SUBSYSTEM_DEPENDENCIES
    "Core"
  END_SUBSYSTEM_DEPENDENCIES

  ON_CORESYSTEMS_STARTUP
  {
    ezRenderWorld::GetExtractionEvent().AddEventHandler(ezRasterizerView::OnExtractionEvent);
  }

  ON_CORESYSTEMS_SHUTDOWN
  {
    ezRenderWorld::GetExtractionEvent().RemoveEventHandler(ezRasterizerView::OnExtractionEvent);
  }

EZ_END_SUBSYSTEM_DECLARATION;
// clang-format on

bool ezRasterizerView::IsImplementationSupported(ezRasterizerImplementation impl)
{
  switch (impl)
  {
#if EZ_RASTERIZER_NATIVE_MOC_AVAILABLE
    case ezRasterizerImplementation::SSE2:
      return ezSystemInformation::Get().GetCpuFeatures().HW_SSE2;
    case ezRasterizerImplementation::SSE41:
      return ezSystemInformation::Get().GetCpuFeatures().HW_SSE41;
    case ezRasterizerImplementation::AVX2:
      return ezSystemInformation::Get().GetCpuFeatures().IsAvx2Available();
#else
    case ezRasterizerImplementation::SSE2:
    case ezRasterizerImplementation::SSE41:
    case ezRasterizerImplementation::AVX2:
      return false;
#endif

    case ezRasterizerImplementation::Generic:
      return true;

    case ezRasterizerImplementation::Auto:
      return false;
  }

  return false;
}

ezRasterizerView::ezRasterizerView(ezRasterizerImplementation impl)
{
  const bool bResolveFromCVar = impl == ezRasterizerImplementation::Auto;
  if (bResolveFromCVar)
    impl = ResolveAutoRasterizerImplementation();

  m_Implementation = NormalizeRasterizerImplementation(impl);

  if (bResolveFromCVar)
  {
    m_ImplementationSubscription = cvar_SpatialCullingOcclusionImplementation.m_CVarEvents.AddEventHandler(
      ezDelegate<void(const ezCVarEvent&)>(&ezRasterizerView::OnOcclusionImplementationChanged, this));
  }
}

ezRasterizerView::~ezRasterizerView()
{
  cvar_SpatialCullingOcclusionImplementation.m_CVarEvents.RemoveEventHandler(m_ImplementationSubscription);

  DestroyRasterizer();
}

void ezRasterizerView::SetResolution(ezUInt32 uiWidth, ezUInt32 uiHeight, float fAspectRatio)
{
  EZ_ASSERT_DEV(uiWidth % 8 == 0 && uiHeight % 4 == 0, "Rasterizer width must be a multiple of 8 and height a multiple of 4.");

  if (m_uiResolutionX != uiWidth || m_uiResolutionY != uiHeight)
  {
    m_uiResolutionX = uiWidth;
    m_uiResolutionY = uiHeight;

    CreateRasterizer();
  }

  if (fAspectRatio == 0.0f)
    m_fAspectRatio = float(m_uiResolutionX) / float(m_uiResolutionY);
  else
    m_fAspectRatio = fAspectRatio;
}

void ezRasterizerView::BeginScene()
{
  EZ_PROFILE_SCOPE("ezRasterizerView::BeginScene");

  EZ_ASSERT_DEV(m_pMOC != nullptr, "Call SetResolution() first.");
  m_pMOC->ClearBuffer();

  m_bAnyOccludersRasterized = false;
}

void ezRasterizerView::EndScene()
{
  if (m_Instances.IsEmpty())
    return;

  EZ_PROFILE_SCOPE("ezRasterizerView::EndScene");

  SortObjectsFrontToBack();
  UpdateViewProjectionMatrix();

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  ezStopwatch sw;
#endif
  // only rasterize a limited number of the closest objects
  RasterizeObjects(cvar_SpatialCullingOcclusionMaxOccluders);
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  s_iRasterizeObjectsTimeNS.Add(static_cast<ezInt64>(sw.GetRunningTotal().GetNanoseconds()));
#endif

  m_Instances.Clear();
}

bool ezRasterizerView::IsVisible(const ezSimdBBox& aabb) const
{
  const bool bVisible = !m_bAnyOccludersRasterized || IsVisibleBounds(aabb.m_Min, aabb.m_Max, m_mSimdViewProjection);

  if (bVisible)
    ++m_uiNumVisibleQueries;
  else
    ++m_uiNumOccludedQueries;

  return bVisible;
}

void ezRasterizerView::ReadBackFrame(ezArrayPtr<ezColorLinearUB> targetBuffer) const
{
  EZ_PROFILE_SCOPE("ezRasterizerView::ReadBackFrame");

  const ezUInt32 uiNumPixels = m_uiResolutionX * m_uiResolutionY;
  EZ_ASSERT_DEV(targetBuffer.GetCount() >= uiNumPixels, "Target buffer is too small.");
  EZ_ASSERT_DEV(m_pMOC != nullptr, "Call SetResolution() first.");

  // The depth values are written into the target buffer first and then converted in place.
  static_assert(sizeof(ezColorLinearUB) == sizeof(float));
  m_pMOC->ComputePixelDepthBuffer(reinterpret_cast<float*>(targetBuffer.GetPtr()), false);

  const float fFarDistance = cvar_SpatialCullingOcclusionReadbackFarDistance;

  for (ezUInt32 i = 0; i < uiNumPixels; ++i)
  {
    float fInverseW;
    ezMemoryUtils::RawByteCopy(&fInverseW, &targetBuffer[i], sizeof(float));

    if (fInverseW < 0.0f)
      targetBuffer[i] = ezColorLinearUB(0, 0, 0, 0);
    else if (m_fNearClipW == 0.0f || fInverseW == 0.0f)
      targetBuffer[i] = ezColorLinearUB(255, 255, 255, 255); // Orthographic clip W is always one, so there is no depth information.
    else
      targetBuffer[i] = DistanceToGray(1.0f / fInverseW, m_fNearClipW, fFarDistance);
  }
}

void ezRasterizerView::ReadBackDepth(ezArrayPtr<float> targetBuffer) const
{
  EZ_ASSERT_DEV(targetBuffer.GetCount() >= m_uiResolutionX * m_uiResolutionY, "Target buffer is too small.");
  EZ_ASSERT_DEV(m_pMOC != nullptr, "Call SetResolution() first.");

  m_pMOC->ComputePixelDepthBuffer(targetBuffer.GetPtr(), false);
}

void ezRasterizerView::OnOcclusionImplementationChanged(const ezCVarEvent& event)
{
  if (event.m_EventType != ezCVarEvent::ValueChanged)
    return;

  // Applied immediately, so the view must not be in the middle of a scene when the CVar changes.
  // The pool hands out a view only between BeginScene() and EndScene(), and CVars are changed on the main thread.
  ApplyImplementation(ResolveAutoRasterizerImplementation());
}

void ezRasterizerView::ApplyImplementation(ezRasterizerImplementation impl)
{
  impl = NormalizeRasterizerImplementation(impl);
  if (impl == m_Implementation)
    return;

  DestroyRasterizer();
  m_Implementation = impl;

  if (m_uiResolutionX > 0 && m_uiResolutionY > 0)
    CreateRasterizer();

  // The new instance has an empty depth buffer, so nothing is occluded yet.
  m_bAnyOccludersRasterized = false;
}

void ezRasterizerView::CreateRasterizer()
{
  if (m_pMOC == nullptr)
  {
    if (m_Implementation == ezRasterizerImplementation::Generic)
      m_pMOC = ezCreateGenericMOC();
#if EZ_RASTERIZER_NATIVE_MOC_AVAILABLE
    else
    {
      // A requested instruction set that the CPU doesn't support is downgraded by the library.
      m_pMOC = MaskedOcclusionCulling::Create(static_cast<MaskedOcclusionCulling::Implementation>(m_Implementation), MOCAlignedAlloc, MOCAlignedFree);
    }
#endif
  }

  EZ_ASSERT_DEV(m_pMOC != nullptr, "No rasterizer instance available for implementation {0}.", (ezInt32)m_Implementation);

  m_pMOC->SetResolution(m_uiResolutionX, m_uiResolutionY);
  m_pMOC->SetNearClipPlane(m_fNearClipW);
}

void ezRasterizerView::DestroyRasterizer()
{
  if (m_pMOC == nullptr)
    return;

    // The native implementation is only compiled for desktop x86.
#if EZ_RASTERIZER_NATIVE_MOC_AVAILABLE
  MaskedOcclusionCulling::Destroy(m_pMOC);
#else
  ezDestroyGenericMOC(m_pMOC);
#endif
  m_pMOC = nullptr;
}

void ezRasterizerView::SortObjectsFrontToBack()
{
  EZ_PROFILE_SCOPE("ezRasterizerView::SortObjectsFrontToBack");

  const ezVec3 vCamPos = m_pCamera->GetCenterPosition();

  for (Instance& inst : m_Instances)
  {
    const ezTransform& t = inst.m_Transform;
    inst.m_fSortOriginDistanceSq = (t.m_vPosition - vCamPos).GetLengthSquared();
    inst.m_fSortDistanceSq = inst.m_fSortOriginDistanceSq;

    const ezBoundingBox& localBounds = inst.m_pObject->m_LocalBounds;
    if (!localBounds.IsValid() || t.m_vScale.x == 0.0f || t.m_vScale.y == 0.0f || t.m_vScale.z == 0.0f)
      continue;

    // Closest point on the oriented box: clamp the camera position in object space and transform it back. This is exact for any rotation and non-uniform scale, and zero when the camera is inside the box.
    const ezVec3 vLocalCam = (t.m_qRotation.GetInverse() * (vCamPos - t.m_vPosition)).CompDiv(t.m_vScale);
    const ezVec3 vClosest = t.TransformPosition(localBounds.GetClampedPoint(vLocalCam));
    inst.m_fSortDistanceSq = (vClosest - vCamPos).GetLengthSquared();
  }

  m_Instances.Sort([](const Instance& i1, const Instance& i2)
    {
      if (i1.m_fSortDistanceSq != i2.m_fSortDistanceSq)
        return i1.m_fSortDistanceSq < i2.m_fSortDistanceSq;

      // Objects that contain the camera all have distance zero, prefer the ones whose center is closer.
      return i1.m_fSortOriginDistanceSq < i2.m_fSortOriginDistanceSq; });
}

void ezRasterizerView::UpdateViewProjectionMatrix()
{
  ezMat4 mProjection;
  m_pCamera->GetProjectionMatrix(m_fAspectRatio, mProjection, ezCameraEye::Left, ezClipSpaceDepthRange::ZeroToOne);

  // MOC ignores clip z and uses 1 / clipW as reversed depth, so the engine projection is used as is.
  // Clip w is the view distance for perspective projections, so the camera near plane can be passed directly.
  // Orthographic projections have a constant w of 1 and keep the clip plane at w = 0.
  m_fNearClipW = m_pCamera->IsPerspective() ? m_pCamera->GetNearPlane() : 0.0f;
  m_pMOC->SetNearClipPlane(m_fNearClipW);

  m_mViewProjection = mProjection * m_pCamera->GetViewMatrix();
  m_mSimdViewProjection = ezSimdConversion::ToMat4(m_mViewProjection);
}

void ezRasterizerView::RasterizeObjects(ezUInt32 uiMaxObjects)
{
  EZ_PROFILE_SCOPE("ezRasterizerView::RasterizeObjects");

  for (const Instance& inst : m_Instances)
  {
    const ezRasterizerObject& obj = *inst.m_pObject;
    const ezUInt32 uiNumTriangles = obj.m_Indices.GetCount() / 3;
    if (uiNumTriangles == 0)
      continue;

    const ezMat4 mMVP = m_mViewProjection * inst.m_Transform.GetAsMat4();

    if (m_bAnyOccludersRasterized && !IsVisibleBounds(ezSimdConversion::ToVec3(obj.m_LocalBounds.m_vMin), ezSimdConversion::ToVec3(obj.m_LocalBounds.m_vMax), ezSimdConversion::ToMat4(mMVP)))
      continue;

    // The default layout: stride 16 with the depth input at offset 12, see ezRasterizerObject::m_Vertices.
    static const MaskedOcclusionCulling::VertexLayout s_VertexLayout(16, 4, 12);

    m_pMOC->RenderTriangles(obj.m_Vertices.GetData()->GetData(), obj.m_Indices.GetData(), uiNumTriangles, mMVP.m_fElementsCM,
      MaskedOcclusionCulling::BACKFACE_CCW, MaskedOcclusionCulling::CLIP_PLANE_ALL, s_VertexLayout);

    m_bAnyOccludersRasterized = true;

    if (--uiMaxObjects == 0)
      return;
  }
}

bool ezRasterizerView::IsVisibleBounds(const ezSimdVec4f& vMin, const ezSimdVec4f& vMax, const ezSimdMat4f& mModelViewProjection) const
{
  // Each lane projects one corner; the two Z planes cover all eight corners.
  const ezSimdVec4f vX = vMin.GetCombined<ezSwizzle::XXXX>(vMax);                        // min.x, min.x, max.x, max.x
  const ezSimdVec4f vY = vMin.GetCombined<ezSwizzle::YYYY>(vMax).Get<ezSwizzle::XZXZ>(); // min.y, max.y, min.y, max.y

  // MOC only uses clip x, y and w; depth is 1 / w.
  const ezSimdVec4f& vCol0 = mModelViewProjection.m_col0;
  const ezSimdVec4f& vCol1 = mModelViewProjection.m_col1;
  const ezSimdVec4f vBaseX = vX.CompMul(vCol0.Get<ezSwizzle::XXXX>()) + vY.CompMul(vCol1.Get<ezSwizzle::XXXX>());
  const ezSimdVec4f vBaseY = vX.CompMul(vCol0.Get<ezSwizzle::YYYY>()) + vY.CompMul(vCol1.Get<ezSwizzle::YYYY>());
  const ezSimdVec4f vBaseW = vX.CompMul(vCol0.Get<ezSwizzle::WWWW>()) + vY.CompMul(vCol1.Get<ezSwizzle::WWWW>());
  const ezSimdVec4f vNearClipW(m_fNearClipW);

  // Clip space offset of each Z plane: col2 * z + col3.
  const ezSimdVec4f vOffsets[] = {
    mModelViewProjection.m_col2.CompMul(vMin.Get<ezSwizzle::ZZZZ>()) + mModelViewProjection.m_col3,
    mModelViewProjection.m_col2.CompMul(vMax.Get<ezSwizzle::ZZZZ>()) + mModelViewProjection.m_col3,
  };

  ezSimdVec4f vClipX[2], vClipY[2], vClipW[2];
  for (ezUInt32 i = 0; i < 2; ++i)
  {
    vClipW[i] = vBaseW + vOffsets[i].Get<ezSwizzle::WWWW>();
    vClipX[i] = vBaseX + vOffsets[i].Get<ezSwizzle::XXXX>();
    vClipY[i] = vBaseY + vOffsets[i].Get<ezSwizzle::YYYY>();
  }

  const ezSimdVec4f vMinW = vClipW[0].CompMin(vClipW[1]);
  if ((vMinW <= vNearClipW).AnySet<4>())
    return true; // Conservatively keep bounds crossing the camera or near plane.

  const ezSimdVec4f vInvW0 = vClipW[0].GetReciprocal();
  const ezSimdVec4f vInvW1 = vClipW[1].GetReciprocal();
  const ezSimdVec4f vNdcX0 = vClipX[0].CompMul(vInvW0);
  const ezSimdVec4f vNdcX1 = vClipX[1].CompMul(vInvW1);
  const ezSimdVec4f vNdcY0 = vClipY[0].CompMul(vInvW0);
  const ezSimdVec4f vNdcY1 = vClipY[1].CompMul(vInvW1);

  const float fMinX = vNdcX0.CompMin(vNdcX1).HorizontalMin<4>();
  const float fMaxX = vNdcX0.CompMax(vNdcX1).HorizontalMax<4>();
  const float fMinY = vNdcY0.CompMin(vNdcY1).HorizontalMin<4>();
  const float fMaxY = vNdcY0.CompMax(vNdcY1).HorizontalMax<4>();

  return m_pMOC->TestRect(fMinX, fMinY, fMaxX, fMaxY, vMinW.HorizontalMin<4>()) != MaskedOcclusionCulling::OCCLUDED;
}

void ezRasterizerView::SubmitStatistics()
{
#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  s_iNumVisibleQueries.Add(m_uiNumVisibleQueries);
  s_iNumOccludedQueries.Add(m_uiNumOccludedQueries);
#endif
  m_uiNumVisibleQueries = 0;
  m_uiNumOccludedQueries = 0;
}

void ezRasterizerView::OnExtractionEvent(const ezRenderWorldExtractionEvent& e)
{
  if (e.m_Type != ezRenderWorldExtractionEvent::Type::EndExtraction)
    return;

  const ezInt64 iTimeNS = s_iRasterizeObjectsTimeNS.Set(0);
  const ezInt64 iNumVisible = s_iNumVisibleQueries.Set(0);
  const ezInt64 iNumOccluded = s_iNumOccludedQueries.Set(0);

#if EZ_ENABLED(EZ_COMPILE_FOR_DEVELOPMENT)
  ezStats::SetStat("Occlusion/RasterizeObjects (ms)", ezTime::MakeFromNanoseconds(static_cast<double>(iTimeNS)).GetMilliseconds());
  ezStats::SetStat("Occlusion/Visible Objects", iNumVisible);
  ezStats::SetStat("Occlusion/Occluded Objects", iNumOccluded);
#else
  EZ_IGNORE_UNUSED(iTimeNS);
  EZ_IGNORE_UNUSED(iNumVisible);
  EZ_IGNORE_UNUSED(iNumOccluded);
#endif
}

ezRasterizerView* ezRasterizerViewPool::GetRasterizerView(ezUInt32 uiWidth, ezUInt32 uiHeight, float fAspectRatio)
{
  EZ_PROFILE_SCOPE("ezRasterizerViewPool::GetRasterizerView");

  EZ_LOCK(m_Mutex);

  const float divX = (float)uiWidth / (float)cvar_SpatialCullingOcclusionMaxResolution;
  const float divY = (float)uiHeight / (float)cvar_SpatialCullingOcclusionMaxResolution;
  const float div = ezMath::Max(divX, divY);

  if (div > 1.0)
  {
    uiWidth = (ezUInt32)(uiWidth / div);
    uiHeight = (ezUInt32)(uiHeight / div);
  }

  // MOC requires the width to be a multiple of 8 and the height a multiple of 4.
  uiWidth = ezMath::RoundDown(ezMath::Clamp<ezUInt32>(uiWidth, 32u, cvar_SpatialCullingOcclusionMaxResolution), 8);
  uiHeight = ezMath::RoundDown(ezMath::Clamp<ezUInt32>(uiHeight, 32u, cvar_SpatialCullingOcclusionMaxResolution), 4);

  for (PoolEntry& entry : m_Entries)
  {
    if (entry.m_bInUse)
      continue;

    if (entry.m_pRasterizerView->GetResolutionX() == uiWidth &&
        entry.m_pRasterizerView->GetResolutionY() == uiHeight)
    {
      entry.m_bInUse = true;
      entry.m_pRasterizerView->SetResolution(uiWidth, uiHeight, fAspectRatio);
      return entry.m_pRasterizerView.Borrow();
    }
  }

  auto& ne = m_Entries.ExpandAndGetRef();
  ne.m_pRasterizerView = EZ_NEW(ezFoundation::GetAlignedAllocator(), ezRasterizerView, ezRasterizerImplementation::Auto);
  ne.m_pRasterizerView->SetResolution(uiWidth, uiHeight, fAspectRatio);
  ne.m_bInUse = true;

  return ne.m_pRasterizerView.Borrow();
}

void ezRasterizerViewPool::ReturnRasterizerView(ezRasterizerView* pView)
{
  if (pView == nullptr)
    return;

  EZ_PROFILE_SCOPE("ezRasterizerViewPool::ReturnRasterizerView");

  pView->SetCamera(nullptr);
  pView->SubmitStatistics();

  EZ_LOCK(m_Mutex);

  for (PoolEntry& entry : m_Entries)
  {
    if (entry.m_pRasterizerView.Borrow() == pView)
    {
      entry.m_bInUse = false;
      return;
    }
  }

  EZ_ASSERT_NOT_IMPLEMENTED;
}

#undef EZ_RASTERIZER_NATIVE_MOC_AVAILABLE

EZ_STATICLINK_FILE(RendererCore, RendererCore_Rasterizer_Implementation_RasterizerView);
