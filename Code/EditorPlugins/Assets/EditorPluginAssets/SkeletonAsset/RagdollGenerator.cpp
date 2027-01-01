#include <EditorPluginAssets/EditorPluginAssetsPCH.h>

#include <EditorPluginAssets/SkeletonAsset/RagdollGenerator.h>
#include <RendererCore/AnimationSystem/SkeletonResource.h>
#include <RendererCore/Meshes/MeshResourceDescriptor.h>

namespace
{
  enum class BoneType
  {
    Unknown,
    Hips,
    Spine,
    Neck,
    Head,
    Shoulder,
    UpperArm,
    LowerArm,
    Hand,
    UpperLeg,
    LowerLeg,
    Foot,
    Helper, ///< Twist bones and such
  };

  struct Bone
  {
    ezEditableSkeletonJoint* m_pJoint = nullptr;
    ezInt32 m_iParent = -1;
    ezInt32 m_iParentBody = -1; ///< The closest parent that is part of the ragdoll.
    BoneType m_Type = BoneType::Unknown;
    bool m_bIsBody = false;
    bool m_bBelowHandOrFoot = false;
    ezMat4 m_ModelTransform; ///< Rest pose in the space of the mesh file.
    ezTransform m_Limb;      ///< Rest pose as used by the physics engine (includes the root transform but no scale).
    ezDynamicArray<ezVec3> m_Vertices;
  };

  /// Limits for a joint. The 'hinge' is the axis around which the joint mostly bends.
  struct JointLimits
  {
    float m_fHingeCenter = 0.0f; ///< How far the center of the limit is rotated away from the rest pose.
    float m_fHingeHalfAngle = 30.0f;
    float m_fSideHalfAngle = 30.0f;
    float m_fTwistHalfAngle = 30.0f;
  };

  /// Splits a bone name into lower case words that are separated by spaces.
  ///
  /// Words end at separators, digits and case changes, so 'upper_arm.L', 'UpperArm_L' and 'LUpperArm' all contain 'upper arm'.
  void SplitIntoWords(ezStringView sName, ezStringBuilder& out_sWords)
  {
    auto IsLower = [](ezUInt32 c)
    { return c >= 'a' && c <= 'z'; };
    auto IsUpper = [](ezUInt32 c)
    { return c >= 'A' && c <= 'Z'; };
    auto IsDigit = [](ezUInt32 c)
    { return c >= '0' && c <= '9'; };

    out_sWords.Clear();
    ezUInt32 uiPrev = ' ';

    for (auto it = sName.GetIteratorFront(); it.IsValid();)
    {
      const ezUInt32 c = it.GetCharacter();
      ++it;
      const ezUInt32 uiNext = it.IsValid() ? it.GetCharacter() : ' ';

      const bool bIsSeparator = c < 128 && !IsLower(c) && !IsUpper(c) && !IsDigit(c);

      // the second condition splits 'LArm' into 'L' and 'Arm'
      if ((IsUpper(c) && IsLower(uiPrev)) || (IsUpper(c) && IsUpper(uiPrev) && IsLower(uiNext)) || IsDigit(c) != IsDigit(uiPrev))
        out_sWords.Append(" ");

      out_sWords.Append(bIsSeparator ? ezUInt32(' ') : c);
      uiPrev = c;
    }

    out_sWords.ToLower();

    // for names without any separator, such as 'leftarm'
    out_sWords.ReplaceAll("left", " left ");
    out_sWords.ReplaceAll("right", " right ");
  }

