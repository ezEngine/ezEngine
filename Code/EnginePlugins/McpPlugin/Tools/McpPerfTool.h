#pragma once

#include <McpPlugin/McpPluginDLL.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Time/Time.h>
#include <Mcp/McpTool.h>

/// Measures where the time of a number of frames goes, using the data of ezProfilingSystem.
class ezMcpPerfTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpPerfTool, ezMcpToolProvider);

public:
  ~ezMcpPerfTool();

  virtual void OnDeactivate() override;

  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  void ExecutionEventHandler(const ezGameApplicationExecutionEvent& e);
  void Evaluate(const ezVariantDictionary& arguments, ezMcpToolResult& out_result) const;
  void Reset();

  bool m_bWaiting = false;
  ezUInt32 m_uiFrames = 0;
  ezUInt64 m_uiFirstFrame = 0;   ///< ezProfilingSystem frame number of the first measured frame
  ezUInt64 m_uiCaptureFrame = 0; ///< frame at whose end the capture is taken
  ezTime m_WaitStarted;
  ezTime m_WaitTimeout;
  ezEventSubscriptionID m_Subscription = 0;
  ezUniquePtr<ezProfilingSystem::ProfilingData> m_pCapture;
};
