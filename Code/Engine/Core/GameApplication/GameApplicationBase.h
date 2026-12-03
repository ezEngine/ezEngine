#pragma once

#include <Core/Configuration/PlatformProfile.h>
#include <Core/Console/ConsoleFunction.h>
#include <Core/GameApplication/WindowOutputTargetBase.h>
#include <Core/GameState/GameStateBase.h>
#include <Core/System/Window.h>
#include <Foundation/Application/Application.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Logging/HTMLWriter.h>
#include <Foundation/Types/UniquePtr.h>

class ezWindowBase;
struct ezWindowCreationDesc;
class ezWorld;

/// Allows custom code to inject logic at specific points during
/// initialization or during shutdown. The events are listed in
/// the order in which they typically happen.
struct ezGameApplicationStaticEvent
{
  enum class Type
  {
    AfterGameStateActivated,
    BeforeGameStateDeactivated
  };

  Type m_Type;
};

/// Events fired during game application execution phases.
///
/// Allows custom code to inject logic at specific update points during each frame.
/// The events are listed in the order in which they typically happen.
struct ezGameApplicationExecutionEvent
{
  enum class Type
  {
    BeginAppTick,        ///< Fired at the beginning of each application tick
    BeforeWorldUpdates,  ///< Fired before world updates are processed
    AfterWorldUpdates,   ///< Fired after world updates are completed
    BeforeUpdatePlugins, ///< Fired before plugin updates are processed
    AfterUpdatePlugins,  ///< Fired after plugin updates are completed
    BeforePresent,       ///< Fired before presenting rendered frames
    AfterPresent,        ///< Fired after presenting rendered frames
    EndAppTick,          ///< Fired at the end of each application tick
  };

  Type m_Type;
};

/// Defines different update modes for the game application.
enum class ezGameUpdateMode
{
  Skip,                 ///< Skip both updating and rendering
  Render,               ///< Only render, don't update input or game logic
  UpdateInputAndRender, ///< Process input, update game logic, and render
};

/// Base class for game applications that provides fundamental game loop and window management.
///
/// Extends ezApplication with game-specific functionality including game state management,
/// window creation, input handling, screenshot capture, and profiling. Serves as the foundation
/// for both standalone games and editor applications.
class EZ_CORE_DLL ezGameApplicationBase : public ezApplication
{
public:
  using SUPER = ezApplication;

  ezGameApplicationBase(ezStringView sAppName);
  ~ezGameApplicationBase();

  /// \name Basics
  ///@{

public:
  /// Returns the ezGameApplicationBase singleton
  static ezGameApplicationBase* GetGameApplicationBaseInstance() { return s_pGameApplicationBaseInstance; }

protected:
  static ezGameApplicationBase* s_pGameApplicationBaseInstance;

  ///@}
  /// \name Capturing Data
  ///@{

public:
  /// Does a profiling capture and writes it to disk at ':appdata'
  void TakeProfilingCapture();

  /// Schedules a screenshot of every window to be taken at the end of the frame.
  ///
  /// After taking a screenshot, StoreScreenshot() is executed, which may decide where to write the result to.
  void TakeScreenshot();

  /// Schedules a screenshot to be taken at the end of the frame, and writes it to the given file.
  ///
  /// Only the first window that gets presented is captured. The result does not go through StoreScreenshot(), it is written
  /// with WriteScreenshotFile() as soon as the capture is available (usually one or two frames later), and then
  /// OnScreenshotFileFinished() is called.
  ///
  /// A window can only do one capture at a time. If one is already in flight, this request starts after it,
  /// so the image then shows a later frame.
  void TakeScreenshotToFile(ezStringView sFilePath);

  /// Writes an image to a file, synchronously. The file extension determines the format.
  ///
  /// Converts ref_image to RGB8 (sRGB) in place, which drops the alpha channel.
  ///
  /// sFilePath can be absolute, then it does not have to be inside a data directory, or rooted (':appdata/...').
  /// Other relative paths are not supported. Missing folders are created. Logs the path on success, and the reason on failure.
  static ezResult WriteScreenshotFile(ezImage& ref_image, ezStringView sFilePath);

protected:
  /// Called with the result from taking a screenshot. The default implementation writes the image to disk at ':appdata/Screenshots'
  virtual void StoreScreenshot(ezImage&& image, ezStringView sContext = {});

  /// Called exactly once for every file that was requested with TakeScreenshotToFile(), unless the application shuts down before that.
  ///
  /// Identical paths that are requested again before their capture was started only count as one request.
  /// 'result' is EZ_FAILURE, if the image could not be captured or the file could not be written.
  virtual void OnScreenshotFileFinished(ezStringView sFilePath, ezResult result);