  BoneType DetermineBoneType(ezStringView sName, BoneType parentType)
  {
    ezStringBuilder sWords;
    SplitIntoWords(sName, sWords);

    // only accept whole words, otherwise 'Troll_Head' would be a 'roll' bone and 'Armor_Spine' an 'arm'
    auto Contains = [&sWords](std::initializer_list<const char*> words)
    {
      for (const char* szWord : words)
      {
        if (sWords.FindWholeWord(szWord, [](ezUInt32 c)
              { return c == ' '; }) != nullptr)
          return true;
      }
      return false;
    };

    if (Contains({"twist", "roll", "helper"}))
      return BoneType::Helper;

    if (Contains({"shoulder", "clavicle", "collarbone", "collar bone"}))
      return BoneType::Shoulder;

    if (Contains({"forearm", "fore arm", "lowerarm", "lower arm", "elbow"}))
      return BoneType::LowerArm;

    if (Contains({"hand", "wrist"}))
      return BoneType::Hand;

    if (Contains({"arm", "upperarm", "upper arm"}))
      return parentType == BoneType::UpperArm ? BoneType::LowerArm : BoneType::UpperArm;

    if (Contains({"foot", "ankle"}))
      return BoneType::Foot;

    if (Contains({"thigh", "upperleg", "upper leg", "upleg", "up leg"}))
      return BoneType::UpperLeg;

    if (Contains({"shin", "calf", "lowerleg", "lower leg", "knee"}))
      return BoneType::LowerLeg;

    if (Contains({"leg"}))
      return parentType == BoneType::UpperLeg ? BoneType::LowerLeg : BoneType::UpperLeg;

    if (Contains({"hip", "hips", "pelvis"}))
      return BoneType::Hips;

    if (Contains({"spine", "chest", "torso", "belly", "waist", "abdomen"}))
      return BoneType::Spine;

    if (Contains({"neck"}))
      return BoneType::Neck;

    if (Contains({"head"}))
      return BoneType::Head;

    return BoneType::Unknown;
  }

  JointLimits GetJointLimits(BoneType type)
  {
    switch (type)
    {
      case BoneType::Spine:
        return {0.0f, 20.0f, 10.0f, 20.0f};
      case BoneType::Neck:
        return {0.0f, 20.0f, 20.0f, 30.0f};
      case BoneType::Head:
        return {0.0f, 30.0f, 25.0f, 30.0f};
      case BoneType::UpperArm:
        return {0.0f, 100.0f, 100.0f, 45.0f};
      case BoneType::LowerArm:
        return {70.0f, 75.0f, 10.0f, 30.0f};
      case BoneType::Hand:
        return {0.0f, 40.0f, 30.0f, 30.0f};
      case BoneType::UpperLeg:
        return {35.0f, 70.0f, 30.0f, 30.0f};
      case BoneType::LowerLeg:
        return {65.0f, 70.0f, 5.0f, 10.0f};
      case BoneType::Foot:
        return {0.0f, 35.0f, 20.0f, 15.0f};

      default:
        return {};
    }
  }

  void GatherBones(ezEditableSkeletonJoint* pJoint, ezInt32 iParent, ezDynamicArray<Bone>& ref_bones)
  {
    const ezInt32 iThis = static_cast<ezInt32>(ref_bones.GetCount());

    {
      Bone& bone = ref_bones.ExpandAndGetRef();
      bone.m_pJoint = pJoint;
      bone.m_iParent = iParent;
      bone.m_ModelTransform = pJoint->m_LocalTransform.GetAsMat4();

      if (iParent >= 0)
      {
        const Bone& parent = ref_bones[iParent];
        bone.m_ModelTransform = parent.m_ModelTransform * bone.m_ModelTransform;
        bone.m_bBelowHandOrFoot = parent.m_bBelowHandOrFoot || parent.m_Type == BoneType::Hand || parent.m_Type == BoneType::Foot;
        bone.m_Type = DetermineBoneType(pJoint->GetName(), parent.m_Type);

        // e.g. 'Mesh.UpperLeg' or 'Hand_Index1'
        if (bone.m_bBelowHandOrFoot)
          bone.m_Type = BoneType::Unknown;
      }
      else
      {
        bone.m_Type = DetermineBoneType(pJoint->GetName(), BoneType::Unknown);
      }
    }

    for (ezEditableSkeletonJoint* pChild : pJoint->m_Children)
    {
      GatherBones(pChild, iThis, ref_bones);
    }
  }

