#include <EditorTest/EditorTestPCH.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <Core/World/GameObject.h>
#include <EditorFramework/Assets/AssetCurator.h>
#include <EditorFramework/Assets/AssetDocument.h>
#include <EditorFramework/DocumentWindow/EngineDocumentWindow.moc.h>
#include <EditorFramework/DocumentWindow/EngineViewWidget.moc.h>
#include <EditorFramework/DragDrop/DragDropHandler.h>
#include <EditorFramework/DragDrop/DragDropInfo.h>
#include <EditorFramework/Object/ObjectPropertyPath.h>
#include <EditorPluginScene/Panels/LayerPanel/LayerAdapter.moc.h>
#include <EditorPluginScene/Scene/LayerDocument.h>
#include <EditorPluginScene/Scene/Scene2Document.h>
#include <EditorTest/MaterialDocument/MaterialDocumentTest.h>
#include <Foundation/IO/FileSystem/FileReader.h>
#include <Foundation/IO/OSFile.h>
#include <Foundation/Reflection/Implementation/RTTI.h>
#include <GuiFoundation/Action/ActionManager.h>
#include <GuiFoundation/PropertyGrid/DefaultState.h>
#include <QBackingStore>
#include <QMimeData>
#include <RendererCore/Lights/SphereReflectionProbeComponent.h>
#include <TestFramework/Utilities/TestLogInterface.h>
#include <ToolsFoundation/Command/TreeCommands.h>
#include <ToolsFoundation/Command/VisualGraphCommands.h>
#include <ToolsFoundation/Object/ObjectAccessorBase.h>
#include <ToolsFoundation/VisualGraph/VisualGraphObjectManager.h>

static ezMaterialDocumentTest s_MaterialDocumentTest;

const char* ezMaterialDocumentTest::GetTestName() const
{
  return "Material Document Tests";
}

void ezMaterialDocumentTest::SetupSubTests()
{
  AddSubTest("Create New Material FromShader", SubTests::ST_CreateNewMaterialFromShader);
  AddSubTest("Create New Material FromBase", SubTests::ST_CreateNewMaterialFromBase);
  AddSubTest("Create New Material FromVSE", SubTests::ST_CreateNewMaterialFromVSE);
  AddSubTest("Preview Updates", SubTests::ST_PreviewUpdates);
}