  /// Retrieves finished captures of the given output target and starts requested ones. Has to be called once per frame for each target.
  void ExecuteTakeScreenshot(ezWindowOutputTargetBase* pOutputTarget, ezStringView sContext = {});

  bool m_bTakeScreenshot = false;

private:
  struct ScreenshotCapture
  {
    const ezWindowOutputTargetBase* m_pOutputTarget = nullptr; ///< only used to identify the target, it may already be destroyed
    ezString m_sFile;                                          ///< empty: StoreScreenshot() decides
    bool m_bStarted = false;
    ezUInt32 m_uiStalledFrames = 0;                            ///< frames without any progress, see DiscardStalledScreenshots()
  };

  void QueueScreenshot(const ezWindowOutputTargetBase* pOutputTarget, ezStringView sFile);
  void DiscardStalledScreenshots();

  ezHybridArray<ezString, 1> m_ScreenshotFiles;             ///< TakeScreenshotToFile() requests that no output target has picked up yet
  ezHybridArray<ScreenshotCapture, 2> m_ScreenshotCaptures; ///< queued and in flight captures, in the order of their requests

protected:
  /// expose TakeScreenshot() as a console function
  ezConsoleFunction<void()> m_ConFunc_TakeScreenshot;

  ///@}
  /// \name Frame Captures
  ///@{

public:
  /// Schedules a frame capture if the corresponding plugin is loaded.
  ///
  /// If continuous capture mode is enabled the currently running frame capture is persisted (and not discarded).
  /// Otherwise, the next frame will be captured and persisted.
  void CaptureFrame();

  /// Controls if frame captures are taken continuously (without being persisted) or only on-demand.
  ///
  /// If continuous frame capture is enabled, calling CaptureFrame() will persist the result of the frame capture that is
  /// currently in progress. If continuous frame capture is disabled, CaptureFrame() will capture and persist the next frame.
  /// Note that continuous capture mode comes with a performance cost, but allows the user to decide on-the-fly if the current
  /// frame capture is to be persisted, e.g., when a unit test image comparison fails.
  void SetContinuousFrameCapture(bool bEnable);
  bool GetContinousFrameCapture() const;

  /// Get the absolute base output path for frame captures.
  virtual ezResult GetAbsFrameCaptureOutputPath(ezStringBuilder& ref_sOutputPath);

protected:
  void ExecuteFrameCapture(ezWindowHandle targetWindowHandle, ezStringView sContext = {});

  bool m_bContinuousFrameCapture = false;
  bool m_bCaptureFrame = false;

  /// expose CaptureFrame() as a console function
  ezConsoleFunction<void()> m_ConFunc_CaptureFrame;

  ///@}
  /// \name GameState
  ///@{
public:
  /// Creates and activates the game state for this application.
  ///
  /// If the application already has a world (such as the editor), it can pass this to the newly created game state.
  /// Otherwise the game state should create its own world.
  ///
  /// In the editor case, there are cases where a 'player start position' is specified, which can be used
  /// by the game state to place the player.
  ///
  /// Broadcasts local event: ezGameApplicationStaticEvent::AfterGameStateActivated
  /// Broadcasts global event: AfterGameStateActivation(ezGameStateBase*)
  void ActivateGameState(ezWorld* pWorld, ezStringView sStartPosition, const ezTransform& startPositionOffset);

  /// Deactivates and destroys the active game state.
  ///
  /// Broadcasts local event: ezGameApplicationStaticEvent::BeforeGameStateDeactivated
  /// Broadcasts global event: BeforeGameStateDeactivation(ezGameStateBase*)
  void DeactivateGameState();

  /// Returns the currently active game state. Could be nullptr.
  ezGameStateBase* GetActiveGameState() const { return m_pGameState.Borrow(); }

protected:
  /// Creates a game state for the application to use.
  ///
  /// The default implementation will query all available game states for the best match.
  /// By overriding this, one can also just create a specific game state directly.
  virtual ezUniquePtr<ezGameStateBase> CreateGameState();

  /// Allows to override whether a game state is created and activated at application startup.
  ///
  /// The default implementation just calls ActivateGameState(), but applications that run inside the editor override this to do nothing,
  /// as they only want the game state to become active during simulation, not during editing.
  virtual void ActivateGameStateAtStartup();

  ezUniquePtr<ezGameStateBase> m_pGameState;

  ///@}
  /// \name Platform Profile
  ///@{
public:
  /// Returns the ezPlatformProfile that has been loaded for this application
  const ezPlatformProfile& GetPlatformProfile() const { return m_PlatformProfile; }


protected:
  ezPlatformProfile m_PlatformProfile;

  ///@}
  /// \name Application Startup
  ///@{
protected:
  virtual ezResult BeforeCoreSystemsStartup() override;
  virtual void AfterCoreSystemsStartup() override;