  /// Assigns every vertex to the bone that has the most influence on it. The positions already include the root transform.
  ///
  /// Where the dominant bone changes along a triangle edge, the point at which both bones have equal influence is added to both of them.
  /// Otherwise the shapes of neighboring bones would have gaps between them, that are as large as the triangles of the mesh.
  /// Between a bone and its direct parent these points never extend a shape beyond the joint that connects the two.
  bool AssignVertices(const ezMeshResourceDescriptor& mesh, const ezTransform& rootTransform, const ezQuat& qBoneDir, ezDynamicArray<Bone>& ref_bones)
  {
    const auto& mb = mesh.MeshBufferDesc();

    if (!mb.GetVertexStreamConfig().HasBoneIndices() || !mb.GetVertexStreamConfig().HasBoneWeights())
      return false;

    struct MeshBone
    {
      ezInt32 m_iBone = -1;
      ezMat4 m_MeshToModel = ezMat4::MakeIdentity();
    };

    ezDynamicArray<MeshBone> meshBones;
    meshBones.SetCount(mesh.m_Bones.GetCount());

    for (auto it : mesh.m_Bones)
    {
      for (ezUInt32 b = 0; b < ref_bones.GetCount(); ++b)
      {
        if (ref_bones[b].m_pJoint->m_sName == it.Key())
        {
          MeshBone& meshBone = meshBones[it.Value().m_uiBoneIndex];
          meshBone.m_iBone = static_cast<ezInt32>(b);
          meshBone.m_MeshToModel = ref_bones[b].m_ModelTransform * it.Value().m_GlobalInverseRestPoseMatrix;
          break;
        }
      }
    }

    bool bAnyVertex = false;

    // the index of the mesh bone with the most influence, or -1
    ezDynamicArray<ezInt32> dominantBone;
    dominantBone.SetCount(mb.GetVertexCount(), -1);

    for (ezUInt32 v = 0; v < mb.GetVertexCount(); ++v)
    {
      const ezVec4 vWeights = mb.GetBoneWeights(v);
      const ezVec4U16 vIndices = mb.GetBoneIndices(v);

      ezUInt32 uiBest = 0;
      for (ezUInt32 i = 1; i < 4; ++i)
      {
        if (vWeights.GetData()[i] > vWeights.GetData()[uiBest])
          uiBest = i;
      }

      const ezUInt32 uiMeshBone = vIndices.GetData()[uiBest];
      if (vWeights.GetData()[uiBest] <= 0.0f || uiMeshBone >= meshBones.GetCount() || meshBones[uiMeshBone].m_iBone < 0)
        continue;

      const MeshBone& meshBone = meshBones[uiMeshBone];
      ref_bones[meshBone.m_iBone].m_Vertices.PushBack(rootTransform * (meshBone.m_MeshToModel * mb.GetPosition(v)));
      dominantBone[v] = static_cast<ezInt32>(uiMeshBone);
      bAnyVertex = true;
    }

    if (mb.GetTopology() != ezGALPrimitiveTopology::Triangles)
      return bAnyVertex;

    const ezUInt8* pIndices = mb.HasIndexBuffer() ? mb.GetIndexBufferData().GetPtr() : nullptr;

    auto GetVertexIndex = [&](ezUInt32 i) -> ezUInt32
    {
      if (pIndices == nullptr)
        return i;

      return mb.Uses32BitIndices() ? reinterpret_cast<const ezUInt32*>(pIndices)[i] : reinterpret_cast<const ezUInt16*>(pIndices)[i];
    };

    auto GetWeight = [&](ezUInt32 uiVertex, ezInt32 iMeshBone) -> float
    {
      const ezVec4 vWeights = mb.GetBoneWeights(uiVertex);
      const ezVec4U16 vIndices = mb.GetBoneIndices(uiVertex);

      float fWeight = 0.0f;
      for (ezUInt32 i = 0; i < 4; ++i)
      {
        if (vIndices.GetData()[i] == iMeshBone)
          fWeight += vWeights.GetData()[i];
      }
      return fWeight;
    };

    auto AddBorderPoint = [&](ezInt32 iBone, ezInt32 iOtherBone, ezVec3 vPos)
    {
      Bone& bone = ref_bones[iBone];
      const Bone& other = ref_bones[iOtherBone];
      const ezVec3 vBoneDir = bone.m_Limb.m_qRotation * qBoneDir * ezVec3::MakeAxisX();

      if (bone.m_iParent == iOtherBone)
      {
        // don't reach into the parent
        vPos -= vBoneDir * ezMath::Min(0.0f, vBoneDir.Dot(vPos - bone.m_Limb.m_vPosition));
      }
      else if (other.m_iParent == iBone && vBoneDir.Dot(other.m_Limb.m_vPosition - bone.m_Limb.m_vPosition) > 0.01f)
      {
        // don't reach into the child, unless it isn't at the end of this bone (e.g. the legs below the hips)
        vPos -= vBoneDir * ezMath::Max(0.0f, vBoneDir.Dot(vPos - other.m_Limb.m_vPosition));
      }

      bone.m_Vertices.PushBack(vPos);
    };

    for (ezUInt32 t = 0; t < mb.GetPrimitiveCount(); ++t)
    {
      for (ezUInt32 e = 0; e < 3; ++e)
      {
        const ezUInt32 v0 = GetVertexIndex(t * 3 + e);
        const ezUInt32 v1 = GetVertexIndex(t * 3 + (e + 1) % 3);
        const ezInt32 iBone0 = dominantBone[v0];
        const ezInt32 iBone1 = dominantBone[v1];

        if (iBone0 < 0 || iBone1 < 0 || iBone0 == iBone1)
          continue;

        // how much more influence the dominant bone has than the other one, at both ends of the edge
        const float fDiff0 = ezMath::Max(0.0f, GetWeight(v0, iBone0) - GetWeight(v0, iBone1));
        const float fDiff1 = ezMath::Max(0.0f, GetWeight(v1, iBone1) - GetWeight(v1, iBone0));
        const float fSum = fDiff0 + fDiff1;
        const float fLerp = fSum > 0.0f ? fDiff0 / fSum : 0.5f;

        const ezVec3 vPos0 = meshBones[iBone0].m_MeshToModel * mb.GetPosition(v0);
        const ezVec3 vPos1 = meshBones[iBone1].m_MeshToModel * mb.GetPosition(v1);
        const ezVec3 vBorder = rootTransform * ezMath::Lerp(vPos0, vPos1, fLerp);

        AddBorderPoint(meshBones[iBone0].m_iBone, meshBones[iBone1].m_iBone, vBorder);
        AddBorderPoint(meshBones[iBone1].m_iBone, meshBones[iBone0].m_iBone, vBorder);
      }
    }

    return bAnyVertex;
  }

