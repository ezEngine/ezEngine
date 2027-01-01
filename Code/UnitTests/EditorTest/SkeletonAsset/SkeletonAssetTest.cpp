#include <EditorTest/EditorTestPCH.h>

#include <EditorFramework/Assets/AssetDocument.h>
#include <EditorTest/SkeletonAsset/SkeletonAssetTest.h>
#include <Foundation/IO/FileSystem/FileSystem.h>
#include <Foundation/IO/OSFile.h>
#include <GuiFoundation/Action/ActionManager.h>
#include <RendererCore/AnimationSystem/EditableSkeleton.h>
#include <ToolsFoundation/FileSystem/FileSystemModel.h>
#include <ToolsFoundation/Object/ObjectAccessorBase.h>

static ezEditorSkeletonAssetTest s_EditorSkeletonAssetTest;

const char* ezEditorSkeletonAssetTest::GetTestName() const
{
  return "Skeleton Asset Tests";
}

void ezEditorSkeletonAssetTest::SetupSubTests()
{
  AddSubTest("Generate Ragdoll - Al", SubTests::ST_GenerateRagdollAl);
  AddSubTest("Generate Ragdoll - Pete", SubTests::ST_GenerateRagdollPete);
  AddSubTest("Generate Ragdoll - No Mesh", SubTests::ST_GenerateRagdollNoMesh);
  AddSubTest("Generate Ragdoll - Bone Prefix", SubTests::ST_GenerateRagdollBonePrefix);
  AddSubTest("Generate Ragdoll - Shape Size", SubTests::ST_GenerateRagdollShapeSize);
  AddSubTest("Import Quad Collider", SubTests::ST_QuadCollider);
}

ezResult ezEditorSkeletonAssetTest::InitializeTest()
{
  if (SUPER::InitializeTest().Failed())
    return EZ_FAILURE;

  return SUPER::OpenProject("Data/UnitTests/EditorTest");
}

ezResult ezEditorSkeletonAssetTest::DeInitializeTest()
{
  return SUPER::DeInitializeTest();
}

ezTestAppRun ezEditorSkeletonAssetTest::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  switch (iIdentifier)
  {
    case SubTests::ST_GenerateRagdollAl:
    {
      // shoulders, fingers and toes must not be part of the ragdoll
      const char* bodies[] = {"DEF-hips", "DEF-spine.001", "DEF-spine.002", "DEF-spine.003", "DEF-neck", "DEF-head",
        "DEF-upper_arm.L", "DEF-forearm.L", "DEF-hand.L", "DEF-upper_arm.R", "DEF-forearm.R", "DEF-hand.R",
        "DEF-thigh.L", "DEF-shin.L", "DEF-foot.L", "DEF-thigh.R", "DEF-shin.R", "DEF-foot.R"};

      GenerateRagdoll("Animations/Al/Al.glb", "Al", bodies);
      break;
    }

    case SubTests::ST_GenerateRagdollPete:
    {
      const char* bodies[] = {"Hip", "Belly", "Torso", "Neck", "Head",
        "UpperArm.L", "LowerArm.L", "Hand.L", "UpperArm.R", "LowerArm.R", "Hand.R",
        "UpperLeg.L", "LowerLeg.L", "Foot.L", "UpperLeg.R", "LowerLeg.R", "Foot.R"};

      GenerateRagdoll("Animations/Pete/Pete.glb", "Pete", bodies);
      break;
    }

    case SubTests::ST_GenerateRagdollNoMesh:
      GenerateRagdollNoMesh();
      break;

    case SubTests::ST_GenerateRagdollBonePrefix:
    {
      // 'Troll' contains 'roll', which must not turn all bones into helper bones
      const char* bodies[] = {"Troll_hips", "Troll_spine.001", "Troll_spine.002", "Troll_spine.003", "Troll_neck", "Troll_head",
        "Troll_upper_arm.L", "Troll_forearm.L", "Troll_hand.L", "Troll_upper_arm.R", "Troll_forearm.R", "Troll_hand.R",
        "Troll_thigh.L", "Troll_shin.L", "Troll_foot.L", "Troll_thigh.R", "Troll_shin.R", "Troll_foot.R"};

      GenerateRagdoll("Animations/Al/Al.glb", "Troll", bodies, "Troll_");
      break;
    }

    case SubTests::ST_GenerateRagdollShapeSize:
      GenerateRagdollShapeSize();
      break;

    case SubTests::ST_QuadCollider:
      QuadCollider();
      break;
  }

  return ezTestAppRun::Quit;
}

