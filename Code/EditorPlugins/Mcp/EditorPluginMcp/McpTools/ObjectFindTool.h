#pragma once

#include <Mcp/McpTool.h>

/// Searches the whole object hierarchy of an open document for objects matching a set of filters.
///
/// Read only. Walking a large scene with object_tree takes many calls, this answers in one, with paging.
class ezMcpObjectFindTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpObjectFindTool, ezMcpToolProvider);

public:
  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;
};