  ezBoundingBox ComputeBounds(ezArrayPtr<const ezVec3> vertices, const ezQuat& qRotation)
  {
    const ezQuat qInv = qRotation.GetInverse();

    ezBoundingBox bounds = ezBoundingBox::MakeInvalid();
    for (const ezVec3& v : vertices)
      bounds.ExpandToInclude(qInv * v);

    return bounds;
  }

  /// Decides which bones become part of the ragdoll and passes the vertices of all others on to their parent.
  void SelectBodies(ezDynamicArray<Bone>& ref_bones)
  {
    ezBoundingBox meshBounds = ezBoundingBox::MakeInvalid();
    for (const Bone& bone : ref_bones)
    {
      if (!bone.m_Vertices.IsEmpty())
        meshBounds.ExpandToInclude(ComputeBounds(bone.m_Vertices, ezQuat::MakeIdentity()));
    }

    const ezVec3 vMeshExtents = meshBounds.GetExtents();
    const float fMinSize = ezMath::Max(vMeshExtents.x, vMeshExtents.y, vMeshExtents.z) * 0.05f;

    // children always come after their parent
    for (ezUInt32 b = ref_bones.GetCount(); b-- > 0;)
    {
      Bone& bone = ref_bones[b];

      if (!bone.m_pJoint->m_BoneColliders.IsEmpty())
      {
        bone.m_bIsBody = true;
        continue;
      }

      if (bone.m_Vertices.IsEmpty())
        continue;

      const ezVec3 vExtents = ComputeBounds(bone.m_Vertices, bone.m_Limb.m_qRotation).GetExtents();
      const bool bTooSmall = ezMath::Max(vExtents.x, vExtents.y, vExtents.z) < fMinSize;

      bone.m_bIsBody = !bTooSmall && !bone.m_bBelowHandOrFoot && bone.m_Type != BoneType::Shoulder && bone.m_Type != BoneType::Helper;

      if (!bone.m_bIsBody && bone.m_iParent >= 0)
      {
        ref_bones[bone.m_iParent].m_Vertices.PushBackRange(bone.m_Vertices);
        bone.m_Vertices.Clear();
      }
    }

    for (Bone& bone : ref_bones)
    {
      bone.m_iParentBody = bone.m_iParent;

      while (bone.m_iParentBody >= 0 && !ref_bones[bone.m_iParentBody].m_bIsBody)
        bone.m_iParentBody = ref_bones[bone.m_iParentBody].m_iParent;
    }
  }

