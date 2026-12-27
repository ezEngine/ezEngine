#pragma once

#include <McpPlugin/McpPluginDLL.h>

#include <Core/GameApplication/GameApplicationBase.h>
#include <Core/Graphics/Camera.h>
#include <Core/World/Declarations.h>
#include <Foundation/Math/Mat4.h>
#include <Mcp/McpTool.h>

class ezGameState;

/// Reading the game's main camera, and taking it over to look at something from elsewhere.
///
/// The override is applied after the world update, i.e. after ezGameState::ConfigureMainCamera(), and the
/// game's own camera state is put back before the frame is presented. Game code therefore keeps seeing and
/// controlling its own camera, only rendering sees the override.
class ezMcpCameraTool : public ezMcpToolProvider
{
  EZ_ADD_DYNAMIC_REFLECTION(ezMcpCameraTool, ezMcpToolProvider);

public:
  ~ezMcpCameraTool();

  virtual void OnDeactivate() override;

  virtual void GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const override;
  virtual void Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result) override;

private:
  struct Pose
  {
    ezVec3 m_vPosition = ezVec3::MakeZero();
    ezVec3 m_vForward = ezVec3(1, 0, 0);
    ezVec3 m_vUp = ezVec3(0, 0, 1);
  };

  struct Lens
  {
    ezCameraMode::Enum m_Mode = ezCameraMode::None;
    float m_fFovOrDim = 0;
    float m_fNear = 0;
    float m_fFar = 0;
  };

  struct Override
  {
    bool m_bFollow = false;

    // following an object
    ezWorldHandle m_hWorld;
    ezGameObjectHandle m_hObject;
    ezString m_sObject;
    ezString m_sObjectName;
    ezVec3 m_vOffset = ezVec3::MakeZero();
    ezVec3 m_vLookOffset = ezVec3::MakeZero();
    bool m_bObjectSpace = false;

    // fixed
    bool m_bHasTarget = false;
    ezVec3 m_vTarget = ezVec3::MakeZero();

    // zero means: what the game uses
    float m_fFov = 0;
    float m_fNear = 0;
    float m_fFar = 0;
  };

  void ExecuteGet(ezMcpToolResult& out_result);
  void ExecuteSet(const ezVariantDictionary& arguments, ezMcpToolResult& out_result);

  /// Updates m_Pose. Keeps the previous one if the followed object is gone.
  void UpdatePose(ezGameState& ref_gameState);
  Lens ComputeLens(const ezCamera& camera) const;

  void ExecutionEventHandler(const ezGameApplicationExecutionEvent& e);
  void Apply();
  void Restore();
  void Release();

  bool m_bActive = false;
  Override m_Override;
  Pose m_Pose;
  bool m_bObjectLost = false;

  /// Only compared, never dereferenced: tells whether the override belongs to the current game state.
  const ezGameState* m_pGameState = nullptr;

  // the game's camera state while the override is applied
  bool m_bApplied = false;
  ezMat4 m_GameViewMatrix;
  Lens m_GameLens;

  ezEventSubscriptionID m_ExecutionSubscription = 0;
};
