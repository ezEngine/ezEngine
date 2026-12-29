#include <McpPlugin/McpPluginPCH.h>

#include <McpPlugin/Tools/McpRecordTool.h>

#include <Core/Interfaces/SoundInterface.h>
#include <Core/World/World.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/IO/MemoryStream.h>
#include <Foundation/System/Process.h>
#include <Foundation/Time/Clock.h>
#include <Foundation/Time/Timestamp.h>
#include <GameEngine/GameState/GameState.h>
#include <Texture/Image/Formats/ImageFileFormat.h>
#include <Texture/Image/Image.h>
#include <Texture/Image/ImageUtils.h>

// clang-format off
EZ_BEGIN_DYNAMIC_REFLECTED_TYPE(ezMcpRecordTool, 1, ezRTTIDefaultAllocator<ezMcpRecordTool>)
EZ_END_DYNAMIC_REFLECTED_TYPE;
// clang-format on

namespace
{
  constexpr ezUInt32 s_uiRecordToolMaxFrames = 7200;
  constexpr ezUInt32 s_uiRecordToolMaxPendingWrites = 8;
  constexpr ezTime s_RecordToolStallTimeout = ezTime::MakeFromSeconds(30);

  /// Encodes and writes one frame. Not ezGameApplicationBase::WriteScreenshotFile(), which logs every file.
  class ezMcpRecordWriteTask final : public ezTask
  {
  public:
    ezImage m_Image;
    ezString m_sPath;
    ezSizeU32 m_Size;
    bool m_bFailed = false;

  private:
    virtual void Execute() override
    {
      m_bFailed = Write().Failed();
    }

    ezResult Write()
    {
      if (m_Image.GetWidth() != m_Size.width || m_Image.GetHeight() != m_Size.height)
      {
        ezImage scaled;
        EZ_SUCCEED_OR_RETURN(ezImageUtils::Scale(m_Image, scaled, m_Size.width, m_Size.height));
        m_Image.ResetAndMove(std::move(scaled));
      }

      EZ_SUCCEED_OR_RETURN(m_Image.Convert(ezImageFormat::R8G8B8_UNORM_SRGB));

      const ezStringView sExtension = ezPathUtils::GetFileExtension(m_sPath);
      const ezImageFileFormat* pFormat = ezImageFileFormat::GetWriterFormat(sExtension);

      if (pFormat == nullptr)
        return EZ_FAILURE;

      ezContiguousMemoryStreamStorage storage;
      ezMemoryStreamWriter writer(&storage);
      EZ_SUCCEED_OR_RETURN(pFormat->WriteImage(writer, m_Image, sExtension));

      ezOSFile file;
      EZ_SUCCEED_OR_RETURN(file.Open(m_sPath, ezFileOpenMode::Write));
      return file.Write(storage.GetData(), storage.GetStorageSize64());
    }
  };

  /// frame_<digits>.jpg or .png, the names this tool writes.
  bool RecordToolIsFrameFile(ezStringView sName)
  {
    if (!sName.StartsWith_NoCase("frame_") || !(sName.EndsWith_NoCase(".jpg") || sName.EndsWith_NoCase(".png")))
      return false;

    const ezStringView sNumber(sName.GetStartPointer() + 6, sName.GetEndPointer() - 4);

    if (sNumber.IsEmpty())
      return false;

    for (auto it = sNumber.GetIteratorFront(); it.IsValid(); ++it)
    {
      if (!ezStringUtils::IsDecimalDigit(it.GetCharacter()))
        return false;
    }

    return true;
  }

  bool RecordToolGetNumber(const ezVariantDictionary& arguments, const char* szName, double& out_fValue)
  {
    const ezVariant* pValue = nullptr;
    if (!arguments.TryGetValue(szName, pValue) || !pValue->IsValid())
      return true;

    if (!pValue->IsNumber())
      return false;

    out_fValue = pValue->ConvertTo<double>();
    return true;
  }