  void CreateShape(Bone& ref_bone, const ezQuat& qBoneDir)
  {
    ezQuat qShape = ref_bone.m_Limb.m_qRotation * qBoneDir;
    ezBoundingBox bounds = ComputeBounds(ref_bone.m_Vertices, qShape);

    auto GetVolume = [](const ezBoundingBox& b)
    { return b.GetExtents().x * b.GetExtents().y * b.GetExtents().z; };

    const bool bIsLimb = ref_bone.m_Type == BoneType::UpperArm || ref_bone.m_Type == BoneType::LowerArm || ref_bone.m_Type == BoneType::UpperLeg || ref_bone.m_Type == BoneType::LowerLeg || ref_bone.m_Type == BoneType::Neck;

    if (!bIsLimb)
    {
      // some bones don't point along the body part, for example in feet, so check whether another rotation fits significantly better
      const ezQuat qAligned = qShape;
      float fBestVolume = GetVolume(bounds) * 0.85f;

      for (ezInt32 iAngle = -45; iAngle <= 45; iAngle += 5)
      {
        for (const ezVec3& vAxis : {ezVec3::MakeAxisY(), ezVec3::MakeAxisZ()})
        {
          const ezQuat qCandidate = qAligned * ezQuat::MakeFromAxisAndAngle(vAxis, ezAngle::MakeFromDegree((float)iAngle));
          const ezBoundingBox candidate = ComputeBounds(ref_bone.m_Vertices, qCandidate);

          if (GetVolume(candidate) < fBestVolume)
          {
            fBestVolume = GetVolume(candidate);
            bounds = candidate;
            qShape = qCandidate;
          }
        }
      }
    }

    const ezVec3 vExtents = bounds.GetExtents().CompMax(ezVec3(0.01f));
    const float fMaxSide = ezMath::Max(vExtents.y, vExtents.z);
    const float fMinSide = ezMath::Min(vExtents.y, vExtents.z);
    const float fMaxExtent = ezMath::Max(fMaxSide, vExtents.x);
    const float fMinExtent = ezMath::Min(fMinSide, vExtents.x);

    auto& shape = ref_bone.m_pJoint->m_BoneShapes.ExpandAndGetRef();

    // the average of the half extents, since limbs are rarely round
    const float fRadius = (vExtents.y + vExtents.z) * 0.25f;

    if ((bIsLimb && vExtents.x > fRadius * 2.0f) || (ref_bone.m_Type == BoneType::Unknown && vExtents.x > fMaxSide * 1.5f && fMaxSide < fMinSide * 1.5f))
    {
      shape.m_Geometry = ezSkeletonJointGeometryType::Capsule;
      shape.m_fLength = vExtents.x - fRadius * 2.0f;
      shape.m_fWidth = fRadius;
      shape.m_fThickness = fRadius;
    }
    else if ((ref_bone.m_Type == BoneType::Head || ref_bone.m_Type == BoneType::Unknown) && fMaxExtent < fMinExtent * 1.5f)
    {
      const float fSphereRadius = (vExtents.x + vExtents.y + vExtents.z) / 6.0f;

      shape.m_Geometry = ezSkeletonJointGeometryType::Sphere;
      shape.m_fLength = fSphereRadius;
      shape.m_fWidth = fSphereRadius;
      shape.m_fThickness = fSphereRadius;
    }
    else
    {
      shape.m_Geometry = ezSkeletonJointGeometryType::Box;
      shape.m_fLength = vExtents.x;
      shape.m_fWidth = vExtents.y;
      shape.m_fThickness = vExtents.z;
    }

    // same limits as in the UI
    shape.m_fLength = ezMath::Clamp(shape.m_fLength, 0.01f, 10.0f);
    shape.m_fWidth = ezMath::Clamp(shape.m_fWidth, 0.01f, 10.0f);
    shape.m_fThickness = ezMath::Clamp(shape.m_fThickness, 0.01f, 10.0f);

    // shapes are stored relative to the main direction of the bone
    const ezQuat qToBone = (ref_bone.m_Limb.m_qRotation * qBoneDir).GetInverse();
    shape.m_qRotation = qToBone * qShape;
    shape.m_vOffset = qToBone * (qShape * bounds.GetCenter() - ref_bone.m_Limb.m_vPosition);

    // boxes and capsules start at their position and extend along the bone direction, independent of their own rotation
    if (shape.m_Geometry != ezSkeletonJointGeometryType::Sphere)
      shape.m_vOffset.x -= shape.m_fLength * 0.5f;
  }

