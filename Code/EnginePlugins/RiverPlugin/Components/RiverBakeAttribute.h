#pragma once

#include <Foundation/Reflection/Reflection.h>
#include <RiverPlugin/RiverPluginDLL.h>

/// Makes the property grid show a "Bake River" button next to the property.
class EZ_RIVERPLUGIN_DLL ezRiverBakeAttribute : public ezTypeWidgetAttribute
{
  EZ_ADD_DYNAMIC_REFLECTION(ezRiverBakeAttribute, ezTypeWidgetAttribute);
};