/// Replaces a string in the JSON part of a GLB file.
static ezResult ReplaceInGlb(const char* szFile, const char* szSearch, const char* szReplacement)
{
  ezDynamicArray<ezUInt8> content;
  {
    ezOSFile file;
    EZ_SUCCEED_OR_RETURN(file.Open(szFile, ezFileOpenMode::Read));
    file.ReadAll(content);
  }

  // 12 bytes file header (magic, version, file size), followed by the JSON chunk (size, type, data)
  constexpr ezUInt32 uiJsonStart = 20;
  if (content.GetCount() < uiJsonStart)
    return EZ_FAILURE;

  ezUInt32 uiJsonSize = 0;
  ezMemoryUtils::RawByteCopy(&uiJsonSize, &content[12], sizeof(ezUInt32));
  if (uiJsonSize > content.GetCount() - uiJsonStart)
    return EZ_FAILURE;

  const char* szJson = reinterpret_cast<const char*>(content.GetData() + uiJsonStart);
  ezStringBuilder sJson = ezStringView(szJson, szJson + uiJsonSize);
  if (sJson.ReplaceAll(szSearch, szReplacement) == 0)
    return EZ_FAILURE;

  // chunks have to be aligned to 4 bytes
  while (sJson.GetElementCount() % 4 != 0)
    sJson.Append(" ");

  const ezUInt32 uiNewJsonSize = sJson.GetElementCount();
  const ezUInt32 uiNewFileSize = content.GetCount() - uiJsonSize + uiNewJsonSize;
  ezMemoryUtils::RawByteCopy(&content[8], &uiNewFileSize, sizeof(ezUInt32));
  ezMemoryUtils::RawByteCopy(&content[12], &uiNewJsonSize, sizeof(ezUInt32));

  ezOSFile file;
  EZ_SUCCEED_OR_RETURN(file.Open(szFile, ezFileOpenMode::Write));
  EZ_SUCCEED_OR_RETURN(file.Write(content.GetData(), uiJsonStart));
  EZ_SUCCEED_OR_RETURN(file.Write(sJson.GetData(), uiNewJsonSize));

  const ezArrayPtr<const ezUInt8> remainder = content.GetArrayPtr().GetSubArray(uiJsonStart + uiJsonSize);
  if (!remainder.IsEmpty())
    EZ_SUCCEED_OR_RETURN(file.Write(remainder.GetPtr(), remainder.GetCount()));

  return EZ_SUCCESS;
}

ezDocument* ezEditorSkeletonAssetTest::CreateSkeletonAsset(const char* szContentFile, const char* szName, const char* szBonePrefix)
{
  const ezStringBuilder sSdkPath(">sdk/Data/", szContentFile);
  ezStringBuilder sSource;
  if (!EZ_TEST_RESULT(ezFileSystem::ResolveSpecialDirectory(sSdkPath, sSource)))
    return nullptr;

  ezStringBuilder sMeshFile;
  sMeshFile.SetFormat("Meshes/{}.glb", szName);

  ezStringBuilder sTarget(m_sProjectPath, "/", sMeshFile);
  if (!EZ_TEST_RESULT(ezOSFile::CopyFile(sSource, sTarget)))
    return nullptr;

  if (szBonePrefix != nullptr && !EZ_TEST_RESULT(ReplaceInGlb(sTarget, "DEF-", szBonePrefix)))
    return nullptr;

  return CreateSkeletonAssetForMesh(sMeshFile, szName);
}

ezDocument* ezEditorSkeletonAssetTest::CreateSkeletonAssetForMesh(const char* szMeshFile, const char* szName)
{
  const ezStringBuilder sMeshPath(m_sProjectPath, "/", szMeshFile);
  ezFileSystemModel::GetSingleton()->NotifyOfChange(sMeshPath);

  ezStringBuilder sAsset;
  sAsset.SetFormat("{}/Meshes/{}.ezSkeletonAsset", m_sProjectPath, szName);

  ezDocument* pDoc = m_pApplication->m_pEditorApp->CreateDocument(sAsset, ezDocumentFlags::RequestWindow);
  if (!EZ_TEST_BOOL(pDoc != nullptr))
    return nullptr;

  ezDocumentObject* pProps = pDoc->GetObjectManager()->GetRootObject()->GetChildren()[0];
  ezObjectAccessorBase* pAcc = pDoc->GetObjectAccessor();

  pAcc->StartTransaction("Init");
  pAcc->SetValueByName(pProps, "File", szMeshFile).AssertSuccess();
  pAcc->SetValueByName(pProps, "ImportTransform", (ezInt64)ezMeshImportTransform::Blender_YUp).AssertSuccess();
  pAcc->FinishTransaction();

  EZ_TEST_STATUS(pDoc->SaveDocument());
  EZ_TEST_BOOL(static_cast<ezAssetDocument*>(pDoc)->TransformAsset(ezTransformFlags::ForceTransform | ezTransformFlags::TriggeredManually).Succeeded());

  ProcessEvents();
  return pDoc;
}

