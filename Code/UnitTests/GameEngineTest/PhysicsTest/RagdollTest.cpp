#include <GameEngineTest/GameEngineTestPCH.h>

#include "RagdollTest.h"

#ifdef BUILDSYSTEM_ENABLE_JOLT_SUPPORT

#  include <Core/Interfaces/PhysicsWorldModule.h>
#  include <JoltPlugin/Components/JoltHitboxComponent.h>
#  include <JoltPlugin/Components/JoltRagdollComponent.h>
#  include <RendererCore/AnimationSystem/SkeletonBuilder.h>
#  include <RendererCore/AnimationSystem/SkeletonComponent.h>
#  include <RendererCore/AnimationSystem/SkeletonResource.h>

using ezRagdollTestPoseComponentManager = ezComponentManager<class ezRagdollTestPoseComponent, ezBlockStorageType::Compact>;

/// Stores the last pose that a ragdoll sent.
class ezRagdollTestPoseComponent : public ezComponent
{
  EZ_DECLARE_COMPONENT_TYPE(ezRagdollTestPoseComponent, ezComponent, ezRagdollTestPoseComponentManager);

public:
  void OnAnimationPoseUpdated(ezMsgAnimationPoseUpdated& ref_msg) { m_ModelTransforms = ref_msg.m_ModelTransforms; }

  ezDynamicArray<ezMat4> m_ModelTransforms;
};

// clang-format off
EZ_BEGIN_COMPONENT_TYPE(ezRagdollTestPoseComponent, 1, ezComponentMode::Static)
{
  EZ_BEGIN_MESSAGEHANDLERS
  {
    EZ_MESSAGE_HANDLER(ezMsgAnimationPoseUpdated, OnAnimationPoseUpdated),
  }
  EZ_END_MESSAGEHANDLERS;
}
EZ_END_COMPONENT_TYPE
// clang-format on

namespace RagdollTestDetail
{
  struct Config
  {
    const char* m_szName = "";
    ezSkeletonJointGeometryType::Enum m_GeometryType = ezSkeletonJointGeometryType::ConvexMesh;
    bool m_bAnimatedPose = false;
    bool m_bHitbox = false;                                    ///< Test ezJoltHitboxComponent instead of ezJoltRagdollComponent.
    ezTransform m_RootTransform = ezTransform::MakeIdentity(); ///< Root transform of the skeleton, contains mirroring for most imported meshes.
    ezVec3 m_vBoneScale = ezVec3(1);                           ///< Scale of the bone in the rest pose.
    float m_fObjectScale = 1.0f;
    ezVec3 m_vHalfExtents = ezVec3(0.25f, 0.1f, 0.15f);
  };

  // The shape is not symmetric to the bone or the origin.
  // For convex meshes this is the shape in the rest pose, in the local space of the game object. For boxes it is relative to the bone.
  static const ezVec3 s_vShapeCenter(0.75f, 0.2f, 1.6f);

  static ezTransform WithoutScale(const ezMat4& mTransform)
  {
    ezQuat qRotation;
    qRotation.ReconstructFromMat4(mTransform);
    return ezTransform(mTransform.GetTranslationVector(), qRotation);
  }

