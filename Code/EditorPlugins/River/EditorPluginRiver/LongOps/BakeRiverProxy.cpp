#include <EditorPluginRiver/EditorPluginRiverPCH.h>

#include <EditorPluginRiver/LongOps/BakeRiverProxy.h>
#include <ToolsFoundation/Command/TreeCommands.h>
#include <ToolsFoundation/Document/DocumentManager.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezLongOpProxy_BakeRiver, 1, ezRTTIDefaultAllocator<ezLongOpProxy_BakeRiver>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

void ezLongOpProxy_BakeRiver::InitializeRegistered(const ezUuid& documentGuid, const ezUuid& componentGuid)
{
  m_DocumentGuid = documentGuid;
  m_ComponentGuid = componentGuid;
}

void ezLongOpProxy_BakeRiver::GetReplicationInfo(ezStringBuilder& out_sReplicationOpType, ezStreamWriter& ref_config)
{
  out_sReplicationOpType = "ezLongOpWorker_BakeRiver";
  ref_config << m_ComponentGuid;

  // '<scene>_data' next to the scene, where its layers are as well
  ezStringBuilder sFile;
  if (const ezDocument* pDocument = ezDocumentManager::GetDocumentByGuid(m_DocumentGuid))
  {
    ezStringBuilder sId;
    ezConversionUtils::ToString(m_ComponentGuid, sId);
    sId.Trim("{ }");

    sFile = pDocument->GetMainDocument()->GetDocumentPath();
    sFile.RemoveFileExtension();
    sFile.Append("_data");
    sFile.AppendPath(sId);
    sFile.Append(".ezRiver");
  }
  ref_config << sFile;

  if (!sFile.IsEmpty() && !ezQtEditorApp::GetSingleton()->MakePathDataDirectoryRelative(sFile))
    ezLog::Warning("The river file '{0}' is outside of the data directories of the project.", sFile);
  m_sRiverFile = sFile;
}

void ezLongOpProxy_BakeRiver::Finalize(ezResult result, const ezDataBuffer& resultData)
{
  if (result.Failed())
    return;

  ezQtEditorApp::GetSingleton()->ReloadEngineResources();

  const ezStringView sInfo(reinterpret_cast<const char*>(resultData.GetData()), resultData.GetCount());
  ezLog::Success("River baked: {0}", sInfo);

  ezDocument* pDocument = ezDocumentManager::GetDocumentByGuid(m_DocumentGuid);
  if (pDocument == nullptr || pDocument->GetObjectManager()->GetObject(m_ComponentGuid) == nullptr)
    return;

  ezCommandHistory* pHistory = pDocument->GetCommandHistory();
  pHistory->StartTransaction("Bake River");
  ezSetObjectPropertyCommand fileCmd;
  fileCmd.m_Object = m_ComponentGuid;
  fileCmd.m_sProperty = "RiverFile";
  fileCmd.m_NewValue = m_sRiverFile;
  ezSetObjectPropertyCommand infoCmd;
  infoCmd.m_Object = m_ComponentGuid;
  infoCmd.m_sProperty = "ResultInfo";
  infoCmd.m_NewValue = ezString(sInfo);
  if (pHistory->AddCommand(fileCmd).Succeeded() && pHistory->AddCommand(infoCmd).Succeeded())
    pHistory->FinishTransaction();
  else
    pHistory->CancelTransaction();
}