  /// Picks the window the same way app_screenshot does.
  ezResult RecordToolFindWindow(const ezVariantDictionary& arguments, ezRegisteredWndHandle& out_hWindow, ezStringBuilder& out_sError)
  {
    ezWindowManager* pWinMan = ezWindowManager::GetSingleton();
    if (pWinMan == nullptr)
    {
      out_sError = "This process has no window manager, so there is no window to record.";
      return EZ_FAILURE;
    }

    ezHybridArray<ezRegisteredWndHandle, 4> windows;
    pWinMan->GetRegistered(windows);

    const ezStringBuilder sWantedName = ezMcpJson::GetString(arguments, "windowName");
    ezInt64 iWindow = ezMcpJson::GetInt(arguments, "window", 0);

    if (!sWantedName.IsEmpty())
    {
      iWindow = -1;

      for (ezUInt32 i = 0; i < windows.GetCount(); ++i)
      {
        if (pWinMan->GetName(windows[i]).FindSubString_NoCase(sWantedName) != nullptr)
        {
          iWindow = i;
          break;
        }
      }
    }

    if (iWindow < 0 || iWindow >= windows.GetCount())
    {
      out_sError.SetFormat("No such window. This process has {}; see 'windows' in app_info for their indices and names.", windows.GetCount());
      return EZ_FAILURE;
    }

    out_hWindow = windows[static_cast<ezUInt32>(iWindow)];

    if (pWinMan->GetOutputTarget(out_hWindow) == nullptr)
    {
      out_sError = "That window has no output target, so there is nothing to record.";
      return EZ_FAILURE;
    }

    return EZ_SUCCESS;
  }

  /// Creates the folder and makes sure no recording gets overwritten unintentionally.
  ezResult RecordToolPrepareFolder(ezStringView sFolder, bool bOverwrite, bool bSound, ezStringBuilder& out_sError)
  {
    if (ezOSFile::CreateDirectoryStructure(sFolder).Failed())
    {
      out_sError.SetFormat("Could not create the folder '{}'.", sFolder);
      return EZ_FAILURE;
    }

    ezDynamicArray<ezString> existing;

#if EZ_ENABLED(EZ_SUPPORTS_FILE_ITERATORS)
    ezStringBuilder sSearch = sFolder;
    sSearch.AppendPath("*");

    ezFileSystemIterator it;
    for (it.StartSearch(sSearch, ezFileSystemIteratorFlags::ReportFiles); it.IsValid(); it.Next())
    {
      const ezStringView sName = it.GetStats().m_sName;

      if (RecordToolIsFrameFile(sName) || (bSound && sName.IsEqual_NoCase("audio.wav")))
      {
        ezStringBuilder sPath = sFolder;
        sPath.AppendPath(sName);
        existing.PushBack(sPath);
      }
    }
#endif

    if (!existing.IsEmpty() && !bOverwrite)
    {
      out_sError.SetFormat("'{}' already contains a recording. Use another folder or pass 'overwrite':true.", sFolder);
      return EZ_FAILURE;
    }

    for (const ezString& sPath : existing)
    {
      if (ezOSFile::DeleteFile(sPath).Failed())
      {
        out_sError.SetFormat("Could not delete '{}'.", sPath);
        return EZ_FAILURE;
      }
    }

    return EZ_SUCCESS;
  }
} // namespace

ezMcpRecordTool::~ezMcpRecordTool()
{
  OnDeactivate();
}

void ezMcpRecordTool::OnDeactivate()
{
  if (m_bRecording)
  {
    Abort("The plugin was deactivated.");
  }

  m_Phase = Phase::Idle;

  if (m_ExecutionSubscription != 0)
  {
    if (ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance())
    {
      pApp->m_ExecutionEvents.RemoveEventHandler(m_ExecutionSubscription);
    }

    m_ExecutionSubscription = 0;
  }
}

