#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Communication/Event.h>
#include <Foundation/Containers/Map.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Types/Variant.h>

/// This class holds a simple map that maps strings (keys) to strings (values), which represent certain stats.
///
/// This can be used by a game to store (and continuously update) information about the internal game state. Other tools can then
/// display this information in a convenient manner. For example the stats can be shown on screen. The data is also transmitted through
/// ezTelemetry, and the ezInspector tool will display the information.
class EZ_FOUNDATION_DLL ezStats
{
public:
  using MapType = ezMap<ezString, ezVariant>;

  /// Removes the stat with the given name.
  ///
  /// This will also send a 'remove' message through ezTelemetry, such that external tools can remove it from their list.
  ///
  /// In Shipping builds, this function does nothing. Arguments are still evaluated by the caller.
  static void RemoveStat(ezStringView sStatName);

  /// Sets the value of the given stat, adds it if it did not exist before.
  ///
  /// szStatName may contain slashes (but not backslashes) to define groups and subgroups, which can be used by tools such as ezInspector
  /// to display the stats in a hierarchical way.
  /// This function will also send the name and value of the stat through ezTelemetry, such that tools like ezInspector will show the
  /// changed value.
  ///
  /// In Shipping builds, this function does nothing. Arguments are still evaluated by the caller.
  static void SetStat(ezStringView sStatName, const ezVariant& value);

  /// Returns the value of the given stat. Returns an invalid ezVariant, if the stat did not exist before.
  static const ezVariant& GetStat(ezStringView sStatName) { return s_Stats[sStatName]; }

  /// Returns the entire map of stats, can be used to display them.
  static const MapType& GetAllStats() { return s_Stats; }

  /// The event data that is broadcast whenever a stat is changed.
  struct StatsEventData
  {
    /// Which type of event this is.
    enum EventType
    {
      Add,   ///< A variable has been set for the first time.
      Set,   ///< A variable has been changed.
      Remove ///< A variable that existed has been removed.
    };

    EventType m_EventType;
    ezStringView m_sStatName;
    ezVariant m_NewStatValue;
  };

  using ezEventStats = ezEvent<const StatsEventData&, ezMutex>;

  /// Adds an event handler that is called every time a stat is changed.
  static void AddEventHandler(ezEventStats::Handler handler) { s_StatsEvents.AddEventHandler(handler); }

  /// Removes a previously added event handler.
  static void RemoveEventHandler(ezEventStats::Handler handler) { s_StatsEvents.RemoveEventHandler(handler); }

private:
  static ezMutex s_Mutex;
  static MapType s_Stats;
  static ezEventStats s_StatsEvents;
};
