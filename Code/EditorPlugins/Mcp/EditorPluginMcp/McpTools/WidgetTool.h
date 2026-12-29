#pragma once

#include <Foundation/Time/Time.h>
#include <Mcp/McpTool.h>

/// Access to the editor's own user interface: images of its windows and panels, and the buttons of the property grid.
class ezMcpWidgetTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpWidgetTool, ezMcpToolProvider);

public:
  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  /// The one call that waits for the editor, see ezMcpToolResult::m_bNotFinished.
  struct PendingRequest
  {
    bool m_bActive = false;
    ezString m_sTool;
    ezVariantDictionary m_Arguments;
    ezTime m_Start;
    ezTime m_LastAttempt;
  };

  /// Sets out_bFirst when this is not a re-entry of the pending call. Fails when another call is waiting.
  ezResult BeginRequest(ezStringView sToolName, const ezVariantDictionary& arguments, bool& out_bFirst, ezMcpToolResult& out_result);
  void Wait(ezMcpToolResult& out_result);

  void ExecuteScreenshot(const ezVariantDictionary& arguments, bool bFirst, ezMcpToolResult& out_result);
  void ExecuteButtonClick(const ezVariantDictionary& arguments, bool bFirst, ezMcpToolResult& out_result);

  PendingRequest m_Pending;
  bool m_bClicking = false;
  ezUInt32 m_uiScreenshotCounter = 0;
};
