#pragma once

#include <Foundation/Containers/DynamicArray.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Math/BoundingBox.h>
#include <Foundation/Math/Vec4.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Threading/Mutex.h>
#include <Foundation/Types/Delegate.h>
#include <Foundation/Types/RefCounted.h>
#include <Foundation/Types/SharedPtr.h>
#include <RendererCore/RendererCoreDLL.h>

class ezGeometry;

/// Represents a mesh for CPU-based software rasterization and occlusion culling.
///
/// Used for occlusion testing in ezRasterizerView. Objects are cached by name and shared across users.
class EZ_RENDERERCORE_DLL ezRasterizerObject : public ezRefCounted
{
  EZ_DISALLOW_COPY_AND_ASSIGN(ezRasterizerObject);

public:
  ezRasterizerObject();
  ~ezRasterizerObject();

  /// If an object with the given name has been created before, it is returned, otherwise nullptr is returned.
  ///
  /// Use this to quickly query for an existing object. Call CreateMesh() in case the object doesn't exist yet.
  static ezSharedPtr<const ezRasterizerObject> GetObject(ezStringView sUniqueName);

  /// Creates a box object with the specified dimensions. If such a box was created before, the same pointer is returned.
  static ezSharedPtr<const ezRasterizerObject> CreateBox(const ezVec3& vFullExtents);

  /// Creates a quad pointing into the positive X direction with the dimensions along Y and Z. If such a quad was created before, the same pointer is returned.
  static ezSharedPtr<const ezRasterizerObject> CreateQuadX(const ezVec2& vYZExtents);

  /// Creates an object with the given geometry. If an object with the same name was created before, that pointer is returned instead.
  ///
  /// It is assumed that the same name will only be used for identical geometry.
  static ezSharedPtr<const ezRasterizerObject> CreateMesh(ezStringView sUniqueName, const ezGeometry& geometry);

private:
  static ezSharedPtr<const ezRasterizerObject> GetOrCreate(ezStringView sUniqueName, ezDelegate<void(ezRasterizerObject&)> init);
  void CreateMesh(const ezGeometry& geometry);

  friend class ezRasterizerView;

  /// Object space positions stored as (x, y, unused, z).
  ///
  /// MaskedOcclusionCulling only reads x, y and one depth input per vertex. Placing that input in the fourth component
  /// matches its default vertex layout, for which it uses a faster vertex fetch.
  ezDynamicArray<ezVec4, ezAlignedAllocatorWrapper> m_Vertices;

  /// Three indices per triangle into m_Vertices.
  ezDynamicArray<ezUInt32, ezAlignedAllocatorWrapper> m_Indices;

  /// Object space bounds of all vertices, used for sorting and for skipping hidden occluders.
  ezBoundingBox m_LocalBounds = ezBoundingBox::MakeInvalid();

  static ezMutex s_Mutex;
  static ezMap<ezString, ezSharedPtr<ezRasterizerObject>> s_Objects;
};