ezResult ezMaterialDocumentTest::InitializeTest()
{
  if (SUPER::InitializeTest().Failed())
    return EZ_FAILURE;

  if (SUPER::CreateAndLoadProject("SceneTestProject").Failed())
    return EZ_FAILURE;

  if (ezStatus res = ezAssetCurator::GetSingleton()->TransformAllAssets(); res.Failed())
  {
    ezLog::Error("Asset transform failed: {}", res.GetMessageString());
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezMaterialDocumentTest::DeInitializeTest()
{
  m_pDoc = nullptr;
  m_MaterialGuid = ezUuid::MakeInvalid();

  if (SUPER::DeInitializeTest().Failed())
    return EZ_FAILURE;

  return EZ_SUCCESS;
}

ezTestAppRun ezMaterialDocumentTest::RunSubTest(ezInt32 iIdentifier, ezUInt32 uiInvocationCount)
{
  switch (iIdentifier)
  {
    case SubTests::ST_CreateNewMaterialFromShader:
      CreateMaterialFromShader();
      break;
    case SubTests::ST_CreateNewMaterialFromBase:
      CreateMaterialFromBase();
      break;
    case SubTests::ST_CreateNewMaterialFromVSE:
      CreateMaterialFromVSE();
      break;
    case SubTests::ST_PreviewUpdates:
      TestPreviewUpdates();
      break;
  }
  return ezTestAppRun::Quit;
}

ezResult ezMaterialDocumentTest::CreateMaterial(const char* szSceneName)
{
  ezStringBuilder sName;
  sName = m_sProjectPath;
  sName.AppendPath(szSceneName);

  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Create Document")
  {
    m_pDoc = static_cast<ezAssetDocument*>(m_pApplication->m_pEditorApp->CreateDocument(sName, ezDocumentFlags::RequestWindow));
    if (!EZ_TEST_BOOL(m_pDoc != nullptr))
      return EZ_FAILURE;

    EZ_ANALYSIS_ASSUME(m_pDoc != nullptr);
    m_MaterialGuid = m_pDoc->GetGuid();
    ProcessEvents();
  }
  return EZ_SUCCESS;
}

void ezMaterialDocumentTest::CloseMaterial()
{
  EZ_TEST_BLOCK(ezTestBlock::Enabled, "Close Document")
  {
    bool bSaved = false;
    ezTaskGroupID id = m_pDoc->SaveDocumentAsync(
      [&bSaved](ezDocument* pDoc, ezStatus res)
      {
        bSaved = true;
      },
      true);

    m_pDoc->GetDocumentManager()->CloseDocument(m_pDoc);
    EZ_TEST_BOOL(ezTaskSystem::IsTaskGroupFinished(id));
    EZ_TEST_BOOL(bSaved);
    m_pDoc = nullptr;
    m_MaterialGuid = ezUuid::MakeInvalid();
  }
}

const ezDocumentObject* ezMaterialDocumentTest::GetShaderProperties(const ezDocumentObject* pMaterialProperties)
{
  auto pAccessor = m_pDoc->GetObjectAccessor();
  ezVariant vChildGuild;
  EZ_TEST_STATUS(pAccessor->GetValueByName(pMaterialProperties, "ShaderProperties", vChildGuild));
  EZ_TEST_BOOL(vChildGuild.IsValid() && vChildGuild.CanConvertTo<ezUuid>());
  ezUuid childGuild = vChildGuild.Get<ezUuid>();
  return pAccessor->GetObject(childGuild);
}

void ezMaterialDocumentTest::CaptureMaterialImage()
{
  ezQtEngineDocumentWindow* pWindow = qobject_cast<ezQtEngineDocumentWindow*>(ezQtDocumentWindow::FindWindowByDocument(m_pDoc));
  if (!EZ_TEST_BOOL(pWindow != nullptr))
    return;

  EZ_ANALYSIS_ASSUME(pWindow != nullptr);
  auto viewWidgets = pWindow->GetViewWidgets();

  if (!EZ_TEST_BOOL(!viewWidgets.IsEmpty()))
    return;

  ezQtEngineViewWidget::InteractionContext ctxt;
  ctxt.m_pLastHoveredViewWidget = viewWidgets[0];
  ezQtEngineViewWidget::SetInteractionContext(ctxt);

  viewWidgets[0]->m_pViewConfig->m_RenderMode = ezViewRenderMode::DiffuseColor;
  viewWidgets[0]->m_pViewConfig->m_Perspective = ezSceneViewPerspective::Perspective;
  viewWidgets[0]->m_pViewConfig->ApplyPerspectiveSetting(90.0f);

  ezActionContext ctx2;
  ctx2.m_pDocument = m_pDoc;
  ctx2.m_pWindow = viewWidgets[0];

  ezActionManager::ExecuteAction(nullptr, "View.SkyBox", ctx2, false).AssertSuccess();
  ProcessEvents();

  ezSimpleConfigMsgToEngine msg;
  msg.m_sWhatToDo = "ForceNoFallbackAcquisition";
  ezEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);
  msg.m_sWhatToDo = "ReloadResources";
  msg.m_sPayload = "ReloadAllResources";
  ezEditorEngineProcessConnection::GetSingleton()->SendMessage(&msg);

  ProcessEvents();
  WaitFrames(8);

  EZ_TEST_BOOL(CaptureImage(pWindow, "MatFromShader").Succeeded());
  EZ_TEST_IMAGE(1, 100);
}

void ezMaterialDocumentTest::CreateMaterialFromShader()
{
  if (CreateMaterial("CreateMaterialFromShader.ezMaterialAsset").Failed())
    return;

  auto pAccessor = m_pDoc->GetObjectAccessor();
  const ezDocumentObject* pProperties = m_pDoc->GetSelectionManager()->GetCurrentObject();

  pAccessor->StartTransaction("Change Property 'Shader Mode'");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pProperties, "ShaderMode", 1));
  pAccessor->FinishTransaction();

  ProcessEvents();

  pAccessor->StartTransaction("Change Property 'Shader'");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pProperties, "Shader", "Shaders/Materials/DefaultMaterial.ezShader"));
  pAccessor->FinishTransaction();

  ProcessEvents();

  const ezDocumentObject* pShaderProperties = GetShaderProperties(pProperties);
  pAccessor->StartTransaction("Change Property 'SHADING MODE'");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pShaderProperties, "SHADING_MODE", 1));
  pAccessor->FinishTransaction();

  CaptureMaterialImage();

  CloseMaterial();
}