  static void TestShapePlacement(const Config& cfg)
  {
    EZ_TEST_BLOCK(ezTestBlock::Enabled, cfg.m_szName)
    {
      const ezMat4 mRoot = cfg.m_RootTransform.GetAsMat4();
      const ezMat4 mInvRoot = mRoot.GetInverse();

      const ezTransform tParentLocal = ezTransform::Make(ezVec3(0, 0, 0.5f));
      const ezTransform tBoneLocal(ezVec3(0.1f, 0.0f, 0.5f), ezQuat::MakeFromAxisAndAngle(ezVec3(1, 0, 0), ezAngle::MakeFromDegree(30)), cfg.m_vBoneScale);
      ezTransform tBoneLocalAnimated = tBoneLocal;
      tBoneLocalAnimated.m_vPosition += ezVec3(0.0f, 0.3f, 0.2f);
      tBoneLocalAnimated.m_qRotation = ezQuat::MakeFromAxisAndAngle(ezVec3(0, 0, 1), ezAngle::MakeFromDegree(70)) * tBoneLocal.m_qRotation;

      const ezMat4 mRestPose = tParentLocal.GetAsMat4() * tBoneLocal.GetAsMat4();
      const ezMat4 mAnimatedPose = tParentLocal.GetAsMat4() * tBoneLocalAnimated.GetAsMat4();

      // both include the root transform
      const ezTransform tRest = WithoutScale(mRoot * mRestPose);
      const ezTransform tCurrent = cfg.m_bAnimatedPose ? WithoutScale(mRoot * mAnimatedPose) : tRest;

      ezSkeletonResourceDescriptor desc;
      desc.m_RootTransform = cfg.m_RootTransform;
      {
        ezSkeletonBuilder sb;
        const ezUInt16 uiParent = sb.AddJoint("Parent", tParentLocal);
        const ezUInt16 uiBone = sb.AddJoint("Bone", tBoneLocal, uiParent);
        sb.BuildSkeleton(desc.m_Skeleton);
        desc.m_Skeleton.m_BoneDirection = ezBasisAxis::PositiveX;

        auto& geo = desc.m_Geometry.ExpandAndGetRef();
        geo.m_uiAttachedToJoint = uiBone;
        geo.m_Type = cfg.m_GeometryType;
        geo.m_Transform.SetIdentity();

        if (cfg.m_GeometryType == ezSkeletonJointGeometryType::ConvexMesh)
        {
          // convex meshes are stored in the space of the mesh file, i.e. without the root transform
          for (ezUInt32 i = 0; i < 8; ++i)
          {
            const ezVec3 vSign((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
            geo.m_VertexPositions.PushBack(mInvRoot * (s_vShapeCenter + cfg.m_vHalfExtents.CompMul(vSign)));
          }
        }
        else
        {
          // all other shapes are stored relative to the bone, boxes start at the bone and extend along its main axis
          geo.m_Transform.m_vScale = cfg.m_vHalfExtents * 2.0f;
          geo.m_Transform.m_vPosition = s_vShapeCenter - ezVec3(cfg.m_vHalfExtents.x, 0, 0);
        }
      }

      ezStringBuilder sResourceID;
      sResourceID.SetFormat("RagdollTest-{}", ezUuid::MakeUuid());
      ezSkeletonResourceHandle hSkeleton = ezResourceManager::CreateResource<ezSkeletonResource>(sResourceID, std::move(desc));

      ezWorldDesc worldDesc("RagdollTest");
      ezWorld world(worldDesc);
      world.GetClock().SetFixedTimeStep(ezTime::MakeFromSeconds(1.0 / 60.0));
      world.SetWorldSimulationEnabled(true);

      EZ_LOCK(world.GetWriteMarker());

      const ezTransform tOwner(ezVec3(3, -2, 5), ezQuat::MakeFromAxisAndAngle(ezVec3(0, 0, 1), ezAngle::MakeFromDegree(40)), ezVec3(cfg.m_fObjectScale));

      ezGameObject* pObject = nullptr;
      {
        ezGameObjectDesc god;
        god.m_bDynamic = true;
        god.m_LocalPosition = tOwner.m_vPosition;
        god.m_LocalRotation = tOwner.m_qRotation;
        god.m_LocalUniformScaling = cfg.m_fObjectScale;
        world.CreateObject(god, pObject);

        ezSkeletonComponent* pSkeleton = nullptr;
        ezSkeletonComponent::CreateComponent(pObject, pSkeleton);
        pSkeleton->SetSkeleton(hSkeleton);

        if (cfg.m_bHitbox)
        {
          ezJoltHitboxComponent* pHitbox = nullptr;
          ezJoltHitboxComponent::CreateComponent(pObject, pHitbox);
        }
        else
        {
          ezJoltRagdollComponent* pRagdoll = nullptr;
          ezJoltRagdollComponent::CreateComponent(pObject, pRagdoll);
          pRagdoll->SetGravityFactor(0.0f);
          pRagdoll->SetStartMode(cfg.m_bAnimatedPose ? ezJoltRagdollStartMode::WithNextAnimPose : ezJoltRagdollStartMode::WithBindPose);
        }
      }

      world.Update();

      if (cfg.m_bAnimatedPose)
      {
        const ezMat4 pose[] = {tParentLocal.GetAsMat4(), mAnimatedPose};

        ezResourceLock<ezSkeletonResource> pSkeleton(hSkeleton, ezResourceAcquireMode::BlockTillLoaded);

        ezMsgAnimationPoseUpdated msg;
        msg.m_pRootTransform = &pSkeleton->GetDescriptor().m_RootTransform;
        msg.m_pSkeleton = &pSkeleton->GetDescriptor().m_Skeleton;
        msg.m_ModelTransforms = pose;
        pObject->SendMessage(msg);
      }

      if (cfg.m_bHitbox)
      {
        // the physics bodies of the hitboxes only move to the new pose during the next update
        world.Update();
        world.Update();
      }

      const ezPhysicsWorldModuleInterface* pPhysics = world.GetModule<ezPhysicsWorldModuleInterface>();
      if (!EZ_TEST_BOOL(pPhysics != nullptr))
        return;

      const ezPhysicsQueryParameters params(0, cfg.m_bHitbox ? ezPhysicsShapeType::Query : ezPhysicsShapeType::Ragdoll);

      // the shape has to move together with the bone
      auto IsInShape = [&](const ezVec3& vRelativePos)
      {
        ezVec3 vPosInBone = s_vShapeCenter + cfg.m_vHalfExtents.CompMul(vRelativePos);

        if (cfg.m_GeometryType == ezSkeletonJointGeometryType::ConvexMesh)
          vPosInBone = tRest.GetInverse() * vPosInBone;

        return pPhysics->OverlapTestSphere(0.005f, tOwner * (tCurrent * vPosInBone), params);
      };

      EZ_TEST_BOOL_MSG(IsInShape(ezVec3::MakeZero()), "%s: Shape is not at the expected location", cfg.m_szName);

      for (ezUInt32 i = 0; i < 8; ++i)
      {
        const ezVec3 vCorner((i & 1) ? 0.85f : -0.85f, (i & 2) ? 0.85f : -0.85f, (i & 4) ? 0.85f : -0.85f);
        EZ_TEST_BOOL_MSG(IsInShape(vCorner), "%s: Corner %u is outside the shape", cfg.m_szName, i);
      }

      for (ezUInt32 i = 0; i < 6; ++i)
      {
        ezVec3 vOutside = ezVec3::MakeZero();
        vOutside.GetData()[i / 2] = (i & 1) ? 1.3f : -1.3f;
        EZ_TEST_BOOL_MSG(!IsInShape(vOutside), "%s: Shape is too large in direction %u", cfg.m_szName, i);
      }
    }
  }

  /// Checks the ragdoll shapes that were created from the collider meshes (UBX_, USP_, UCP_, UCX_) in ColliderShapes.glb.
  ///
  /// The transforms below are the ones that the colliders have in Blender.
  static void TestImportedColliders(const char* szName, const char* szSkeleton, float fImportScale)
  {
    EZ_TEST_BLOCK(ezTestBlock::Enabled, szName)
    {
      ezSkeletonResourceHandle hSkeleton = ezResourceManager::LoadResource<ezSkeletonResource>(szSkeleton);

      {
        ezResourceLock<ezSkeletonResource> pSkeleton(hSkeleton, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
        if (!EZ_TEST_BOOL(pSkeleton.GetAcquireResult() == ezResourceAcquireResult::Final))
          return;

        const auto& desc = pSkeleton->GetDescriptor();

        // the file also contains colliders whose names don't match any bone, those must not be in here
        EZ_TEST_INT(desc.m_Geometry.GetCount(), 5);

        auto CountShapes = [&](const char* szBone, ezSkeletonJointGeometryType::Enum type)
        {
          ezUInt32 uiCount = 0;
          for (const auto& geo : desc.m_Geometry)
          {
            if (geo.m_Type == type && desc.m_Skeleton.GetJointByIndex(geo.m_uiAttachedToJoint).GetName() == ezTempHashedString(szBone))
              ++uiCount;
          }
          return uiCount;
        };

        EZ_TEST_INT(CountShapes("Arm", ezSkeletonJointGeometryType::Box), 2);
        EZ_TEST_INT(CountShapes("Arm_L", ezSkeletonJointGeometryType::Sphere), 1);
        EZ_TEST_INT(CountShapes("Arm_R", ezSkeletonJointGeometryType::Capsule), 1);
        EZ_TEST_INT(CountShapes("Tip", ezSkeletonJointGeometryType::ConvexMesh), 1);
      }

      ezWorldDesc worldDesc("RagdollTest");
      ezWorld world(worldDesc);
      world.GetClock().SetFixedTimeStep(ezTime::MakeFromSeconds(1.0 / 60.0));
      world.SetWorldSimulationEnabled(true);

      EZ_LOCK(world.GetWriteMarker());

      {
        ezGameObjectDesc god;
        god.m_bDynamic = true;
        ezGameObject* pObject = nullptr;
        world.CreateObject(god, pObject);

        ezSkeletonComponent* pSkeleton = nullptr;
        ezSkeletonComponent::CreateComponent(pObject, pSkeleton);
        pSkeleton->SetSkeleton(hSkeleton);

        ezJoltRagdollComponent* pRagdoll = nullptr;
        ezJoltRagdollComponent::CreateComponent(pObject, pRagdoll);
        pRagdoll->SetGravityFactor(0.0f);
        pRagdoll->SetStartMode(ezJoltRagdollStartMode::WithBindPose);
      }

      world.Update();

      const ezPhysicsWorldModuleInterface* pPhysics = world.GetModule<ezPhysicsWorldModuleInterface>();
      if (!EZ_TEST_BOOL(pPhysics != nullptr))
        return;

      const ezPhysicsQueryParameters params(0, ezPhysicsShapeType::Ragdoll);

      const char* szShape = "";
      ezVec3 vPosition;
      ezQuat qRotation;

      auto SetShape = [&](const char* szName, const ezVec3& vPos, float fRotX, float fRotY, float fRotZ)
      {
        szShape = szName;
        vPosition = vPos;
        qRotation = ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisZ(), ezAngle::MakeFromDegree(fRotZ)) *
                    ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisY(), ezAngle::MakeFromDegree(fRotY)) *
                    ezQuat::MakeFromAxisAndAngle(ezVec3::MakeAxisX(), ezAngle::MakeFromDegree(fRotX));
      };

      auto Check = [&](const ezVec3& vLocalPos, bool bExpectHit)
      {
        const ezVec3 vBlender = vPosition + qRotation * vLocalPos;

        // in Blender models look along -Y and their right side is at -X
        const ezVec3 vPos = ezVec3(-vBlender.y, -vBlender.x, vBlender.z) * fImportScale;

        EZ_TEST_BOOL_MSG(pPhysics->OverlapTestSphere(0.002f, vPos, params) == bExpectHit, "%s: %s: (%.3f, %.3f, %.3f) should be %s the shape", szName, szShape, vLocalPos.x, vLocalPos.y, vLocalPos.z, bExpectHit ? "inside" : "outside");
      };

      auto CheckBox = [&](const ezVec3& vHalfExtents)
      {
        for (ezUInt32 i = 0; i < 8; ++i)
          Check(vHalfExtents.CompMul(ezVec3((i & 1) ? 0.9f : -0.9f, (i & 2) ? 0.9f : -0.9f, (i & 4) ? 0.9f : -0.9f)), true);

        for (ezUInt32 i = 0; i < 6; ++i)
        {
          ezVec3 vOutside = ezVec3::MakeZero();
          vOutside.GetData()[i / 2] = vHalfExtents.GetData()[i / 2] * ((i & 1) ? 1.1f : -1.1f);
          Check(vOutside, false);
        }
      };

      SetShape("UBX_Arm", ezVec3(0.3f, 0.1f, 1.3f), 20, 35, 50);
      CheckBox(ezVec3(0.3f, 0.1f, 0.2f));

      SetShape("UBX_Arm_01", ezVec3(0.3f, 0.1f, 2.2f), -30, 10, 70);
      CheckBox(ezVec3(0.15f, 0.25f, 0.1f));

      SetShape("USP_Arm_L", ezVec3(1.4f, 0.2f, 1.2f), 0, 0, 0);
      for (ezUInt32 i = 0; i < 8; ++i)
      {
        const ezVec3 vDir = ezVec3((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f).GetNormalized();
        Check(vDir * 0.25f * 0.95f, true);
        Check(vDir * 0.25f * 1.05f, false);
      }

      SetShape("UCP_Arm_R_01", ezVec3(-1.4f, 0.2f, 1.4f), 40, 25, 10);
      for (float fSide : {-1.0f, 1.0f})
      {
        // the ends of the capsule
        Check(ezVec3(0, 0, 0.43f * fSide), true);
        Check(ezVec3(0, 0, 0.47f * fSide), false);

        // the cylindrical part
        Check(ezVec3(0.14f, 0, 0.29f * fSide), true);
        Check(ezVec3(0, 0.14f, 0.29f * fSide), true);
        Check(ezVec3(0.16f, 0, 0.29f * fSide), false);
        Check(ezVec3(0, 0.16f, 0.29f * fSide), false);

        // the ends are round
        Check(ezVec3(0.13f, 0, 0.43f * fSide), false);
      }

      SetShape("UCX_Tip", ezVec3(0.1f, 1.8f, 1.2f), 10, 20, 30);
      Check(ezVec3(0.12f, 0.08f, 0.1f), true);
      Check(ezVec3(0.5f, 0.02f, 0.02f), true);
      Check(ezVec3(0.02f, 0.33f, 0.02f), true);
      Check(ezVec3(0.02f, 0.02f, 0.42f), true);
      Check(ezVec3(0.3f, 0.2f, 0.25f), false);
      Check(ezVec3(-0.05f, 0.08f, 0.1f), false);

      SetShape("UBX_Arm.001", ezVec3(0, -6, 0), 0, 0, 0);
      Check(ezVec3::MakeZero(), false);

      SetShape("USP_Missing", ezVec3(0, -3, 0), 0, 0, 0);
      Check(ezVec3::MakeZero(), false);
    }
  }

  static ezQuat GetLimbRotation(const ezSkeletonResourceDescriptor& desc, ezArrayPtr<const ezMat4> pose, ezUInt16 uiJoint)
  {
    ezMat4 mFull;
    ezQuat qRotation;
    ezMsgAnimationPoseUpdated::ComputeFullBoneTransform(desc.m_RootTransform.GetAsMat4(), pose[uiJoint], mFull, qRotation);
    return qRotation;
  }

  static ezAngle GetAngleBetween(const ezQuat& q0, const ezQuat& q1)
  {
    return ezMath::ACos(ezMath::Min(1.0f, ezMath::Abs((q0.GetInverse() * q1).w))) * 2.0f;
  }

  /// Bends a single joint and starts the ragdoll without gravity in that pose.
  ///
  /// If the pose is within the joint limits, the ragdoll must not move. Otherwise the joint has to be pushed back.
  ///
  /// \param szJoint The joint to bend, may be empty to only use the rest pose.
  /// \param vBendDir The direction (in object space) into which the bone is rotated.
  static void TestJointLimit(const char* szSkeleton, const char* szJoint, const ezVec3& vBendDir, float fDegree, bool bAllowed)
  {
    ezStringBuilder sName;
    sName.SetFormat("Joint '{}' {} degree towards ({}, {}, {})", szJoint, fDegree, vBendDir.x, vBendDir.y, vBendDir.z);

    EZ_TEST_BLOCK(ezTestBlock::Enabled, sName.GetData())
    {
      ezSkeletonResourceHandle hSkeleton = ezResourceManager::LoadResource<ezSkeletonResource>(szSkeleton);
      ezResourceLock<ezSkeletonResource> pSkeletonResource(hSkeleton, ezResourceAcquireMode::BlockTillLoaded_NeverFail);
      if (!EZ_TEST_BOOL(pSkeletonResource.GetAcquireResult() == ezResourceAcquireResult::Final))
        return;

      const auto& desc = pSkeletonResource->GetDescriptor();
      const ezSkeleton& skeleton = desc.m_Skeleton;
      const ezMat4 mRoot = desc.m_RootTransform.GetAsMat4();
      const ezMat4 mInvRoot = mRoot.GetInverse();

      ezDynamicArray<ezMat4> pose;
      for (ezUInt16 i = 0; i < skeleton.GetJointCount(); ++i)
      {
        const auto& joint = skeleton.GetJointByIndex(i);
        const ezMat4 mLocal = joint.GetRestPoseLocalTransform().GetAsMat4();
        pose.PushBack(joint.IsRootJoint() ? mLocal : pose[joint.GetParentIndex()] * mLocal);
      }

      ezUInt16 uiJoint = ezInvalidJointIndex;

      if (!ezStringUtils::IsNullOrEmpty(szJoint))
      {
        uiJoint = skeleton.FindJointByName(ezTempHashedString(szJoint));
        if (!EZ_TEST_BOOL(uiJoint != ezInvalidJointIndex))
          return;

        // the bones of the used skeletons point along +Y
        const ezVec3 vJointPos = (mRoot * pose[uiJoint]).GetTranslationVector();
        const ezVec3 vBoneDir = GetLimbRotation(desc, pose, uiJoint) * ezVec3::MakeAxisY();
        const ezVec3 vAxis = vBoneDir.CrossRH(vBendDir).GetNormalized();

        const ezMat4 mBend = ezMat4::MakeTranslation(vJointPos) * ezMat4::MakeAxisRotation(vAxis, ezAngle::MakeFromDegree(fDegree)) * ezMat4::MakeTranslation(-vJointPos);
        const ezMat4 mBendModel = mInvRoot * mBend * mRoot;

        for (ezUInt16 i = 0; i < skeleton.GetJointCount(); ++i)
        {
          ezUInt16 uiParent = i;
          while (uiParent != ezInvalidJointIndex && uiParent != uiJoint)
            uiParent = skeleton.GetJointByIndex(uiParent).GetParentIndex();

          if (uiParent == uiJoint)
            pose[i] = mBendModel * pose[i];
        }
      }

      ezWorldDesc worldDesc("RagdollTest");
      ezWorld world(worldDesc);
      world.GetClock().SetFixedTimeStep(ezTime::MakeFromSeconds(1.0 / 60.0));
      world.SetWorldSimulationEnabled(true);

      EZ_LOCK(world.GetWriteMarker());

      ezGameObjectDesc god;
      god.m_bDynamic = true;
      ezGameObject* pObject = nullptr;
      world.CreateObject(god, pObject);

      ezSkeletonComponent* pSkeleton = nullptr;
      ezSkeletonComponent::CreateComponent(pObject, pSkeleton);
      pSkeleton->SetSkeleton(hSkeleton);

      ezRagdollTestPoseComponent* pPose = nullptr;
      ezRagdollTestPoseComponent::CreateComponent(pObject, pPose);

      ezJoltRagdollComponent* pRagdoll = nullptr;
      ezJoltRagdollComponent::CreateComponent(pObject, pRagdoll);
      pRagdoll->SetGravityFactor(0.0f);
      pRagdoll->SetStartMode(ezJoltRagdollStartMode::WithNextAnimPose);

      world.Update();

      ezMsgAnimationPoseUpdated msg;
      msg.m_pRootTransform = &desc.m_RootTransform;
      msg.m_pSkeleton = &skeleton;
      msg.m_ModelTransforms = pose;
      pObject->SendMessage(msg);

      pPose->m_ModelTransforms.Clear();

      for (ezUInt32 i = 0; i < 60; ++i)
        world.Update();

      if (!EZ_TEST_INT(pPose->m_ModelTransforms.GetCount(), pose.GetCount()))
        return;

      ezAngle maxChange;

      for (ezUInt16 i = 0; i < skeleton.GetJointCount(); ++i)
      {
        const ezUInt16 uiParent = skeleton.GetJointByIndex(i).GetParentIndex();
        if (uiParent == ezInvalidJointIndex)
          continue;

        const ezQuat qBefore = GetLimbRotation(desc, pose, uiParent).GetInverse() * GetLimbRotation(desc, pose, i);
        const ezQuat qAfter = GetLimbRotation(desc, pPose->m_ModelTransforms, uiParent).GetInverse() * GetLimbRotation(desc, pPose->m_ModelTransforms, i);
        const ezAngle change = GetAngleBetween(qBefore, qAfter);

        if (bAllowed && change > ezAngle::MakeFromDegree(3))
          EZ_TEST_FAILURE("Ragdoll moved", "%s: '%s' rotated by %.1f degree", sName.GetData(), skeleton.GetJointByIndex(i).GetName().GetData(), change.GetDegree());

        if (i == uiJoint)
          maxChange = change;
      }

      if (!bAllowed)
        EZ_TEST_BOOL_MSG(maxChange > ezAngle::MakeFromDegree(10), "%s: Joint is not limited, it only rotated by %.1f degree", sName.GetData(), maxChange.GetDegree());
    }
  }

  /// Tests a ragdoll that was created with the 'Generate Ragdoll' action in the skeleton editor.
  static void TestGeneratedRagdoll(const char* szSkeleton, const char* szUpperArm, const char* szLowerArm, const char* szUpperLeg, const char* szLowerLeg, const char* szSpine)
  {
    const ezVec3 vForward(1, 0, 0);
    const ezVec3 vBackward(-1, 0, 0);
    const ezVec3 vDown(0, 0, -1);

    TestJointLimit(szSkeleton, "", vForward, 0, true);

    for (const char* szSide : {".L", ".R"})
    {
      ezStringBuilder s;

      s.Set(szLowerLeg, szSide);
      TestJointLimit(szSkeleton, s, vBackward, 110, true);
      TestJointLimit(szSkeleton, s, vForward, 40, false);

      s.Set(szLowerArm, szSide);
      TestJointLimit(szSkeleton, s, vForward, 60, true);
      TestJointLimit(szSkeleton, s, vBackward, 60, false);

      s.Set(szUpperLeg, szSide);
      TestJointLimit(szSkeleton, s, vForward, 85, true);
      TestJointLimit(szSkeleton, s, vBackward, 70, false);

      s.Set(szUpperArm, szSide);
      TestJointLimit(szSkeleton, s, vForward, 60, true);
      TestJointLimit(szSkeleton, s, vDown, 10, true);
    }

    TestJointLimit(szSkeleton, szSpine, vForward, 15, true);
    TestJointLimit(szSkeleton, szSpine, vForward, 50, false);
    TestJointLimit(szSkeleton, szSpine, vBackward, 50, false);
  }
} // namespace RagdollTestDetail

static ezGameEngineTestRagdoll s_GameEngineTestRagdoll;

const char* ezGameEngineTestRagdoll::GetTestName() const
{
  return "Ragdoll Tests";
}

ezGameEngineTestApplication* ezGameEngineTestRagdoll::CreateApplication()
{
  m_pOwnApplication = EZ_DEFAULT_NEW(ezGameEngineTestApplication, "Animations");
  return m_pOwnApplication;
}

void ezGameEngineTestRagdoll::SetupSubTests()
{
  AddSubTest("Convex - Bind Pose", SubTests::ConvexBindPose);
  AddSubTest("Convex - Animated Pose", SubTests::ConvexAnimatedPose);
  AddSubTest("Box - Animated Pose", SubTests::BoxAnimatedPose);
  AddSubTest("Hitbox - Convex", SubTests::HitboxConvex);
  AddSubTest("Imported Colliders", SubTests::ImportedColliders);
  AddSubTest("Generated Ragdoll", SubTests::GeneratedRagdoll);
}

ezTestAppRun ezGameEngineTestRagdoll::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  using namespace RagdollTestDetail;

  if (iIdentifier == SubTests::ImportedColliders)
  {
    TestImportedColliders("Default", "{ bd897f1b-a93d-4140-884f-b518d880903a }", 1.0f);       // ColliderShapes.ezSkeletonAsset
    TestImportedColliders("Scaled import", "{ 0908176b-6470-4713-86a3-f664f05315cb }", 2.0f); // ColliderShapesScaled.ezSkeletonAsset
    return ezTestAppRun::Quit;
  }

  if (iIdentifier == SubTests::GeneratedRagdoll)
  {
    TestGeneratedRagdoll("{ d638740c-c9c2-4b54-be5e-735cdab64502 }", "DEF-upper_arm", "DEF-forearm", "DEF-thigh", "DEF-shin", "DEF-spine.002"); // AlRagdoll.ezSkeletonAsset
    TestGeneratedRagdoll("{ 6ff236b1-5456-462a-b145-96814023c11a }", "UpperArm", "LowerArm", "UpperLeg", "LowerLeg", "Torso");                  // PeteRagdoll.ezSkeletonAsset
    return ezTestAppRun::Quit;
  }

  const ezQuat qRoot = ezQuat::MakeFromAxisAndAngle(ezVec3(0, 0, 1), ezAngle::MakeFromDegree(90));

  Config cfg;
  cfg.m_bAnimatedPose = iIdentifier != SubTests::ConvexBindPose;
  cfg.m_bHitbox = iIdentifier == SubTests::HitboxConvex;
  cfg.m_GeometryType = iIdentifier == SubTests::BoxAnimatedPose ? ezSkeletonJointGeometryType::Box : ezSkeletonJointGeometryType::ConvexMesh;

  cfg.m_szName = "Default";
  TestShapePlacement(cfg);

  cfg.m_szName = "Thin shape";
  cfg.m_vHalfExtents.Set(0.25f, 0.03f, 0.15f); // ragdoll boxes have a minimum half extent of 0.025
  TestShapePlacement(cfg);
  cfg.m_vHalfExtents = Config().m_vHalfExtents;

  cfg.m_szName = "Object scale";
  cfg.m_fObjectScale = 2.0f;
  TestShapePlacement(cfg);

  cfg.m_szName = "Rotated root";
  cfg.m_RootTransform = ezTransform(ezVec3::MakeZero(), qRoot);
  TestShapePlacement(cfg);

  cfg.m_szName = "Scaled bone";
  cfg.m_vBoneScale = ezVec3(1.5f);
  TestShapePlacement(cfg);

  cfg.m_szName = "Mirrored root";
  cfg.m_RootTransform = ezTransform(ezVec3::MakeZero(), qRoot, ezVec3(1, 1, -1));
  TestShapePlacement(cfg);

  cfg.m_szName = "Scaled root";
  cfg.m_RootTransform = ezTransform(ezVec3::MakeZero(), qRoot, ezVec3(0.5f));
  TestShapePlacement(cfg);

  return ezTestAppRun::Quit;
}

#endif
