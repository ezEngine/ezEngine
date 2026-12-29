#pragma once

#include <McpPlugin/McpPluginDLL.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Core/World/Declarations.h>
#include <Foundation/Time/Time.h>
#include <Mcp/McpTool.h>

/// Looking into the running world: finding game objects, reading them, and recording values over time.
///
/// Objects are referred to across calls by a string 'go:<world>:<object>', both numbers in hex. It is the
/// world's handle plus the object's handle, so a handle that outlived its object or its world is detected
/// rather than resolving to something else.
class ezMcpWorldTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpWorldTool, ezMcpToolProvider);

public:
  ~ezMcpWorldTool();

  virtual void OnDeactivate() override;

  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  enum class ChannelKind : ezUInt8
  {
    Position,
    Rotation,
    Scale,
    Velocity,
    ComponentProperty,
  };

  struct Value
  {
    double m_Numbers[4] = {};
    ezString m_sText;
  };

  struct Channel
  {
    ChannelKind m_Kind = ChannelKind::Position;
    ezGameObjectHandle m_hObject;
    ezComponentHandle m_hComponent;
    ezString m_sProperty;
    ezString m_sComponentType;
    ezString m_sObject;             ///< the handle string
    ezString m_sLabel;
    ezUInt32 m_uiNumComponents = 0; ///< 0 for values that are recorded as text

    /// One entry per sample, starting with the first. Shorter than the list of times once the channel ended.
    ezDynamicArray<Value> m_Values;
    bool m_bEnded = false;
    ezString m_sEndReason;
  };

  enum class RecordState
  {
    Idle,
    Recording,
    Full,      ///< maxSamples reached, waiting for 'stop'
    WorldGone, ///< the world was destroyed, waiting for 'stop'
  };

  void ExecuteObjects(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);
  void ExecuteObjectGet(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);
  void ExecuteRecord(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);

  void RecordStart(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);
  void RecordStatus(ezMcpToolResult& out_result);
  void RecordStop(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);
  ezResult WriteCsv(ezStringView sPath) const;

  void ExecutionEventHandler(const ezGameApplicationExecutionEvent& e);
  void Sample();

  /// Reads the current value of a channel. Fails if the object, component or property is gone.
  static ezResult ReadChannel(ezWorld& ref_world, const Channel& channel, Value& out_value, ezUInt32& out_uiNumComponents, ezStringBuilder& out_sError);

  void Unsubscribe();
  void ResetRecording();

  RecordState m_State = RecordState::Idle;
  ezWorldHandle m_hWorld;
  ezDynamicArray<Channel> m_Channels;
  ezDynamicArray<double> m_Times; ///< seconds of world time since the start
  ezTime m_StartTime;
  ezTime m_LastWorldTime;
  ezTime m_NextSampleTime;
  ezTime m_Interval;
  ezUInt32 m_uiMaxSamples = 0;
  ezEventSubscriptionID m_Subscription = 0;
};