void ezMaterialDocumentTest::CreateMaterialFromBase()
{
  if (CreateMaterial("CreateMaterialFromBase.ezMaterialAsset").Failed())
    return;

  auto pAccessor = m_pDoc->GetObjectAccessor();
  const ezDocumentObject* pProperties = m_pDoc->GetSelectionManager()->GetCurrentObject();

  pAccessor->StartTransaction("Change Property 'Shader Mode'");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pProperties, "ShaderMode", 0));
  pAccessor->FinishTransaction();

  ProcessEvents();

  pAccessor->StartTransaction("Change Property 'BaseMaterial'");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pProperties, "BaseMaterial", "{ 05af8d07-0b38-44a6-8d50-49731ae2625d }"));
  pAccessor->FinishTransaction();

  ProcessEvents();

  CaptureMaterialImage();

  CloseMaterial();
}

void ezMaterialDocumentTest::CreateMaterialFromVSE()
{
  if (CreateMaterial("CreateMaterialFromVSE.ezMaterialAsset").Failed())
    return;

  auto pAccessor = m_pDoc->GetObjectAccessor();
  auto pHistory = m_pDoc->GetCommandHistory();
  const ezDocumentObject* pProperties = m_pDoc->GetSelectionManager()->GetCurrentObject();

  ProcessEvents();

  {
    ezTestLogInterface log;
    ezTestLogSystemScope logSystemScope(&log, true);
    log.ExpectMessage("Visual Shader graph is empty", ezLogMsgType::ErrorMsg, 1);

    pAccessor->StartTransaction("Change Property 'Shader Mode'");
    EZ_TEST_STATUS(pAccessor->SetValueByName(pProperties, "ShaderMode", 2));
    pAccessor->FinishTransaction();
  }
  ProcessEvents();

  ezUuid materialOutputGuid = ezUuid::MakeUuid();
  pAccessor->StartTransaction("Add Node");
  {
    ezAddObjectCommand cmd;
    cmd.m_pType = ezRTTI::FindTypeByName("ShaderNode::MaterialOutput");
    cmd.m_NewObjectGuid = materialOutputGuid;
    cmd.m_Index = -1;

    EZ_TEST_STATUS(pHistory->AddCommand(cmd));

    ezMoveNodeCommand move;
    move.m_Object = cmd.m_NewObjectGuid;
    move.m_NewPos = {0, 0};
    EZ_TEST_STATUS(pHistory->AddCommand(move));
  }
  pAccessor->FinishTransaction();

  ProcessEvents();

  ezUuid parameterColorGuid = ezUuid::MakeUuid();
  pAccessor->StartTransaction("Add Node");
  {
    ezAddObjectCommand cmd;
    cmd.m_pType = ezRTTI::FindTypeByName("ShaderNode::ParameterColor");
    cmd.m_NewObjectGuid = parameterColorGuid;
    cmd.m_Index = -1;

    EZ_TEST_STATUS(pHistory->AddCommand(cmd));

    ezMoveNodeCommand move;
    move.m_Object = cmd.m_NewObjectGuid;
    move.m_NewPos = {-200, 60};
    EZ_TEST_STATUS(pHistory->AddCommand(move));
  }
  pAccessor->FinishTransaction();

  ProcessEvents();

  {
    pAccessor->StartTransaction("Connect Nodes");
    auto pNodeManager = static_cast<ezVisualGraphObjectManager*>(m_pDoc->GetObjectManager());
    auto pMateriaOutput = pAccessor->GetObject(materialOutputGuid);
    auto pParameterColor = pAccessor->GetObject(parameterColorGuid);

    const ezVisualGraphPin* pValue = pNodeManager->GetOutputPinByName(pParameterColor, "Value");
    const ezVisualGraphPin* pBaseColor = pNodeManager->GetInputPinByName(pMateriaOutput, "BaseColor");
    if (EZ_TEST_BOOL(pValue && pBaseColor))
    {
      EZ_TEST_STATUS(ezNodeCommands::AddAndConnectCommand(pHistory, pNodeManager->GetConnectionType(), *pValue, *pBaseColor));
    }
    pAccessor->FinishTransaction();
  }

  // generates the shader, afterwards the properties of the shader are available
  EZ_TEST_STATUS(m_pDoc->SaveDocument());
  ProcessEvents();

  const ezDocumentObject* pShaderProperties = GetShaderProperties(pProperties);
  pAccessor->StartTransaction("Change Properties");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pShaderProperties, "SHADING_MODE", 1));
  EZ_TEST_STATUS(pAccessor->SetValueByName(pShaderProperties, "CustomColor", ezColor::DarkGoldenRod));
  pAccessor->FinishTransaction();

  ProcessEvents();
  CaptureMaterialImage();

  CloseMaterial();
}

