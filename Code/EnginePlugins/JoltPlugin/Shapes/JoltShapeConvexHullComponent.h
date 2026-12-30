#pragma once

#include <JoltPlugin/Resources/JoltMeshResource.h>
#include <JoltPlugin/Shapes/JoltShapeComponent.h>

using ezJoltShapeConvexHullComponentManager = ezComponentManager<class ezJoltShapeConvexHullComponent, ezBlockStorageType::FreeList>;

/// Adds a Jolt convex hull shape to a Jolt actor.
///
/// A convex hull is a simple convex shape. It can be used for simulating dynamic rigid bodies.
/// Often the convex hull of a complex mesh is used to approximate the mesh and make it possible to use it as a dynamic actor.
class EZ_JOLTPLUGIN_DLL ezJoltShapeConvexHullComponent : public ezJoltShapeComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezJoltShapeConvexHullComponent, ezJoltShapeComponent, ezJoltShapeConvexHullComponentManager);

  //////////////////////////////////////////////////////////////////////////
  // ezComponent

public:
  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;

  //////////////////////////////////////////////////////////////////////////
  // ezJoltShapeComponent

protected:
  virtual void CreateShapes(ezDynamicArray<ezJoltSubShape>& out_Shapes, const ezTransform& rootTransform, float fDensity, const ezJoltMaterial* pMaterial) override;


  //////////////////////////////////////////////////////////////////////////
  // ezConvexShapeConvexComponent

public:
  ezJoltShapeConvexHullComponent();
  ~ezJoltShapeConvexHullComponent();

  virtual void ExtractGeometry(ezMsgExtractGeometry& ref_msg) const override;

  ezJoltMeshResourceHandle GetMesh() const { return m_hCollisionMesh; }

  /// Uses the convex hull of the given points as the shape, instead of a collision mesh.
  ///
  /// This is meant for shapes that are created by code. It has to be called before the actor is initialized.
  /// The hull is computed every time the shape is created, so prefer a collision mesh, if possible.
  /// The points are not serialized and they are not considered by ExtractGeometry().
  void SetCustomVertices(ezArrayPtr<const ezVec3> vertices);

protected:
  void OnUpdateLocalBounds(ezMsgUpdateLocalBounds& msg) const;

  ezJoltMeshResourceHandle m_hCollisionMesh;
  ezDynamicArray<ezVec3> m_CustomVertices;
};