void ezMcpRecordTool::GetSupportedTools(ezDynamicArray<ezMcpToolDesc>& out_tools) const
{
  ezMcpToolDesc& desc = out_tools.ExpandAndGetRef();
  desc.m_sName = "app_record";
  desc.m_sDescription =
    "Records the running game into an image sequence with an exact frame rate, however long each frame takes to render, and "
    "optionally the sound into a .wav file of the same length. Returns when done, with an ffmpeg command line that makes a video.\n"
    "For every video frame the game is advanced by 'stepsPerFrame' world updates with a fixed time step and held while the frame "
    "is captured, so the game runs slower than real time while recording. Afterwards clocks and simulation are as before, "
    "including a hold by game_step. Sound is mixed offline, nothing is heard on the speakers in the meantime.\n"
    "Input stays as it is during the recording, so press keys (input_set) before. Frames only happen while the game is running; "
    "in the editor's engine process that requires play-the-game. Don't resize or minimize the window while recording.";

  desc.m_sInputSchema = R"({"type":"object","properties":{"folder":{"type":"string","description":"Absolute folder to write to. Default: a new folder in the system temp folder."},"seconds":{"type":"number","description":"Length of the recording. Pass either this or 'frames'."},"frames":{"type":"number","description":"Number of video frames, at most 7200."},"fps":{"type":"number","description":"Video frame rate, 1 to 120. Default 30."},"stepsPerFrame":{"type":"number","description":"World updates per video frame, 1 to 16. Default: as many as needed for a time step of at most 1/60 s."},"maxWidth":{"type":"number","description":"Downscale to at most this width, keeping the aspect ratio. Default 1280. 0 for the full resolution."},"format":{"type":"string","enum":["jpg","png"],"description":"Default jpg."},"window":{"type":"number","description":"Which window to record, as its index in app_info's 'windows'. Default 0."},"windowName":{"type":"string","description":"Record the window whose name contains this, instead of picking by index."},"sound":{"type":"boolean","description":"Also write the sound to audio.wav. Default false."},"overwrite":{"type":"boolean","description":"Replace an existing recording in 'folder'."},"timeout":{"type":"number","description":"Give up after this many real seconds. Default 120 plus one per video frame."}}})";
}

void ezMcpRecordTool::Execute(ezStringView sToolName, const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  EZ_IGNORE_UNUSED(sToolName);

  if (m_Phase == Phase::Idle)
  {
    Begin(arguments, out_result);
    return;
  }

  // re-entered once per frame, see ezMcpToolResult::m_bNotFinished
  if (m_Phase != Phase::Done && m_Phase != Phase::Failed)
  {
    const ezTime tNow = ezTime::Now();

    if (tNow - m_Started >= m_Timeout)
    {
      Abort("Timed out.");
    }
    else if (tNow - m_LastProgress >= s_RecordToolStallTimeout)
    {
      Abort("No progress for 30 seconds. The window may be minimized, or the game is not rendering.");
    }
    else
    {
      out_result.m_bNotFinished = true;
      return;
    }
  }

  if (m_Phase == Phase::Failed)
  {
    out_result.SetError(m_sError);
  }
  else
  {
    WriteResult(out_result);
  }

  m_Phase = Phase::Idle;
}

