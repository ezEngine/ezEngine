#pragma once

#include <RendererCore/RendererCoreDLL.h>

#include <Foundation/Reflection/Reflection.h>
#include <Foundation/Strings/HashedString.h>
#include <Foundation/Types/VariantTypeRegistry.h>
#include <RendererCore/AnimationSystem/Declarations.h>
#include <RendererCore/Declarations.h>

class ezSkeletonBuilder;
class ezSkeleton;

namespace ozz::animation
{
  class Skeleton;

  namespace offline
  {
    struct RawSkeleton;
  }
} // namespace ozz::animation

EZ_DECLARE_REFLECTABLE_TYPE(EZ_RENDERERCORE_DLL, ezSkeletonJointGeometryType);

/// Describes the collision geometry shape for a bone.
///
/// Used during skeleton editing to define physics collision shapes for bones.
/// The shape can be a box, capsule, or sphere. If m_fLength is 0, it automatically
/// uses the distance from the parent joint to this joint.
struct EZ_RENDERERCORE_DLL ezEditableSkeletonBoneShape : public ezReflectedClass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezEditableSkeletonBoneShape, ezReflectedClass);

  ezEnum<ezSkeletonJointGeometryType> m_Geometry;

  ezVec3 m_vOffset = ezVec3::MakeZero();
  ezQuat m_qRotation = ezQuat::MakeIdentity();

  float m_fLength = 0;    ///< Box, Capsule; 0 means parent joint to this joint (auto mode)
  float m_fWidth = 0;     ///< Box
  float m_fThickness = 0; ///< Sphere radius, Capsule radius
};

/// The type of a collider that was imported from a mesh file.
struct ezSkeletonColliderType
{
  using StorageType = ezUInt8;

  enum Enum
  {
    ConvexMesh,
    Box,
    Sphere,
    Capsule,

    Default = ConvexMesh
  };
};

EZ_DECLARE_REFLECTABLE_TYPE(EZ_RENDERERCORE_DLL, ezSkeletonColliderType);

/// Defines a collider for a bone that was imported from a mesh file.
///
/// Convex meshes store the vertex positions and triangle indices.
/// All other types only store the shape that was fitted to the mesh, see FitShape().
/// All positions are in the space of the mesh file, not relative to the bone.
struct EZ_RENDERERCORE_DLL ezEditableSkeletonBoneCollider : public ezReflectedClass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezEditableSkeletonBoneCollider, ezReflectedClass);

  /// Computes the box, sphere or capsule that encloses the given mesh. Must not be called for convex meshes.
  ///
  /// The mesh is expected to already have the desired shape, this does not search for the best approximation of arbitrary meshes.
  /// The orientation is determined from the geometry, so it doesn't matter whether the mesh was modeled axis aligned:
  /// boxes are aligned with their largest triangles and capsules with the direction in which the mesh is the longest.
  ///
  /// Fails if there are no vertices or if the mesh has no size.
  ezResult FitShape(ezSkeletonColliderType::Enum type, ezArrayPtr<const ezVec3> positions, ezArrayPtr<const ezUInt32> triangleIndices);

  ezString m_sIdentifier;
  ezEnum<ezSkeletonColliderType> m_Type;

  ezDynamicArray<ezVec3> m_VertexPositions;         ///< Convex mesh only
  ezDynamicArray<ezUInt8> m_TriangleIndices;        ///< Convex mesh only

  ezVec3 m_vShapeCenter = ezVec3::MakeZero();       ///< Box, Sphere, Capsule
  ezQuat m_qShapeRotation = ezQuat::MakeIdentity(); ///< Box, Capsule (extends along X)
  ezVec3 m_vShapeHalfExtents = ezVec3::MakeZero();  ///< Box; Sphere: radius in X; Capsule: half length (without caps) in X, radius in Y
};

/// Represents a single joint in an editable skeleton.
///
/// Used during skeleton editing and import. Contains the joint's transform, collision shapes,
/// physics properties like joint limits and stiffness, and references to child joints.
/// This is the editable representation which gets converted to the runtime ezSkeletonJoint.
class EZ_RENDERERCORE_DLL ezEditableSkeletonJoint : public ezReflectedClass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezEditableSkeletonJoint, ezReflectedClass);