  void CreateJoint(Bone& ref_bone, const Bone& parent, const ezQuat& qBoneDir)
  {
    const JointLimits limits = GetJointLimits(ref_bone.m_Type);

    const ezQuat qRest = ref_bone.m_Limb.m_qRotation;
    const ezVec3 vTwistAxis = qRest * ezVec3::MakeAxisY(); // the ragdoll always uses Y as the twist axis
    const ezVec3 vBoneDir = qRest * qBoneDir * ezVec3::MakeAxisX();
    const ezVec3 vParentDir = parent.m_Limb.m_qRotation * qBoneDir * ezVec3::MakeAxisX();

    // Rotating the bone around this axis (by a positive angle) bends the joint into its natural direction.
    // Knees bend backwards, everything else bends forwards.
    const ezVec3 vBendDir = ref_bone.m_Type == BoneType::LowerLeg ? ezVec3(-1, 0, 0) : ezVec3(1, 0, 0);
    ezVec3 vHinge = vBoneDir.CrossRH(vBendDir);

    if (ref_bone.m_Type == BoneType::LowerLeg || ref_bone.m_Type == BoneType::LowerArm)
    {
      // If the joint is already clearly bent in the rest pose, it can only bend further into that direction. This is common for animals.
      // Arms are often modeled with a slight sideways bend, which must not be mistaken for that.
      const float fMinRestBend = ref_bone.m_Type == BoneType::LowerArm ? 45.0f : 20.0f;
      const ezVec3 vRestHinge = vParentDir.CrossRH(vBoneDir);

      if (vRestHinge.GetLength() > ezMath::Sin(ezAngle::MakeFromDegree(fMinRestBend)))
        vHinge = vRestHinge;
    }

    // the hinge has to be orthogonal to the twist axis
    vHinge -= vTwistAxis * vTwistAxis.Dot(vHinge);

    if (vHinge.GetLength() < 0.1f)
      vHinge = qRest * ezVec3::MakeAxisX();

    vHinge.Normalize();

    // SwingLimitY limits the rotation around the X axis of the joint. Therefore twist the joint such that its X axis is the hinge.
    // This also twists the rest pose relative to the joint, which has to be compensated with the center of the twist limit.
    const ezVec3 vLocalHinge = qRest.GetInverse() * vHinge;
    ezAngle twist = ezMath::ATan2(-vLocalHinge.z, vLocalHinge.x);

    // if the joint can bend roughly equally into all directions, the hinge axis doesn't matter
    if (limits.m_fHingeCenter == 0.0f && ezMath::Abs(limits.m_fHingeHalfAngle - limits.m_fSideHalfAngle) <= 10.0f)
      twist = ezAngle();

    // the limits are symmetric, so the axis may also point into the opposite direction
    if (twist > ezAngle::MakeFromDegree(90))
      twist -= ezAngle::MakeFromDegree(180);
    if (twist < ezAngle::MakeFromDegree(-90))
      twist += ezAngle::MakeFromDegree(180);

    const ezQuat qLimit = ezQuat::MakeFromAxisAndAngle(vHinge, ezAngle::MakeFromDegree(limits.m_fHingeCenter)) * qRest * ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisY(), twist);

