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
  ezSetObjectPropertyCommand cmd;
  cmd.m_Object = m_ComponentGuid;
  cmd.m_sProperty = "ResultInfo";
  cmd.m_NewValue = ezString(sInfo);
  if (pHistory->AddCommand(cmd).Succeeded())
    pHistory->FinishTransaction();
  else
    pHistory->CancelTransaction();
}