/// Collects the names of all bones that have shapes. Reads the document objects, not the native object.
static void GatherBodies(const ezDocumentObject* pObject, ezSet<ezString>& out_bodies, ezUInt32& out_uiNumJoints)
{
  const auto& accessor = pObject->GetTypeAccessor();

  if (accessor.GetType() == ezGetStaticRTTI<ezEditableSkeletonJoint>())
  {
    if (accessor.GetCount("BoneShapes") > 0)
      out_bodies.Insert(accessor.GetValue("Name").ConvertTo<ezString>());

    if (accessor.GetValue("JointType").ConvertTo<ezInt32>() == ezSkeletonJointType::SwingTwist)
      ++out_uiNumJoints;
  }

  for (const ezDocumentObject* pChild : pObject->GetChildren())
  {
    GatherBodies(pChild, out_bodies, out_uiNumJoints);
  }
}

void ezEditorSkeletonAssetTest::GenerateRagdoll(const char* szContentFile, const char* szName, ezArrayPtr<const char*> expectedBodies, const char* szBonePrefix)
{
  ezStringBuilder sFile("Content/", szContentFile);
  ezDocument* pDoc = CreateSkeletonAsset(sFile, szName, szBonePrefix);
  if (pDoc == nullptr)
    return;

  auto CheckRagdoll = [&](bool bExpectRagdoll)
  {
    ezSet<ezString> bodies;
    ezUInt32 uiNumJoints = 0;
    GatherBodies(pDoc->GetObjectManager()->GetRootObject(), bodies, uiNumJoints);

    if (!bExpectRagdoll)
    {
      EZ_TEST_INT(bodies.GetCount(), 0);
      EZ_TEST_INT(uiNumJoints, 0);
      return;
    }

    EZ_TEST_INT(bodies.GetCount(), expectedBodies.GetCount());

    // everything is connected with a single root
    EZ_TEST_INT(uiNumJoints, expectedBodies.GetCount() - 1);

    for (const char* szBody : expectedBodies)
    {
      EZ_TEST_BOOL_MSG(bodies.Contains(szBody), "Bone '%s' should have a shape", szBody);
    }
  };

  CheckRagdoll(false);

  ezActionContext context;
  context.m_pDocument = pDoc;
  EZ_TEST_RESULT(ezActionManager::ExecuteAction("Skeletons", "Skeleton.GenerateRagdoll", context));
  ProcessEvents();
  CheckRagdoll(true);

  // it has to be a single undoable operation
  EZ_TEST_STATUS(pDoc->GetCommandHistory()->Undo());
  ProcessEvents();
  CheckRagdoll(false);

  EZ_TEST_STATUS(pDoc->GetCommandHistory()->Redo());
  ProcessEvents();
  CheckRagdoll(true);

  // executing it again must replace the existing setup
  EZ_TEST_RESULT(ezActionManager::ExecuteAction("Skeletons", "Skeleton.GenerateRagdoll", context));
  ProcessEvents();
  CheckRagdoll(true);

  // the setup must survive another import
  EZ_TEST_STATUS(pDoc->SaveDocument());
  EZ_TEST_BOOL(static_cast<ezAssetDocument*>(pDoc)->TransformAsset(ezTransformFlags::ForceTransform | ezTransformFlags::TriggeredManually).Succeeded());
  CheckRagdoll(true);

  EZ_TEST_STATUS(pDoc->SaveDocument());
  pDoc->GetDocumentManager()->CloseDocument(pDoc);
}