void ezMcpRecordTool::Begin(const ezVariantDictionary& arguments, ezMcpToolResult& out_result)
{
  double fSeconds = 0;
  double fFrames = 0;
  double fFps = 30;
  double fStepsPerFrame = 0;
  double fMaxWidth = 1280;
  double fTimeout = 0;

  if (!RecordToolGetNumber(arguments, "seconds", fSeconds) || !RecordToolGetNumber(arguments, "frames", fFrames) || !RecordToolGetNumber(arguments, "fps", fFps) || !RecordToolGetNumber(arguments, "stepsPerFrame", fStepsPerFrame) || !RecordToolGetNumber(arguments, "maxWidth", fMaxWidth) || !RecordToolGetNumber(arguments, "timeout", fTimeout))
  {
    out_result.SetError("'seconds', 'frames', 'fps', 'stepsPerFrame', 'maxWidth' and 'timeout' must be numbers.");
    return;
  }

  if (arguments.Contains("seconds") == arguments.Contains("frames"))
  {
    out_result.SetError("Pass exactly one of 'seconds' or 'frames'.");
    return;
  }

  if (!(fFps >= 1 && fFps <= 120))
  {
    out_result.SetError("'fps' must be between 1 and 120.");
    return;
  }

  if (arguments.Contains("seconds"))
  {
    fFrames = fSeconds > 0 ? ezMath::Max(1.0, ezMath::Floor(fSeconds * fFps + 0.5)) : 0.0;
  }

  if (!(fFrames >= 1 && fFrames <= s_uiRecordToolMaxFrames) || fFrames != ezMath::Floor(fFrames))
  {
    ezStringBuilder sError;
    sError.SetFormat("A recording must have a whole number of 1 to {} video frames, not {}.", s_uiRecordToolMaxFrames, fFrames);
    out_result.SetError(sError);
    return;
  }

  if (arguments.Contains("stepsPerFrame"))
  {
    if (!(fStepsPerFrame >= 1 && fStepsPerFrame <= 16) || fStepsPerFrame != ezMath::Floor(fStepsPerFrame) || fFps * fStepsPerFrame < 10)
    {
      out_result.SetError("'stepsPerFrame' must be a whole number from 1 to 16, and large enough for a time step of at most 0.1 s.");
      return;
    }
  }
  else
  {
    fStepsPerFrame = ezMath::Ceil(60.0 / fFps - 0.001);
  }

  if (!(fMaxWidth == 0 || (fMaxWidth >= 16 && fMaxWidth <= 16384)))
  {
    out_result.SetError("'maxWidth' must be 0 or between 16 and 16384.");
    return;
  }

  ezStringBuilder sFormat = ezMcpJson::GetString(arguments, "format");
  sFormat.ToLower();

  if (sFormat.IsEmpty())
  {
    sFormat = "jpg";
  }

  if ((sFormat != "jpg" && sFormat != "png") || ezImageFileFormat::GetWriterFormat(sFormat) == nullptr)
  {
    out_result.SetError("'format' must be 'jpg' or 'png'.");
    return;
  }

  ezStringBuilder sError;
  ezRegisteredWndHandle hWindow;

  if (RecordToolFindWindow(arguments, hWindow, sError).Failed())
  {
    out_result.SetError(sError);
    return;
  }

  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
  ezGameState* pGameState = pApp != nullptr ? ezDynamicCast<ezGameState*>(pApp->GetActiveGameState()) : nullptr;
  ezWorld* pWorld = pGameState != nullptr ? pGameState->GetMainWorld() : nullptr;

  if (pWorld == nullptr)
  {
    out_result.SetError("No game state with a world is active, so there is nothing to record. In the editor's engine process start "
                        "play-the-game first; see game_info.");
    return;
  }

  ezStringBuilder sFolder = ezMcpJson::GetString(arguments, "folder");

  if (sFolder.IsEmpty())
  {
    ezStringBuilder sName;
    sName.SetFormat("Recordings/{}_{}", ezProcess::GetCurrentProcessID(), ezTimestamp::CurrentTimestamp().GetInt64(ezSIUnitOfTime::Millisecond));
    sFolder = ezOSFile::GetTempDataFolder(sName);
  }

  sFolder.MakeCleanPath();

  if (!sFolder.IsAbsolutePath())
  {
    ezStringBuilder sMessage;
    sMessage.SetFormat("'folder' must be an absolute path, not '{}'.", sFolder);
    out_result.SetError(sMessage);
    return;
  }

  const bool bSound = ezMcpJson::GetBool(arguments, "sound", false);

  if (RecordToolPrepareFolder(sFolder, ezMcpJson::GetBool(arguments, "overwrite", false), bSound, sError).Failed())
  {
    out_result.SetError(sError);
    return;
  }

  m_bSound = false;

  if (bSound)
  {
    ezSoundInterface* pSound = ezSingletonRegistry::GetSingletonInstance<ezSoundInterface>();

    if (pSound == nullptr || pSound->BeginOfflineRendering(m_uiSampleRate, m_uiNumChannels).Failed())
    {
      out_result.SetError("Sound can't be recorded: there is no sound system that supports offline rendering, or no audio device. "
                          "Record without 'sound'.");
      return;
    }

    // the size of a .wav file is limited to 4 GB
    const double fBytes = fFrames / fFps * m_uiSampleRate * m_uiNumChannels * sizeof(ezInt16);
    ezStringBuilder sWavPath = sFolder;
    sWavPath.AppendPath("audio.wav");

    if (fBytes > 4.0e9 || m_WavFile.Open(sWavPath, ezFileOpenMode::Write).Failed())
    {
      pSound->EndOfflineRendering();
      out_result.SetError("Could not create audio.wav, or it would be larger than 4 GB.");
      return;
    }

    m_bSound = true;
    m_uiSamplesWritten = 0;
    WriteWavHeader();
  }

  if (m_ExecutionSubscription == 0)
  {
    m_ExecutionSubscription = pApp->m_ExecutionEvents.AddEventHandler(ezMakeDelegate(&ezMcpRecordTool::ExecutionEventHandler, this));
  }

  const ezClock* pGlobal = ezClock::GetGlobalClock();
  const ezClock& worldClock = pWorld->GetClock();

  m_hWorld = pWorld->GetHandle();
  m_pGameState = pApp->GetActiveGameState();
  m_SavedGlobalClock = {pGlobal->GetPaused(), pGlobal->GetSpeed(), pGlobal->GetFixedTimeStep()};
  m_SavedWorldClock = {worldClock.GetPaused(), worldClock.GetSpeed(), worldClock.GetFixedTimeStep()};
  m_bSavedSimulation = pWorld->GetWorldSimulationEnabled();
  m_bRecording = true;

  m_sFolder = sFolder;
  m_sFormat = sFormat;
  m_hWindow = hWindow;
  m_uiFrames = static_cast<ezUInt32>(fFrames);
  m_uiStepsPerFrame = static_cast<ezUInt32>(fStepsPerFrame);
  m_uiMaxWidth = static_cast<ezUInt32>(fMaxWidth);
  m_fFps = fFps;
  m_Started = ezTime::Now();
  m_LastProgress = m_Started;
  m_Timeout = ezTime::MakeFromSeconds(fTimeout > 0 ? fTimeout : 120.0 + fFrames);
  m_uiFramesCaptured = 0;
  m_uiTotalSteps = 0;
  m_bSoundPending = false;
  m_CapturedSize = ezSizeU32(0, 0);
  m_OutputSize = ezSizeU32(0, 0);
  m_sWriteError.Clear();
  m_sError.Clear();

  Arm(*pWorld);
  out_result.m_bNotFinished = true;
}