  /// Returns the target of the 'project' special data directory.
  ///
  /// The return value of this function will be passed into ezFileSystem::SetSpecialDirectory.
  /// Afterwards, any path starting with the special directory marker (">project/") will point
  /// into this directory.
  virtual ezString FindProjectDirectory() const = 0;

  /// Returns the target of the 'base' data directory.
  ///
  /// Path needs to start with a special directory marker (">marker/").
  /// This is passed into the target of the 'base' data directory. Target defaults to ">sdk/Data/Base".
  virtual ezString GetBaseDataDirectoryPath() const;

  /// Returns the target of the 'project' data directory.
  ///
  /// Path needs to start with a special directory marker (">marker/").
  /// This is passed into the target of the 'project' data directory. Target defaults to ">project/".
  virtual ezString GetProjectDataDirectoryPath() const;

  /// Executes all 'BaseInit_' functions. Typically done very early, before core system startup
  virtual void ExecuteBaseInitFunctions();
  virtual void BaseInit_ConfigureLogging();

  ezEventSubscriptionID m_LogToConsoleID = 0;
  ezEventSubscriptionID m_LogToVsID = 0;
  ezEventSubscriptionID m_LogToTracingID = 0;
  ezEventSubscriptionID m_LogToHTML = 0;
  ezLogWriter::HTML m_LogHTML;

  /// Executes all 'Init_' functions. Typically done after core system startup
  virtual void ExecuteInitFunctions();
  virtual void Init_PlatformProfile_SetPreferred();
  virtual void Init_ConfigureTelemetry();
  virtual void Init_FileSystem_SetSpecialDirs();
  virtual void Init_LoadRequiredPlugins();
  virtual void Init_ConfigureAssetManagement();
  virtual void Init_FileSystem_ConfigureDataDirs();
  virtual void Init_LoadWorldModuleConfig();
  virtual void Init_LoadProjectPlugins();
  virtual void Init_PlatformProfile_LoadForRuntime();
  virtual void Init_ConfigureTags();
  virtual void Init_ConfigureCVars();
  virtual void Init_SetupGraphicsDevice() = 0;
  virtual void Init_SetupDefaultResources();

  ezEvent<const ezGameApplicationStaticEvent&> m_StaticEvents;

  ///@}
  /// \name Application Shutdown
  ///@{
protected:
  virtual void BeforeHighLevelSystemsShutdown() override;
  virtual void BeforeCoreSystemsShutdown() override;

  virtual void Deinit_ShutdownGraphicsDevice() = 0;
  virtual void Deinit_UnloadPlugins();
  virtual void Deinit_ShutdownLogging();

  ///@}
  /// \name Application Execution
  ///@{

public:
  virtual void Run() override;

  void RunOneFrame();

  ezCopyOnBroadcastEvent<const ezGameApplicationExecutionEvent&> m_ExecutionEvents;

  /// Lets a plugin report that it has work which nothing else is going to wake the app up for.
  ///
  /// Only relevant to an application whose main loop *blocks* when it has nothing to do. A game that
  /// free-runs never asks. The one that does is the editor's engine process, which normally sleeps
  /// until the editor sends it a message - a plugin listening on a socket there would otherwise not be
  /// serviced until the user happens to touch the editor.
  ///
  /// Returning true makes such an application come around again promptly instead of sleeping. Kept as a
  /// delegate so that neither side needs to know what the other's work is.
  ezDelegate<bool()> m_HasPendingExternalWork;

  ezTime GetFrameTime() const { return m_FrameTime; }

  /// The overridden version also quits the application when the active game state signals to quit.
  virtual bool ShouldApplicationQuit() const override;

protected:
  virtual ezGameUpdateMode GetGameUpdateMode() const { return ezGameUpdateMode::UpdateInputAndRender; }

  void Run_InputUpdate();

  /// Override this to do custom input handling on the application level.
  ///
  /// This is executed before ezGameState::ProcessInput().
  /// If it returns true, the game state also gets to process input, otherwise it is skipped.
  virtual bool Run_ProcessApplicationInput();

  /// This function can be used to acquire a new window from a swap-chain or do any other update operations on windows before the multi-threaded rendering and update phase starts.
  virtual void Run_AcquireImage();

  virtual void Run_WorldUpdateAndRender() = 0;
  virtual void Run_BeforeWorldUpdate();
  virtual void Run_AfterWorldUpdate();
  virtual void Run_UpdatePlugins();
  /// This function can be used to present the final image to a window. It is run at the end of the rendering phase. It can also be used to inspect the swap-chain e.g. for screenshot purposes before presenting.
  virtual void Run_PresentImage();
  virtual void Run_FinishFrame();

  void UpdateFrameTime();

  ezTime m_FrameTime;
  ///@}
};
