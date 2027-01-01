#include <RiverPlugin/RiverPluginPCH.h>

#include <Core/WorldSerializer/WorldReader.h>
#include <Core/WorldSerializer/WorldWriter.h>
#include <RiverPlugin/Components/RiverMarkerComponents.h>

// clang-format off
EZ_BEGIN_COMPONENT_TYPE(ezRiverInflowComponent, 1, ezComponentMode::Static)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Extents", m_vExtents)->AddAttributes(new ezDefaultValueAttribute(ezVec3(3, 8, 3)), new ezClampValueAttribute(ezVec3(0.1f), ezVariant())),
    EZ_MEMBER_PROPERTY("Discharge", m_fDischarge)->AddAttributes(new ezDefaultValueAttribute(6.0f), new ezClampValueAttribute(0.0f, ezVariant()), new ezSuffixAttribute(" m^3/s")),
    EZ_MEMBER_PROPERTY("Speed", m_fSpeed)->AddAttributes(new ezDefaultValueAttribute(1.5f), new ezSuffixAttribute(" m/s")),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("River"),
    new ezBoxVisualizerAttribute("Extents", 1.0f, ezColorScheme::LightUI(ezColorScheme::Green)),
    new ezDirectionVisualizerAttribute(ezBasisAxis::PositiveX, 2.0f, ezColorScheme::LightUI(ezColorScheme::Green)),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_COMPONENT_TYPE;

EZ_BEGIN_COMPONENT_TYPE(ezRiverOutflowComponent, 1, ezComponentMode::Static)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Extents", m_vExtents)->AddAttributes(new ezDefaultValueAttribute(ezVec3(3, 10, 3)), new ezClampValueAttribute(ezVec3(0.1f), ezVariant())),
    EZ_MEMBER_PROPERTY("KeepWaterLevel", m_bKeepWaterLevel),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("River"),
    new ezBoxVisualizerAttribute("Extents", 1.0f, ezColorScheme::LightUI(ezColorScheme::Red)),
    new ezDirectionVisualizerAttribute(ezBasisAxis::PositiveX, 2.0f, ezColorScheme::LightUI(ezColorScheme::Red)),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_COMPONENT_TYPE;

EZ_BEGIN_COMPONENT_TYPE(ezRiverWaterfallComponent, 1, ezComponentMode::Static)
{
  EZ_BEGIN_PROPERTIES
  {
    EZ_MEMBER_PROPERTY("Width", m_fWidth)->AddAttributes(new ezDefaultValueAttribute(5.0f), new ezClampValueAttribute(0.0f, ezVariant()), new ezSuffixAttribute(" m")),
    EZ_MEMBER_PROPERTY("Strength", m_fStrength)->AddAttributes(new ezDefaultValueAttribute(1.0f), new ezClampValueAttribute(0.0f, 1.0f)),
  }
  EZ_END_PROPERTIES;
  EZ_BEGIN_ATTRIBUTES
  {
    new ezCategoryAttribute("River"),
    new ezCylinderVisualizerAttribute(ezBasisAxis::PositiveY, "Width", "", ezColorScheme::LightUI(ezColorScheme::Blue)),
    new ezDirectionVisualizerAttribute(ezBasisAxis::PositiveX, 2.0f, ezColorScheme::LightUI(ezColorScheme::Blue)),
  }
  EZ_END_ATTRIBUTES;
}
EZ_END_COMPONENT_TYPE;
// clang-format on

void ezRiverInflowComponent::SerializeComponent(ezWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);
  inout_stream.GetStream() << m_vExtents << m_fDischarge << m_fSpeed;
}

void ezRiverInflowComponent::DeserializeComponent(ezWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  inout_stream.GetStream() >> m_vExtents >> m_fDischarge >> m_fSpeed;
}

void ezRiverOutflowComponent::SerializeComponent(ezWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);
  inout_stream.GetStream() << m_vExtents << m_bKeepWaterLevel;
}

void ezRiverOutflowComponent::DeserializeComponent(ezWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  inout_stream.GetStream() >> m_vExtents >> m_bKeepWaterLevel;
}

void ezRiverWaterfallComponent::SerializeComponent(ezWorldWriter& inout_stream) const
{
  SUPER::SerializeComponent(inout_stream);
  inout_stream.GetStream() << m_fWidth << m_fStrength;
}

void ezRiverWaterfallComponent::DeserializeComponent(ezWorldReader& inout_stream)
{
  SUPER::DeserializeComponent(inout_stream);
  inout_stream.GetStream() >> m_fWidth >> m_fStrength;
}