void ezMcpRecordTool::Arm(ezWorld& ref_world)
{
  // The world stays still for this frame. The global clock is updated after present and input is read before the world update,
  // so from the next frame on both see the fixed step.
  ref_world.SetWorldSimulationEnabled(false);

  const ezTime timeStep = ezTime::MakeFromSeconds(1.0 / (m_fFps * m_uiStepsPerFrame));

  ezClock* pGlobal = ezClock::GetGlobalClock();
  pGlobal->SetFixedTimeStep(timeStep);
  pGlobal->SetSpeed(1.0);
  pGlobal->SetPaused(false);

  ezClock& worldClock = ref_world.GetClock();
  worldClock.SetFixedTimeStep(timeStep);
  worldClock.SetSpeed(1.0);
  worldClock.SetPaused(false);

  m_uiStepInFrame = 0;
  m_Phase = Phase::Arm;
}

ezWorld* ezMcpRecordTool::GetRecordedWorld() const
{
  ezGameApplicationBase* pApp = ezGameApplicationBase::GetGameApplicationBaseInstance();
  ezGameState* pGameState = pApp != nullptr ? ezDynamicCast<ezGameState*>(pApp->GetActiveGameState()) : nullptr;
  ezWorld* pWorld = pGameState != nullptr ? pGameState->GetMainWorld() : nullptr;

  if (pWorld == nullptr || pWorld->GetHandle() != m_hWorld || pApp->GetActiveGameState() != m_pGameState)
    return nullptr;

  return pWorld;
}

