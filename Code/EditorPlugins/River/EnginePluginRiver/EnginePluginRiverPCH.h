#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Logging/Log.h>

// <StaticLinkUtil::StartHere>
// all include's before this will be left alone and not replaced by the StaticLinkUtil
// all include's AFTER this will be removed by the StaticLinkUtil and updated by what is actually used throughout the library

#include <EnginePluginRiver/EnginePluginRiverDLL.h>

#include <Core/ResourceManager/ResourceManager.h>
#include <Core/World/World.h>
#include <Foundation/Strings/StringBuilder.h>