    ezEditableSkeletonJoint& joint = *ref_bone.m_pJoint;
    joint.m_JointType = ezSkeletonJointType::SwingTwist;
    joint.m_qLocalJointRotation = parent.m_Limb.m_qRotation.GetInverse() * qLimit;
    joint.m_qLocalJointRotation.Normalize();
    joint.m_SwingLimitY = ezAngle::MakeFromDegree(limits.m_fHingeHalfAngle);
    joint.m_SwingLimitZ = ezAngle::MakeFromDegree(limits.m_fSideHalfAngle);
    joint.m_TwistLimitHalfAngle = ezAngle::MakeFromDegree(limits.m_fTwistHalfAngle);
    joint.m_TwistLimitCenterAngle = -twist;
    joint.m_fStiffness = 10.0f;
  }
} // namespace

ezStatus ezRagdollGenerator::Generate(ezEditableSkeleton& ref_skeleton, const ezTransform& rootTransform, const ezMeshResourceDescriptor& mesh)
{
  ezDynamicArray<Bone> bones;
  for (ezEditableSkeletonJoint* pJoint : ref_skeleton.m_Children)
  {
    GatherBones(pJoint, -1, bones);
  }

  if (bones.IsEmpty())
    return ezStatus("The skeleton has no bones. Transform the asset first.");

  for (Bone& bone : bones)
  {
    ezMat4 mFullTransform;
    ezQuat qRotation;
    ezMsgAnimationPoseUpdated::ComputeFullBoneTransform(rootTransform.GetAsMat4(), bone.m_ModelTransform, mFullTransform, qRotation);
    bone.m_Limb = ezTransform(mFullTransform.GetTranslationVector(), qRotation);
  }

  const ezQuat qBoneDir = ezBasisAxis::GetBasisRotation(ezBasisAxis::PositiveX, ref_skeleton.m_BoneDirection);

  if (!AssignVertices(mesh, rootTransform, qBoneDir, bones))
    return ezStatus("The source file of the skeleton contains no mesh that is skinned to its bones.");

  SelectBodies(bones);

  ezUInt32 uiNumRoots = 0;
  for (const Bone& bone : bones)
  {
    if (bone.m_bIsBody && bone.m_iParentBody < 0)
      ++uiNumRoots;
  }

  // has to be checked before any joint is modified
  if (uiNumRoots == 0)
    return ezStatus("No bone is large enough to be used for a ragdoll.");

  for (Bone& bone : bones)
  {
    ezEditableSkeletonJoint& joint = *bone.m_pJoint;
    joint.m_BoneShapes.Clear();
    joint.m_JointType = ezSkeletonJointType::None;
    joint.m_qLocalJointRotation = ezQuat::MakeIdentity();

    if (!bone.m_bIsBody)
      continue;

    if (joint.m_BoneColliders.IsEmpty())
      CreateShape(bone, qBoneDir);

    if (bone.m_iParentBody >= 0)
      CreateJoint(bone, bones[bone.m_iParentBody], qBoneDir);
  }

  if (uiNumRoots > 1)
    ezLog::Warning("The ragdoll consists of {} separate parts, because their common parent bone has no shape.", uiNumRoots);

  if (ref_skeleton.m_BoneDirection != ezBasisAxis::PositiveY && ref_skeleton.m_BoneDirection != ezBasisAxis::NegativeY)
    ezLog::Warning("Ragdoll joints always twist around the Y axis of a bone, but the bones of this skeleton point into a different direction. The joint limits have to be adjusted manually.");

  return ezStatus(EZ_SUCCESS);
}