void ezMcpRecordTool::ExecutionEventHandler(const ezGameApplicationExecutionEvent& e)
{
  using Type = ezGameApplicationExecutionEvent::Type;

  if (e.m_Type == Type::BeforePresent && m_bDrainCapture)
  {
    ezWindowOutputTargetBase* pTarget = ezWindowManager::GetSingleton()->GetOutputTarget(m_hWindow);
    ezImage discarded;
    m_bDrainCapture = pTarget != nullptr && pTarget->WaitCaptureImage(discarded) == ezCaptureImageResult::Pending;
    return;
  }

  if (!m_bRecording || (e.m_Type != Type::BeforePresent && e.m_Type != Type::AfterPresent && e.m_Type != Type::AfterWorldUpdates))
    return;

  ezWorld* pWorld = GetRecordedWorld();

  if (pWorld == nullptr)
  {
    Abort("The game state or its world went away.");
    return;
  }

  if (e.m_Type == Type::BeforePresent)
  {
    BeforePresent();
  }
  else if (e.m_Type == Type::AfterPresent)
  {
    if (m_Phase == Phase::Arm)
    {
      pWorld->SetWorldSimulationEnabled(true);
      m_Phase = Phase::Stepping;
    }
  }
  else if (m_Phase == Phase::Stepping)
  {
    ++m_uiStepInFrame;
    ++m_uiTotalSteps;
    m_bSoundPending = m_bSound;
    m_LastProgress = ezTime::Now();

    if (m_uiStepInFrame >= m_uiStepsPerFrame)
    {
      ezClock::GetGlobalClock()->SetPaused(true);
      pWorld->SetWorldSimulationEnabled(false);
      m_Phase = Phase::StartCapture;
    }
  }
}

void ezMcpRecordTool::BeforePresent()
{
  // here the sound system has been updated with the state of this step
  if (m_bSoundPending)
  {
    m_bSoundPending = false;
    RenderSound();

    if (!m_bRecording)
      return;
  }

  if (m_Phase != Phase::StartCapture && m_Phase != Phase::WaitCapture)
    return;

  ezWindowOutputTargetBase* pTarget = ezWindowManager::GetSingleton()->GetOutputTarget(m_hWindow);

  if (pTarget == nullptr)
  {
    Abort("The window went away.");
    return;
  }

  if (m_Phase == Phase::StartCapture)
  {
    // The capture takes the image of the next frame. With multithreaded rendering that frame renders what was extracted now,
    // after the last step; without it, it renders the held state. Fails while another capture is running, then try again.
    if (pTarget->StartCaptureImage().Succeeded())
    {
      m_Phase = Phase::WaitCapture;
    }

    return;
  }

  ezImage image;
  const ezEnum<ezCaptureImageResult> res = pTarget->WaitCaptureImage(image);

  if (res == ezCaptureImageResult::Pending)
    return;

  if (res != ezCaptureImageResult::Ready)
  {
    Abort("A capture was discarded, the window's swap chain was not usable (minimized or resized).");
    return;
  }

  QueueWrite(std::move(image));

  if (!m_bRecording)
    return;

  m_LastProgress = ezTime::Now();

  if (m_uiFramesCaptured >= m_uiFrames)
  {
    Finish();
  }
  else
  {
    Arm(*GetRecordedWorld());
  }
}

void ezMcpRecordTool::QueueWrite(ezImage&& image)
{
  const ezSizeU32 size(image.GetWidth(), image.GetHeight());

  if (m_uiFramesCaptured == 0)
  {
    m_CapturedSize = size;
    m_OutputSize = size;

    if (m_uiMaxWidth > 0 && size.width > m_uiMaxWidth)
    {
      // even dimensions, as video encoders require them
      m_OutputSize.width = m_uiMaxWidth & ~1u;
      m_OutputSize.height = ezMath::Max(2u, static_cast<ezUInt32>((static_cast<ezUInt64>(size.height) * m_OutputSize.width) / size.width) & ~1u);
    }
  }
  else if (size != m_CapturedSize)
  {
    Abort("The window was resized during the recording.");
    return;
  }

  WaitForWrites(s_uiRecordToolMaxPendingWrites - 1);

  if (!m_sWriteError.IsEmpty())
  {
    Abort(m_sWriteError);
    return;
  }

  ezSharedPtr<ezMcpRecordWriteTask> pTask = EZ_DEFAULT_NEW(ezMcpRecordWriteTask);
  pTask->ConfigureTask("Write Recording Frame", ezTaskNesting::Never);
  pTask->m_Image.ResetAndMove(std::move(image));
  pTask->m_Size = m_OutputSize;

  ezStringBuilder sPath;
  sPath.SetFormat("{}/frame_{}.{}", m_sFolder, ezArgU(m_uiFramesCaptured, 5, true), m_sFormat);
  pTask->m_sPath = sPath;

  PendingWrite& write = m_PendingWrites.ExpandAndGetRef();
  write.m_pTask = pTask;
  write.m_Group = ezTaskSystem::StartSingleTask(pTask, ezTaskPriority::LongRunning);

  ++m_uiFramesCaptured;
}