void ezEditorSkeletonAssetTest::GenerateRagdollNoMesh()
{
  // this file only contains bones and colliders, but no skinned mesh
  ezDocument* pDoc = CreateSkeletonAsset("UnitTests/GameEngineTest/Animations/ColliderShapes/ColliderShapes.glb", "NoSkinnedMesh");
  if (pDoc == nullptr)
    return;

  ezActionContext context;
  context.m_pDocument = pDoc;
  EZ_TEST_RESULT(ezActionManager::ExecuteAction("Skeletons", "Skeleton.GenerateRagdoll", context));
  ProcessEvents();

  // the action fails and must not change anything
  ezSet<ezString> bodies;
  ezUInt32 uiNumJoints = 0;
  GatherBodies(pDoc->GetObjectManager()->GetRootObject(), bodies, uiNumJoints);
  EZ_TEST_INT(bodies.GetCount(), 0);
  EZ_TEST_INT(uiNumJoints, 0);
  EZ_TEST_BOOL(!pDoc->IsModified());

  pDoc->GetDocumentManager()->CloseDocument(pDoc);
}

void ezEditorSkeletonAssetTest::GenerateRagdollShapeSize()
{
  // A straight chain of bones with a distance of 0.25, smooth skinning and vertices only every 0.125 units.
  // At the joints two bones have (nearly) the same influence. The shapes of both have to reach up to there.
  ezDocument* pDoc = CreateSkeletonAsset("Content/Animations/Mattress/Mattress.glb", "Mattress");
  if (pDoc == nullptr)
    return;

  ezActionContext context;
  context.m_pDocument = pDoc;
  EZ_TEST_RESULT(ezActionManager::ExecuteAction("Skeletons", "Skeleton.GenerateRagdoll", context));
  ProcessEvents();

  ezUInt32 uiNumShapes = 0;

  auto CheckShapes = [&](const auto& self, const ezDocumentObject* pObject) -> void
  {
    const auto& accessor = pObject->GetTypeAccessor();

    if (accessor.GetType() == ezGetStaticRTTI<ezEditableSkeletonBoneShape>())
    {
      ++uiNumShapes;
      EZ_TEST_FLOAT(accessor.GetValue("Length").ConvertTo<float>(), 0.25f, 0.02f);
      EZ_TEST_FLOAT(accessor.GetValue("Offset").ConvertTo<ezVec3>().x, 0.0f, 0.02f);
    }

    for (const ezDocumentObject* pChild : pObject->GetChildren())
      self(self, pChild);
  };

  CheckShapes(CheckShapes, pDoc->GetObjectManager()->GetRootObject());
  EZ_TEST_INT(uiNumShapes, 8);

  EZ_TEST_STATUS(pDoc->SaveDocument());
  pDoc->GetDocumentManager()->CloseDocument(pDoc);
}

void ezEditorSkeletonAssetTest::QuadCollider()
{
  // every object in an OBJ file becomes a node and thus a joint
  const char* szObj = R"(o Arm
v 0 0 0
v 1 0 0
v 0 1 0
f 1 2 3
o UBX_Arm
v -1 -1 -1
v 1 -1 -1
v 1 1 -1
v -1 1 -1
v -1 -1 1
v 1 -1 1
v 1 1 1
v -1 1 1
f 4 7 6 5
f 8 9 10 11
f 4 5 9 8
f 5 6 10 9
f 6 7 11 10
f 7 4 8 11
)";

  const char* szMeshFile = "Meshes/QuadCollider.obj";

  {
    const ezStringBuilder sPath(m_sProjectPath, "/", szMeshFile);
    ezOSFile file;
    if (!EZ_TEST_RESULT(file.Open(sPath, ezFileOpenMode::Write)))
      return;

    EZ_TEST_RESULT(file.Write(szObj, ezStringUtils::GetStringElementCount(szObj)));
  }

  ezDocument* pDoc = CreateSkeletonAssetForMesh(szMeshFile, "QuadCollider");
  if (pDoc == nullptr)
    return;

  ezInt32 iNumColliders = 0;

  auto CountColliders = [&](const auto& self, const ezDocumentObject* pObject) -> void
  {
    const auto& accessor = pObject->GetTypeAccessor();

    if (accessor.GetType() == ezGetStaticRTTI<ezEditableSkeletonJoint>() && accessor.GetValue("Name").ConvertTo<ezString>() == "Arm")
      iNumColliders += accessor.GetCount("Colliders");

    for (const ezDocumentObject* pChild : pObject->GetChildren())
      self(self, pChild);
  };

  CountColliders(CountColliders, pDoc->GetObjectManager()->GetRootObject());
  EZ_TEST_INT(iNumColliders, 1);

  pDoc->GetDocumentManager()->CloseDocument(pDoc);
}
