#pragma once

#include <Foundation/Types/Status.h>
#include <RendererCore/AnimationSystem/EditableSkeleton.h>

struct ezMeshResourceDescriptor;
struct ezSkeletonResourceDescriptor;

/// Creates an initial ragdoll setup (collision shapes, joint types and limits) for a skeleton.
///
/// Shapes are fitted to the part of the mesh that a bone has the most influence on.
/// Bones that shouldn't be simulated on their own (shoulders, fingers, toes, twist bones and very small bones) don't get a shape,
/// instead their vertices are added to the closest parent bone.
///
/// Joint limits are guessed from the names of the bones. Knees and elbows only bend into one direction,
/// for which the model is expected to look along +X (after applying the root transform).
/// Bones with unknown names get a generic setup.
///
/// The result is meant to be a starting point that is then adjusted by hand.
class ezRagdollGenerator
{
public:
  /// Replaces the bone shapes and joint limits of all joints in ref_skeleton.
  ///
  /// Surfaces, collision layers and colliders that were imported from the mesh file are kept.
  /// Bones that have such colliders don't get an additional shape.
  /// In case of an error the skeleton is not modified.
  ///
  /// \param rootTransform The root transform that the skeleton resource is going to use.
  /// \param mesh The skinned mesh. Its bones are mapped to the joints by name.
  static ezStatus Generate(ezEditableSkeleton& ref_skeleton, const ezTransform& rootTransform, const ezMeshResourceDescriptor& mesh);
};