void ezMcpRecordTool::WaitForWrites(ezUInt32 uiMaxRemaining)
{
  while (!m_PendingWrites.IsEmpty() && (m_PendingWrites.GetCount() > uiMaxRemaining || ezTaskSystem::IsTaskGroupFinished(m_PendingWrites.PeekFront().m_Group)))
  {
    ezTaskSystem::WaitForGroup(m_PendingWrites.PeekFront().m_Group);

    const ezMcpRecordWriteTask* pTask = static_cast<const ezMcpRecordWriteTask*>(m_PendingWrites.PeekFront().m_pTask.Borrow());

    if (pTask->m_bFailed)
    {
      ezStringBuilder sError;
      sError.SetFormat("Could not write '{}'.", pTask->m_sPath);
      m_sWriteError = sError;
    }

    m_PendingWrites.PopFront();
  }
}

void ezMcpRecordTool::RenderSound()
{
  ezSoundInterface* pSound = ezSingletonRegistry::GetSingletonInstance<ezSoundInterface>();

  // computed from the total, so that rounding doesn't accumulate
  const ezUInt64 uiTarget = static_cast<ezUInt64>(static_cast<double>(m_uiTotalSteps) * m_uiSampleRate / (m_fFps * m_uiStepsPerFrame) + 0.5);
  const ezUInt32 uiCount = static_cast<ezUInt32>(uiTarget - m_uiSamplesWritten);

  if (pSound == nullptr || pSound->RenderOffline(uiCount, m_Samples).Failed())
  {
    Abort("The sound system failed to render the sound.");
    return;
  }

  m_Samples16.SetCountUninitialized(m_Samples.GetCount());

  for (ezUInt32 i = 0; i < m_Samples.GetCount(); ++i)
  {
    m_Samples16[i] = static_cast<ezInt16>(ezMath::Clamp(m_Samples[i], -1.0f, 1.0f) * 32767.0f);
  }

  if (!m_Samples16.IsEmpty() && m_WavFile.Write(m_Samples16.GetData(), m_Samples16.GetCount() * sizeof(ezInt16)).Failed())
  {
    Abort("Could not write audio.wav.");
    return;
  }

  m_uiSamplesWritten = uiTarget;
}

void ezMcpRecordTool::WriteWavHeader()
{
  const ezUInt32 uiBlockAlign = m_uiNumChannels * sizeof(ezInt16);
  const ezUInt32 uiDataSize = static_cast<ezUInt32>(m_uiSamplesWritten * uiBlockAlign);

  ezUInt8 header[44];
  ezUInt32 uiPos = 0;

  // little endian
  auto Add = [&](ezUInt32 uiValue, ezUInt32 uiBytes)
  {
    for (ezUInt32 i = 0; i < uiBytes; ++i)
    {
      header[uiPos++] = static_cast<ezUInt8>(uiValue >> (i * 8));
    }
  };
  auto AddTag = [&](const char* szTag)
  {
    for (ezUInt32 i = 0; i < 4; ++i)
    {
      header[uiPos++] = static_cast<ezUInt8>(szTag[i]);
    }
  };

  AddTag("RIFF");
  Add(36 + uiDataSize, 4);
  AddTag("WAVE");
  AddTag("fmt ");
  Add(16, 4);
  Add(1, 2); // PCM
  Add(m_uiNumChannels, 2);
  Add(m_uiSampleRate, 4);
  Add(m_uiSampleRate * uiBlockAlign, 4);
  Add(uiBlockAlign, 2);
  Add(16, 2);
  AddTag("data");
  Add(uiDataSize, 4);

  m_WavFile.Write(header, sizeof(header)).IgnoreResult();
}

