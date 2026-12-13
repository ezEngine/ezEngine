#pragma once

#include <Foundation/Communication/Event.h>
#include <Foundation/Configuration/StaticSubSystem.h>
#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Math/Transform.h>
#include <Foundation/SimdMath/SimdBBox.h>
#include <Foundation/SimdMath/SimdMat4f.h>
#include <Foundation/Threading/AtomicInteger.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Types/ArrayPtr.h>
#include <Foundation/Types/UniquePtr.h>
#include <RendererCore/RendererCoreDLL.h>

struct ezCVarEvent;
struct ezRenderWorldExtractionEvent;

class MaskedOcclusionCulling;
class ezRasterizerObject;
class ezColorLinearUB;
class ezCamera;
class ezSimdBBox;

/// The values of the native implementations match MaskedOcclusionCulling::Implementation.
enum class ezRasterizerImplementation
{
  SSE2,
  SSE41,
  AVX2,
  Generic, ///< Portable implementation.
  Auto
};

class EZ_RENDERERCORE_DLL ezRasterizerView final
{
  EZ_DISALLOW_COPY_AND_ASSIGN(ezRasterizerView);

public:
  /// Returns whether a concrete implementation can run on this build and CPU without falling back.
  ///
  /// Auto is a selection policy, not an implementation, and returns false.
  static bool IsImplementationSupported(ezRasterizerImplementation impl);

  /// On non-x86 platforms, native implementation requests fall back to the portable implementation.
  ///
  /// A view created with `Auto` keeps following `Spatial.Occlusion.Implementation` whenever that CVar changes. Views created with a concrete implementation are not affected by it.
  explicit ezRasterizerView(ezRasterizerImplementation impl);
  ~ezRasterizerView();

  /// Call before rendering. The width must be a multiple of 8 and the height a multiple of 4. An aspect ratio of zero uses the ratio of width to height.
  void SetResolution(ezUInt32 uiWidth, ezUInt32 uiHeight, float fAspectRatio);

  ezUInt32 GetResolutionX() const { return m_uiResolutionX; }
  ezUInt32 GetResolutionY() const { return m_uiResolutionY; }

  /// For a view created with `Auto`, this can change at runtime.
  ezRasterizerImplementation GetImplementation() const { return m_Implementation; }

  /// Sets the camera from which to extract the rendering position, direction and field-of-view.
  void SetCamera(const ezCamera* pCamera)
  {
    m_pCamera = pCamera;
  }

  /// Prepares the view to rasterize a new scene.
  void BeginScene();

  /// Adds an occluder to be rasterized by EndScene().
  void AddObject(const ezRasterizerObject* pObject, const ezTransform& transform)
  {
    auto& inst = m_Instances.ExpandAndGetRef();
    inst.m_pObject = pObject;
    inst.m_Transform = transform;
  }

  /// Finishes rasterizing the scene. Visibility queries only work after this.
  void EndScene();

  /// If no occluders were rasterized, visibility checks are unnecessary.
  bool HasRasterizedAnyOccluders() const
  {
    return m_bAnyOccludersRasterized;
  }

  /// Checks whether a box may be visible. Only valid after EndScene().
  bool IsVisible(const ezSimdBBox& aabb) const;

  /// Writes a grayscale depth image for debugging, starting with the top row.
  ///
  /// The buffer must hold at least width * height pixels. Uncovered pixels are transparent.
  /// Brightness falls from white at the near plane to black at `Spatial.Occlusion.ReadbackFarDistance`.
  /// Orthographic views show all covered pixels as white. Partial coverage may appear uncovered or farther away.
  void ReadBackFrame(ezArrayPtr<ezColorLinearUB> targetBuffer) const;

  /// Writes raw depth values for debugging and tests, starting with the top row.
  ///
  /// The buffer must hold at least width * height values. Uncovered pixels have negative values;
  /// covered pixels contain inverse clip W (inverse view distance for perspective cameras).
  void ReadBackDepth(ezArrayPtr<float> targetBuffer) const;

private:
  friend class ezRasterizerViewPool;
  EZ_MAKE_SUBSYSTEM_STARTUP_FRIEND(RendererCore, RasterizerViewStats);

  void OnOcclusionImplementationChanged(const ezCVarEvent& event);
  void ApplyImplementation(ezRasterizerImplementation impl);
  void CreateRasterizer();
  void DestroyRasterizer();

  void SortObjectsFrontToBack();
  void UpdateViewProjectionMatrix();
  void RasterizeObjects(ezUInt32 uiMaxObjects);
  bool IsVisibleBounds(const ezSimdVec4f& vMin, const ezSimdVec4f& vMax, const ezSimdMat4f& mModelViewProjection) const;

  void SubmitStatistics();

  /// Publishes the statistics accumulated by all views and resets them at the end of extraction.
  static void OnExtractionEvent(const ezRenderWorldExtractionEvent& e);

private:
  struct Instance
  {
    ezTransform m_Transform;
    const ezRasterizerObject* m_pObject;
    float m_fSortDistanceSq = 0.0f;
    float m_fSortOriginDistanceSq = 0.0f;
  };

  ezRasterizerImplementation m_Implementation = ezRasterizerImplementation::Generic;
  ezEventSubscriptionID m_uiImplementationSubscription = 0;
  MaskedOcclusionCulling* m_pMOC = nullptr;

  ezUInt32 m_uiResolutionX = 0;
  ezUInt32 m_uiResolutionY = 0;
  float m_fAspectRatio = 1.0f;

  const ezCamera* m_pCamera = nullptr;
  ezMat4 m_mViewProjection;
  /// SIMD copy of m_mViewProjection for IsVisible().
  ezSimdMat4f m_mSimdViewProjection;
  /// Clip space w of the near clip plane. This is the camera near distance for perspective cameras and 0 for orthographic ones.
  float m_fNearClipW = 0.0f;

  ezDynamicArray<Instance> m_Instances;
  bool m_bAnyOccludersRasterized = false;

  /// Visibility query counts since the last SubmitStatistics(). IsVisible() is const, but only called from one thread per view.
  mutable ezUInt32 m_uiNumVisibleQueries = 0;
  mutable ezUInt32 m_uiNumOccludedQueries = 0;

  /// Accumulated over all rasterizer views during one frame, published and reset by OnExtractionEvent().
  static ezAtomicInteger64 s_iRasterizeObjectsTimeNS;
  static ezAtomicInteger64 s_iNumVisibleQueries;
  static ezAtomicInteger64 s_iNumOccludedQueries;
};

class ezRasterizerViewPool
{
public:
  ezRasterizerView* GetRasterizerView(ezUInt32 uiWidth, ezUInt32 uiHeight, float fAspectRatio);
  void ReturnRasterizerView(ezRasterizerView* pView);

private:
  struct PoolEntry
  {
    bool m_bInUse = false;
    ezUniquePtr<ezRasterizerView> m_pRasterizerView;
  };

  ezMutex m_Mutex;
  ezDynamicArray<PoolEntry> m_Entries;
};
