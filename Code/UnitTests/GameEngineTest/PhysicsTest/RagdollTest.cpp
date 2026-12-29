#include <GameEngineTest/GameEngineTestPCH.h>

#include "RagdollTest.h"

#ifdef BUILDSYSTEM_ENABLE_JOLT_SUPPORT

#  include <Core/Interfaces/PhysicsWorldModule.h>
#  include <JoltPlugin/Components/JoltHitboxComponent.h>
#  include <JoltPlugin/Components/JoltRagdollComponent.h>
#  include <RendererCore/AnimationSystem/SkeletonBuilder.h>
#  include <RendererCore/AnimationSystem/SkeletonComponent.h>
#  include <RendererCore/AnimationSystem/SkeletonResource.h>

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