//////////////////////////////////////////////////////////////////////////

const ezDocumentObject* ezMaterialDocumentTest::GetMaterialProperties() const
{
  return m_pDoc->GetObjectManager()->GetRootObject()->GetChildren()[0];
}

/// Nodes are identified by name, so that the same steps can be applied to different documents and after reopening a document.
static ezUuid GetNodeGuid(const ezDocument* pDoc, const char* szName)
{
  ezUuid guid = ezUuid::MakeStableUuidFromString(szName);
  guid.CombineWithSeed(pDoc->GetGuid());
  return guid;
}

void ezMaterialDocumentTest::AddNode(const char* szName, const char* szType)
{
  auto pHistory = m_pDoc->GetCommandHistory();
  pHistory->StartTransaction("Add Node");

  ezStringBuilder sType("ShaderNode::", szType);

  ezAddObjectCommand cmd;
  cmd.m_pType = ezRTTI::FindTypeByName(sType);
  cmd.m_NewObjectGuid = GetNodeGuid(m_pDoc, szName);
  cmd.m_Index = -1;
  EZ_TEST_STATUS(pHistory->AddCommand(cmd));

  pHistory->FinishTransaction();
}

void ezMaterialDocumentTest::SetNodeProperty(const char* szName, const char* szProperty, const ezVariant& value)
{
  auto pAccessor = m_pDoc->GetObjectAccessor();
  pAccessor->StartTransaction("Set Node Property");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pAccessor->GetObject(GetNodeGuid(m_pDoc, szName)), szProperty, value));
  pAccessor->FinishTransaction();
}

void ezMaterialDocumentTest::ConnectNodes(const char* szSource, const char* szSourcePin, const char* szTarget, const char* szTargetPin)
{
  auto pHistory = m_pDoc->GetCommandHistory();
  auto pNodeManager = static_cast<ezVisualGraphObjectManager*>(m_pDoc->GetObjectManager());

  const ezVisualGraphPin* pSource = pNodeManager->GetOutputPinByName(pNodeManager->GetObject(GetNodeGuid(m_pDoc, szSource)), szSourcePin);
  const ezVisualGraphPin* pTarget = pNodeManager->GetInputPinByName(pNodeManager->GetObject(GetNodeGuid(m_pDoc, szTarget)), szTargetPin);
  if (!EZ_TEST_BOOL(pSource && pTarget))
    return;

  pHistory->StartTransaction("Connect Nodes");

  // input pins can only have one connection
  ezTempHybridArray<ezUuid, 4> oldConnections;
  for (const ezVisualGraphConnection* pConnection : pNodeManager->GetConnections(*pTarget))
  {
    oldConnections.PushBack(pConnection->GetParent()->GetGuid());
  }
  for (const ezUuid& connection : oldConnections)
  {
    EZ_TEST_STATUS(ezNodeCommands::DisconnectAndRemoveCommand(pHistory, connection));
  }

  EZ_TEST_STATUS(ezNodeCommands::AddAndConnectCommand(pHistory, pNodeManager->GetConnectionType(), *pSource, *pTarget));
  pHistory->FinishTransaction();
}

void ezMaterialDocumentTest::SetMaterialProperty(const char* szProperty, const ezVariant& value)
{
  auto pAccessor = m_pDoc->GetObjectAccessor();
  pAccessor->StartTransaction("Set Material Property");
  EZ_TEST_STATUS(pAccessor->SetValueByName(GetMaterialProperties(), szProperty, value));
  pAccessor->FinishTransaction();
}

void ezMaterialDocumentTest::SetShaderProperty(const char* szProperty, const ezVariant& value)
{
  const ezDocumentObject* pShaderProperties = GetShaderProperties(GetMaterialProperties());
  if (!EZ_TEST_BOOL(pShaderProperties != nullptr))
    return;

  auto pAccessor = m_pDoc->GetObjectAccessor();
  pAccessor->StartTransaction("Set Shader Property");
  EZ_TEST_STATUS(pAccessor->SetValueByName(pShaderProperties, szProperty, value));
  pAccessor->FinishTransaction();
}