void ezMcpRecordTool::Cleanup()
{
  m_bRecording = false;
  m_bSoundPending = false;

  if (m_bSound)
  {
    if (ezSoundInterface* pSound = ezSingletonRegistry::GetSingletonInstance<ezSoundInterface>())
    {
      pSound->EndOfflineRendering();
    }

    // the header again, now with the final sizes
    m_WavFile.SetFilePosition(0, ezFileSeekMode::FromStart);
    WriteWavHeader();
    m_WavFile.Close();
  }

  WaitForWrites(0);

  ezClock* pGlobal = ezClock::GetGlobalClock();
  pGlobal->SetPaused(m_SavedGlobalClock.m_bPaused);
  pGlobal->SetSpeed(m_SavedGlobalClock.m_fSpeed);
  pGlobal->SetFixedTimeStep(m_SavedGlobalClock.m_FixedTimeStep);

  if (ezWorld* pWorld = GetRecordedWorld())
  {
    ezClock& worldClock = pWorld->GetClock();
    worldClock.SetPaused(m_SavedWorldClock.m_bPaused);
    worldClock.SetSpeed(m_SavedWorldClock.m_fSpeed);
    worldClock.SetFixedTimeStep(m_SavedWorldClock.m_FixedTimeStep);
    pWorld->SetWorldSimulationEnabled(m_bSavedSimulation);
  }
}

void ezMcpRecordTool::Finish()
{
  Cleanup();

  if (!m_sWriteError.IsEmpty())
  {
    m_sError = m_sWriteError;
    m_Phase = Phase::Failed;
    return;
  }

  m_Phase = Phase::Done;
}

void ezMcpRecordTool::Abort(ezStringView sReason)
{
  m_bDrainCapture = m_Phase == Phase::WaitCapture;

  Cleanup();

  ezStringBuilder sError;
  sError.SetFormat("Recording aborted: {} {} of {} video frames were written to '{}'.", sReason, m_uiFramesCaptured, m_uiFrames, m_sFolder);
  m_sError = sError;
  m_Phase = Phase::Failed;
}

void ezMcpRecordTool::WriteResult(ezMcpToolResult& out_result) const
{
  ezStringBuilder sPattern, sWav, sCommand;
  sPattern.SetFormat("frame_%05d.{}", m_sFormat);

  sCommand.SetFormat("ffmpeg -framerate {} -i \"{}/{}\"", m_fFps, m_sFolder, sPattern);

  if (m_bSound)
  {
    sWav.SetFormat("{}/audio.wav", m_sFolder);
    sCommand.AppendFormat(" -i \"{}\" -c:a aac", sWav);
  }

  sCommand.Append(" -c:v libx264 -pix_fmt yuv420p");

  // full resolution images can have odd dimensions
  if (m_OutputSize.width % 2 != 0 || m_OutputSize.height % 2 != 0)
  {
    sCommand.Append(" -vf \"crop=trunc(iw/2)*2:trunc(ih/2)*2\"");
  }

  sCommand.AppendFormat(" \"{}/recording.mp4\"", m_sFolder);

  ezMcpJsonWriter writer;
  writer.BeginObject();
  writer.AddVariableString("folder", m_sFolder);
  writer.AddVariableString("filePattern", sPattern);
  writer.AddVariableUInt32("frames", m_uiFramesCaptured);
  writer.AddVariableDouble("fps", m_fFps);
  writer.AddVariableUInt32("stepsPerFrame", m_uiStepsPerFrame);
  writer.AddVariableUInt32("width", m_OutputSize.width);
  writer.AddVariableUInt32("height", m_OutputSize.height);

  if (m_bSound)
  {
    writer.AddVariableString("soundFile", sWav);
    writer.AddVariableUInt32("sampleRate", m_uiSampleRate);
    writer.AddVariableUInt32("channels", m_uiNumChannels);
  }

  writer.AddVariableString("ffmpeg", sCommand);
  writer.EndObject();

  out_result.m_sText = writer.GetResult();
}
