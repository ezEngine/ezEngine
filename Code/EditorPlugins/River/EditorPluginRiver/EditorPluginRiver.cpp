#include <EditorPluginRiver/EditorPluginRiverPCH.h>

#include <EditorPluginRiver/Widgets/RiverBakeWidget.moc.h>
#include <GuiFoundation/PropertyGrid/PropertyGridWidget.moc.h>
#include <RiverPlugin/Components/RiverBakeAttribute.h>

EZ_PLUGIN_ON_LOADED()
{
  ezQtPropertyGridWidget::GetFactory().RegisterCreator(ezGetStaticRTTI<ezRiverBakeAttribute>(), [](const ezRTTI* pRtti) -> ezQtPropertyWidget*
    { return new ezQtRiverBakeWidget(); });
}

EZ_PLUGIN_ON_UNLOADED()
{
  ezQtPropertyGridWidget::GetFactory().UnregisterCreator(ezGetStaticRTTI<ezRiverBakeAttribute>());
}