public:
  ezEditableSkeletonJoint();
  ~ezEditableSkeletonJoint();

  const char* GetName() const;
  void SetName(const char* szSz);

  void ClearJoints();

  /// Copies the properties for geometry, physics, and collision from another joint.
  ///
  /// Does NOT copy the name, the transform or the children.
  void CopyPropertiesFrom(const ezEditableSkeletonJoint* pJoint);

  ezHashedString m_sName;
  ezTransform m_LocalTransform = ezTransform::MakeIdentity();

  ezEnum<ezSkeletonJointType> m_JointType;

  float m_fStiffness = 0.0f;

  ezAngle m_TwistLimitHalfAngle;
  ezAngle m_TwistLimitCenterAngle;
  ezAngle m_SwingLimitY;
  ezAngle m_SwingLimitZ;

  ezVec3 m_vGizmoOffsetPositionRO = ezVec3::MakeZero();
  ezQuat m_qGizmoOffsetRotationRO = ezQuat::MakeIdentity();

  ezQuat m_qLocalJointRotation = ezQuat::MakeIdentity();

  ezHybridArray<ezEditableSkeletonJoint*, 4> m_Children;
  ezHybridArray<ezEditableSkeletonBoneShape, 1> m_BoneShapes;
  ezDynamicArray<ezEditableSkeletonBoneCollider> m_BoneColliders;

  bool m_bOverrideSurface = false;
  bool m_bOverrideCollisionLayer = false;
  ezString m_sSurfaceOverride;
  ezUInt8 m_uiCollisionLayerOverride;
};

/// Editable representation of a skeleton used in the editor and import pipeline.
///
/// Contains the full hierarchy of joints with all their properties. Used for skeleton editing,
/// mesh import, and for generating the runtime skeleton resource.
/// Can convert itself into ezSkeletonResourceDescriptor and ozz::animation::Skeleton formats.
class EZ_RENDERERCORE_DLL ezEditableSkeleton : public ezReflectedClass
{
  EZ_ADD_DYNAMIC_REFLECTION(ezEditableSkeleton, ezReflectedClass);

public:
  ezEditableSkeleton();
  ~ezEditableSkeleton();

  void ClearJoints();

  /// Fills the given resource descriptor with data from this editable skeleton.
  void FillResourceDescriptor(ezSkeletonResourceDescriptor& ref_desc) const;

  /// Generates a raw ozz skeleton, which can then be compiled to the final ozz format.
  void GenerateRawOzzSkeleton(ozz::animation::offline::RawSkeleton& out_skeleton) const;

  /// Generates a fully compiled ozz skeleton directly.
  void GenerateOzzSkeleton(ozz::animation::Skeleton& out_skeleton) const;

  void CreateJointsRecursive(ezSkeletonBuilder& ref_sb, ezSkeletonResourceDescriptor& ref_desc, const ezEditableSkeletonJoint* pParentJoint, const ezEditableSkeletonJoint* pThisJoint, ezUInt16 uiThisJointIdx, const ezQuat& qParentAccuRot, const ezMat4& mRootTransform) const;

  ezString m_sSourceFile;
  ezString m_sPreviewMesh;

  ezString m_sSurfaceFile;
  ezUInt8 m_uiCollisionLayer = 0;

  float m_fUniformScaling = 1.0f;
  float m_fMaxImpulse = 100.0f;

  ezEnum<ezMeshImportTransform> m_ImportTransform;
  ezEnum<ezBasisAxis> m_RightDir = ezBasisAxis::NegativeX;
  ezEnum<ezBasisAxis> m_UpDir = ezBasisAxis::PositiveY;
  bool m_bFlipForwardDir = false;
  ezEnum<ezBasisAxis> m_BoneDirection;

  ezHybridArray<ezEditableSkeletonJoint*, 4> m_Children;

  // used for motion extraction
  ezString m_sLeftFootJoint;
  ezString m_sRightFootJoint;
};

/// Represents a bone that is exposed for external use, typically for attachments.
///
/// Used to define attachment points on a skeleton where other objects can be attached.
/// Stores the bone name, parent bone, and the transform relative to the parent.
struct EZ_RENDERERCORE_DLL ezExposedBone
{
  ezString m_sName;
  ezString m_sParent;
  ezTransform m_Transform;
  // when adding new values, the hash function below has to be adjusted
};

EZ_DECLARE_CUSTOM_VARIANT_TYPE(ezExposedBone);

EZ_RENDERERCORE_DLL void operator<<(ezStreamWriter& inout_stream, const ezExposedBone& bone);
EZ_RENDERERCORE_DLL void operator>>(ezStreamReader& inout_stream, ezExposedBone& ref_bone);
EZ_RENDERERCORE_DLL bool operator==(const ezExposedBone& lhs, const ezExposedBone& rhs);

template <>
struct ezHashHelper<ezExposedBone>
{
  EZ_ALWAYS_INLINE static ezUInt32 Hash(const ezExposedBone& value)
  {
    return ezHashingUtils::xxHash32String(value.m_sName) + ezHashingUtils::xxHash32String(value.m_sParent) + ezHashingUtils::xxHash32(&value.m_Transform, sizeof(ezTransform));
  }

  EZ_ALWAYS_INLINE static bool Equal(const ezExposedBone& a, const ezExposedBone& b) { return a == b; }
};

EZ_DECLARE_REFLECTABLE_TYPE(EZ_RENDERERCORE_DLL, ezExposedBone);
