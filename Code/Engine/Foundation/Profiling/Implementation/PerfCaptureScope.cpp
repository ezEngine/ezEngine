#include <Foundation/FoundationPCH.h>

#include <Foundation/Profiling/PerfCaptureScope.h>
#include <Foundation/Strings/StringUtils.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)
#  include <cstdlib>
#  include <fcntl.h>
#  include <unistd.h>
#endif

ezPerfCaptureScope::ezPerfCaptureScope()
{
  SendCommand("enable\n");
}

ezPerfCaptureScope::~ezPerfCaptureScope()
{
  SendCommand("disable\n");
}

void ezPerfCaptureScope::SendCommand(const char* szCommand)
{
#if EZ_ENABLED(EZ_PLATFORM_LINUX)
  static int s_iCtlFd = -2;
  static int s_iAckFd = -1;
  if (s_iCtlFd == -2)
  {
    s_iCtlFd = -1;
    const char* szCtlFifo = std::getenv("EZ_PERF_CTL_FIFO");
    const char* szAckFifo = std::getenv("EZ_PERF_ACK_FIFO");
    if (szCtlFifo != nullptr && szAckFifo != nullptr)
    {
      // perf keeps both FIFOs open read/write, so these calls don't block.
      s_iCtlFd = open(szCtlFifo, O_WRONLY | O_CLOEXEC);
      s_iAckFd = open(szAckFifo, O_RDONLY | O_CLOEXEC);
    }
  }

  if (s_iCtlFd < 0 || s_iAckFd < 0)
    return;

  if (write(s_iCtlFd, szCommand, ezStringUtils::GetStringElementCount(szCommand)) < 0)
    return;

  // Wait for perf to apply the command, so the capture window matches the scope.
  char szAck[16];
  EZ_IGNORE_UNUSED(read(s_iAckFd, szAck, sizeof(szAck)));
#else
  EZ_IGNORE_UNUSED(szCommand);
#endif
}
