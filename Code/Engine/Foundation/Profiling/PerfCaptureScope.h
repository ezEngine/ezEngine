#pragma once

#include <Foundation/Basics.h>

/// Enables Linux perf recording for the lifetime of the scope.
///
/// Start perf with delayed recording and control/acknowledgment FIFOs, and provide their paths via
/// `EZ_PERF_CTL_FIFO` and `EZ_PERF_ACK_FIFO`. The scope does nothing without both variables or on other platforms.
class EZ_FOUNDATION_DLL ezPerfCaptureScope
{
public:
  ezPerfCaptureScope();
  ~ezPerfCaptureScope();

private:
  static void SendCommand(const char* szCommand);
};