void ezMaterialDocumentTest::TestPreviewColor(ezAssetDocument* pDoc, const char* szStep, const ezColorGammaUB& expected)
{
  ezQtEngineDocumentWindow* pWindow = qobject_cast<ezQtEngineDocumentWindow*>(ezQtDocumentWindow::FindWindowByDocument(pDoc));
  if (!EZ_TEST_BOOL(pWindow != nullptr))
    return;

  pWindow->EnsureVisible();

  // this mode only depends on the base color of the material
  ezEngineViewConfig* pViewConfig = pWindow->GetViewWidgets()[0]->m_pViewConfig;
  pViewConfig->m_RenderMode = ezViewRenderMode::DiffuseColor;
  pViewConfig->m_Perspective = ezSceneViewPerspective::Perspective;
  pViewConfig->ApplyPerspectiveSetting(90.0f);

  // Assets are transformed and shaders are compiled asynchronously, so give the preview some time to update.
  const ezTime tEnd = ezTime::Now() + ezTime::MakeFromSeconds(20);
  ezColorGammaUB actual(0, 0, 0);

  do
  {
    ProcessEvents();
    WaitFrames(2);

    if (!EZ_TEST_BOOL(CaptureImage(pWindow, "MaterialPreview").Succeeded()) ||
        !EZ_TEST_BOOL(m_CapturedImage.Convert(ezImageFormat::R8G8B8A8_UNORM_SRGB).Succeeded()))
      return;

    // the preview object covers the center of the image
    actual = *m_CapturedImage.GetPixelPointer<ezColorGammaUB>(0, 0, 0, m_CapturedImage.GetWidth() / 2, m_CapturedImage.GetHeight() / 2);

    if (ezMath::Abs(actual.r - expected.r) <= 4 && ezMath::Abs(actual.g - expected.g) <= 4 && ezMath::Abs(actual.b - expected.b) <= 4)
      return;

  } while (ezTime::Now() < tEnd);

  EZ_TEST_BOOL_MSG(false, "Preview is not up to date after step '%s': color is (%u, %u, %u), expected (%u, %u, %u)", szStep, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
}

void ezMaterialDocumentTest::WritePreviewShader(const char* szBaseColorCode, const char* szParameter, const char* szConstant)
{
  ezStringBuilder sContent;
  {
    ezFileReader file;
    if (!EZ_TEST_RESULT(file.Open("Shaders/Materials/DefaultMaterial.ezShader")))
      return;
    sContent.ReadAll(file);
  }

  ezStringBuilder tmp;
  tmp.Set("float3 baseColor = ", szBaseColorCode, ";");
  EZ_TEST_INT(sContent.ReplaceAll("float3 baseColor = GetMaterialData(BaseColor).rgb * GetInstanceData().Color.rgb;", tmp), 1);
  tmp.Set("[MATERIALPARAMETER]\n", szParameter, "\n");
  EZ_TEST_INT(sContent.ReplaceAll("[MATERIALPARAMETER]", tmp), 1);
  tmp.Set("[MATERIALCONSTANTS]\n", szConstant, "\n");
  EZ_TEST_INT(sContent.ReplaceAll("[MATERIALCONSTANTS]", tmp), 1);

  const ezStringBuilder sPath(m_sProjectPath, "/Preview.ezShader");
  ezOSFile file;
  if (EZ_TEST_RESULT(file.Open(sPath, ezFileOpenMode::Write)))
  {
    EZ_TEST_RESULT(file.Write(sContent.GetData(), sContent.GetElementCount()));
    file.Close();
  }

  // Don't wait for the file watcher. If it reports the change in the middle of a transform, that transform fails.
  ezAssetCurator::GetSingleton()->NotifyOfFileChange(sPath);
}

void ezMaterialDocumentTest::SaveMaterial()
{
  EZ_TEST_STATUS(m_pDoc->SaveDocument());

  // the transform is executed on the main thread in the next frame
  ProcessEvents();
  WaitFrames(3);
}

void ezMaterialDocumentTest::TestPreviewUpdates()
{
  // Every step expects a different color than the one before, otherwise an outdated preview would go unnoticed.
  const ezColorGammaUB red(255, 0, 0);
  const ezColorGammaUB green(0, 255, 0);
  const ezColorGammaUB blue(0, 0, 255);
  const ezColorGammaUB yellow(255, 255, 0);
  const ezColorGammaUB cyan(0, 255, 255);
  const ezColorGammaUB white(255, 255, 255);

  ezStringBuilder sGuid;

  // All functions that modify a material use m_pDoc.
  if (CreateMaterial("PreviewGraph.ezMaterialAsset").Failed())
    return;
  ezAssetDocument* pGraphDoc = m_pDoc;

  // Visual Shader
  {
    {
      // no shader can be generated right after switching to a Visual Shader
      ezTestLogInterface log;
      ezTestLogSystemScope logSystemScope(&log, true);
      log.IgnoreMessage("Visual Shader graph is empty", ezLogMsgType::ErrorMsg);
      SetMaterialProperty("ShaderMode", 2);
    }

    AddNode("Out", "MaterialOutput");
    AddNode("Param", "ParameterColor");
    SetNodeProperty("Param", "ParamName", "P1");
    ConnectNodes("Param", "Value", "Out", "BaseColor");
    SaveMaterial();
    SetShaderProperty("P1", ezColor(red));
    TestPreviewColor(m_pDoc, "Set new parameter, not saved", red);

    AddNode("Const", "ConstantColor");
    SetNodeProperty("Const", "Color", green);
    ConnectNodes("Const", "RGBA", "Out", "BaseColor");
    SaveMaterial();
    TestPreviewColor(m_pDoc, "Use constant", green);

    SetNodeProperty("Const", "Color", blue);
    SaveMaterial();
    TestPreviewColor(m_pDoc, "Change constant", blue);

    // must use the default value, not the value of the previous parameter
    SetNodeProperty("Param", "ParamName", "P2");
    ConnectNodes("Param", "Value", "Out", "BaseColor");
    SaveMaterial();
    TestPreviewColor(m_pDoc, "Rename parameter", white);
  }

  // Base material
  if (CreateMaterial("PreviewDerived.ezMaterialAsset").Failed())
  {
    m_pDoc = pGraphDoc;
    CloseMaterial();
    return;
  }
  ezAssetDocument* pDerivedDoc = m_pDoc;

  {
    SetMaterialProperty("ShaderMode", 0);
    SetMaterialProperty("BaseMaterial", ezConversionUtils::ToString(pGraphDoc->GetGuid(), sGuid).GetData());
    TestPreviewColor(m_pDoc, "Set base material", white);

    // the derived material gets the parameter with its default value, which must not count as an override
    m_pDoc = pGraphDoc;
    SetNodeProperty("Param", "ParamName", "P3");
    SaveMaterial();
    SetShaderProperty("P3", ezColor(yellow));
    SaveMaterial();

    // materials that are already open don't inherit changed values automatically
    m_pDoc = pDerivedDoc;
    m_pDoc->UpdatePrefabs();
    TestPreviewColor(m_pDoc, "Inherit new parameter", yellow);
  }

  // Shader file
  if (CreateMaterial("PreviewFile.ezMaterialAsset").Succeeded())
  {
    ezAssetDocument* pFileDoc = m_pDoc;

    WritePreviewShader("float3(1, 0, 0)", "", "");
    SetMaterialProperty("ShaderMode", 1);
    SetMaterialProperty("Shader", "Preview.ezShader");
    SaveMaterial();
    TestPreviewColor(m_pDoc, "Use shader file", red);

    WritePreviewShader("GetMaterialData(P1).rgb", "Color P1 @Default(Color(0, 1, 0));", "COLOR4F(P1);");
    m_pApplication->m_pEditorApp->ReloadEngineResources();
    TestPreviewColor(m_pDoc, "Add parameter to shader file, reload", green);

    m_pDoc = pDerivedDoc;
    SetMaterialProperty("BaseMaterial", ezConversionUtils::ToString(pFileDoc->GetGuid(), sGuid).GetData());
    TestPreviewColor(m_pDoc, "Inherit shader file", green);

    WritePreviewShader("float3(0, 1, 1)", "", "");
    ExecuteDocumentAction("Asset.Transform", m_pDoc);
    TestPreviewColor(m_pDoc, "Modify inherited shader file, transform", cyan);

    m_pDoc = pFileDoc;
    CloseMaterial();
  }

  m_pDoc = pDerivedDoc;
  CloseMaterial();
  m_pDoc = pGraphDoc;
  CloseMaterial();
}
