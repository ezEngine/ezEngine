#pragma once

#include "../Common/ConstantBufferMacros.h"
#include "../Common/Platforms.h"

CONSTANT_BUFFER(ezContrastAdaptiveSharpeningConstants, 3)
{
  FLOAT1(SharpeningStrength);
};
