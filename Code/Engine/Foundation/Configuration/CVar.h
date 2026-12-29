#pragma once

#include <Foundation/Communication/Event.h>
#include <Foundation/Configuration/Plugin.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Types/Bitflags.h>
#include <Foundation/Utilities/EnumerableClass.h>

class ezCVar;

/// Describes of which type a CVar is. Use that info to cast an ezCVar* to the proper derived class.
struct ezCVarType
{
  enum Enum
  {
    Int,    ///< Can cast the ezCVar* to ezCVarInt*
    Float,  ///< Can cast the ezCVar* to ezCVarFloat*
    Bool,   ///< Can cast the ezCVar* to ezCVarBool*
    String, ///< Can cast the ezCVar* to ezCVarString*
    ENUM_COUNT
  };
};

/// The flags that can be used on an ezCVar.
struct ezCVarFlags
{
  using StorageType = ezUInt8;

  enum Enum
  {
    None = 0,

    /// If this flag is set, the CVar will be stored on disk and loaded again.
    /// Otherwise all changes to it will be lost on shutdown.
    Save = EZ_BIT(0),

    /// If the CVar value is changed, the new value will not be visible by default, until SetToDelayedSyncValue() is called on it.
    /// This allows to finalize the value change at a specific sync point in code.
    /// When this flag is set the ezCVarEvent::DelayedSyncValueChanged will be broadcast.
    RequiresDelayedSync = EZ_BIT(1),

    ShowRequiresRestartMsg = EZ_BIT(2),

    /// Indicates that changing this CVar will only take effect after the proper subsystem has been reinitialized.
    /// This will always enforce the 'Save' flag as well.
    /// With this flag set, the 'Current' value never changes, unless 'SetToDelayedSyncValue' is called.
    RequiresRestart = Save | RequiresDelayedSync | ShowRequiresRestartMsg,

    /// By default CVars are not saved.
    Default = None
  };

  struct Bits
  {
    StorageType Save : 1;
    StorageType RequiresDelayedSync : 1;
    StorageType ShowRequiresRestartMsg : 1;
  };
};

EZ_DECLARE_FLAGS_OPERATORS(ezCVarFlags);

/// The data that is broadcast whenever a cvar is changed.
struct ezCVarEvent
{
  ezCVarEvent(ezCVar* pCVar)
    : m_pCVar(pCVar)
  {
  }

  enum Type
  {
    ValueChanged,            ///< Sent whenever the 'Current' value of the CVar is changed.
    DelayedSyncValueChanged, ///< Sent whenever the 'DelayedSync' value of the CVar changes. It might actually change back to the 'Current' value though.
    ListOfVarsChanged,       ///< A CVar was added or removed dynamically (not just by loading a plugin), some stuff may need to update its state
  };

  /// The type of this event.
  Type m_EventType = ValueChanged;

  /// Which CVar is involved. This is only for convenience, it is always the CVar on which the event is triggered.
  ezCVar* m_pCVar;
};

/// CVars are global variables that are used for configuring the engine.
///
/// The state of a CVar can be automatically stored when the application is shut down, and during reloading of plugins.
/// It will be restored again when the application starts again.
/// This makes it possible to use them to tweak code that is work in progress or to change global settings.
/// CVars are enumerable, which is why it is easy to present them in a console or a GUI at runtime, to allow modifying them
/// while the application is running.
/// It is very easy and convenient to temporarily add a CVar while some code is in development, to be able to try out different
/// approaches. However, one should throw out all unnecessary variables after such work is finished.
/// CVars are stored in one settings file per plugin. That means plugins can easily contain additional CVars for their own use
/// and their states are restored at plugin loading time, as well.
/// For the storage of CVars to work, the 'StorageFolder' must have been set. Also at startup the application should explicitly
/// load CVars via 'LoadCVars', once the filesystem is set up and the storage folder is configured.
/// The CVar system listens to events from the Plugin system, and it will automatically take care to serialize and deserialize
/// CVar values whenever plugins are loaded or unloaded.
/// CVars additionally allow to only change their visible value after a certain subsystem has been 'restarted', i.e. a user can
/// change the CVar value at runtime, but when the 'current' value is read, it will not have changed.
/// It will change however, once the application is restarted (such that code can initialize the engine with the correct values)
/// or after the corresponding subsystem explicitly sets the CVar to the updated value.
/// This is useful, e.g. for a screen resolution CVar, as changing this at runtime might be possible in a GUI, but the engine
/// might not support that without a restart.
/// Finally all CVars broadcast events when their value is changed, which can be used to listen to certain CVars and react
/// properly when their value changes.
class EZ_FOUNDATION_DLL ezCVar : public ezEnumerable<ezCVar>
{
  EZ_DECLARE_ENUMERABLE_CLASS(ezCVar);

public:
  /// Sets the path (folder) in which all CVar setting files should be stored.
  ///
  /// The path is used by SaveCVars and LoadCVars. However those functions will create one settings file per plugin,
  /// so \a szFolder must not be a file name, but only a path to a folder.
  ///
  /// After setting the storage folder, one should immediately load all CVars via LoadCVars.
  static void SetStorageFolder(ezStringView sFolder);

  /// Sets the files from which LoadCVars() reads project-provided default values.
  ///
  /// A value read from these replaces the CVar's ezCVarValue::Default, so the command line and the user's
  /// persisted values still override it. Same format as the persisted files, but these are never written
  /// by SaveCVars(), and the ezCVarFlags::Save flag is ignored while reading them.
  ///
  /// Earlier files win over later ones. Each CVar takes its default from these files only once, so a
  /// plugin loaded later still gets its defaults.
  static void SetProjectDefaultsFiles(ezArrayPtr<const ezString> files);

  static ezArrayPtr<const ezString> GetProjectDefaultsFiles() { return s_ProjectDefaultsFiles; }

  /// Searches all CVars for one with the given name. Returns nullptr if no CVar could be found. The name is case-insensitive.
  static ezCVar* FindCVarByName(ezStringView sName); // [tested]

  /// Stores all CVar values in files in the storage folder, that must have been set via 'SetStorageFolder'.
  ///
  /// For a temporarily changed CVar (see BeginTemporaryChange()) the value from before that change is stored.
  /// The same applies to SaveCVarsToFile() and GetProjectDefaultsFileContent().
  ///
  /// This function has no effect, if 'SetStorageFolder' has not been called, or the folder has been set to be empty.
  /// This function is also automatically called whenever plugin changes occur, or when the engine is shut down.
  /// So it might not be necessary to call this function manually at shutdown.
  static void SaveCVars(); // [tested]

  /// Stores all CVar values into the given file.
  ///
  /// This function works without setting a storage folder.
  /// If bIgnoreSaveFlag is set all CVars are saved whether they have the ezCVarFlags::Save set or not.
  ///
  /// \sa LoadCVarsFromFile()
  static void SaveCVarsToFile(ezStringView sPath, bool bIgnoreSaveFlag = false);

  /// Builds the text of the project defaults file with the given index (see SetProjectDefaultsFiles()),
  /// in the format that LoadCVarsFromFile() reads.
  ///
  /// Writing it is up to the caller, because that file usually lives in a data directory that is mounted
  /// read-only (e.g. use ezOSFile).
  ///
  /// Includes every CVar whose value differs from ezCVarValue::Default, plus every CVar that this exact
  /// file provided the default for, so rewriting the file neither loses nor duplicates anything. A value
  /// that a different defaults file provided is left to that file, unless it was changed since.
  static void GetProjectDefaultsFileContent(ezStringBuilder& out_sContent, ezUInt32 uiFileIndex);

  /// Calls LoadCVarsFromCommandLine() and then LoadCVarsFromFile()
  static void LoadCVars(bool bOnlyNewOnes = true, bool bSetAsCurrentValue = true); // [tested]

  /// Loads the CVars from the settings files in the storage folder.
  ///
  /// The CVars are loaded into the global system and thus automatically available everywhere after this call.
  /// Optionally they are returned via pOutCVars, so the caller knows which CVars have actually been
  /// loaded in this very step.
  ///
  /// This function has no effect, if the storage folder has not been set via 'SetStorageFolder' yet
  /// or it has been set to be empty.
  ///
  /// If \a bOnlyNewOnes is set, only CVars that no previous load actually assigned a value to are loaded.
  /// All other CVars stay unchanged, so whichever source sets a CVar first keeps it.
  /// If \a bSetAsCurrentValue is true, variables that are flagged as 'RequiresRestart', will be set
  /// to the restart value immediately ('SetToDelayedSyncValue' is called on them).
  /// Otherwise their 'Current' value will always stay unchanged and the value from disk will only be
  /// stored in the 'DelayedSync' value.
  /// Independent on the parameter settings, all CVar changes during loading will always trigger change events.
  ///
  ///
  /// \sa LoadCVarsFromCommandLine()
  static void LoadCVarsFromFile(bool bOnlyNewOnes = true, bool bSetAsCurrentValue = true, ezDynamicArray<ezCVar*>* pOutCVars = nullptr); // [tested]

  /// Loads all CVars from the given file. Does not account for any plug-in specific files.
  ///
  /// The CVars are loaded into the global system and thus automatically available everywhere after this call.
  /// Optionally they are returned via pOutCVars, so the caller knows which CVars have actually been
  /// loaded in this very step.
  ///
  /// This function works without setting a storage folder.
  ///
  /// If \a bOnlyNewOnes is set, only CVars that no previous load actually assigned a value to are loaded.
  /// All other CVars stay unchanged, so whichever source sets a CVar first keeps it.
  /// If \a bSetAsCurrentValue is true, variables that are flagged as 'RequiresRestart', will be set
  /// to the restart value immediately ('SetToDelayedSyncValue' is called on them).
  /// Otherwise their 'Current' value will always stay unchanged and the value from disk will only be
  /// stored in the 'DelayedSync' value.
  /// Independent on the parameter settings, all CVar changes during loading will always trigger change events.
  /// If bIgnoreSaveFlag is set all CVars are loaded whether they have the ezCVarFlags::Save set or not.
  ///
  /// \sa LoadCVarsFromCommandLine()
  /// \sa LoadCVarsFromFile()
  static void LoadCVarsFromFile(ezStringView sPath, bool bOnlyNewOnes = true, bool bSetAsCurrentValue = true, bool bIgnoreSaveFlag = false, ezDynamicArray<ezCVar*>* pOutCVars = nullptr);

  /// Similar to LoadCVarsFromFile() but tries to get the CVar values from the command line.
  ///
  /// The CVars are loaded into the global system and thus automatically available everywhere after this call.
  /// Optionally they are returned via pOutCVars, so the caller knows which CVars have actually been
  /// loaded in this very step.
  ///
  /// \note A CVar will only ever be loaded once. This function should be called before LoadCVarsFromFile(),
  /// otherwise it could get flagged as 'already loaded' even if the value was never taken from file or command line.
  static void LoadCVarsFromCommandLine(bool bOnlyNewOnes = true, bool bSetAsCurrentValue = true, ezDynamicArray<ezCVar*>* pOutCVars = nullptr); // [tested]

  /// Copies the 'DelayedSync' value into the 'Current' value.
  ///
  /// This change will not trigger a 'delayed sync value changed' event, but it might trigger a 'current value changed' event.
  /// Code that uses a CVar that is flagged as 'RequiresDelayedSync' for its initialization (and which is the reason, that that CVar
  /// is flagged as such) should always call this BEFORE it uses the CVar value.
  virtual void SetToDelayedSyncValue() = 0; // [tested]

  /// Returns the (display) name of the CVar.
  ezStringView GetName() const { return m_sName; } // [tested]

  /// Returns the type of the CVar.
  virtual ezCVarType::Enum GetType() const = 0; // [tested]

  /// Returns the description of the CVar.
  ezStringView GetDescription() const { return m_sDescription; } // [tested]

  /// Returns all the CVar flags.
  ezBitflags<ezCVarFlags> GetFlags() const { return m_Flags; } // [tested]

  /// Whether the value that would be persisted is still ezCVarValue::Default.
  ///
  /// That is the 'DelayedSync' value, or for a temporarily changed CVar the value from before that change.
  virtual bool IsAtDefaultValue() const = 0;

  /// Marks all following value changes as temporary, meaning they are never persisted.
  ///
  /// Remembers the current 'DelayedSync' value, which is what keeps being saved until the temporary change ends,
  /// and what EndTemporaryChange() restores. Calling this again while a temporary change is active keeps the
  /// value remembered by the first call.
  ///
  /// While active, the changed value is not saved, no matter which code set it. Loading a value for the CVar
  /// from a file or the command line ends the temporary change, the loaded value is then persisted as usual.
  virtual void BeginTemporaryChange() = 0; // [tested]

  /// Assigns the value from before BeginTemporaryChange() again. Does nothing if no temporary change is active.
  ///
  /// This is a regular assignment, so it broadcasts the usual events, and for CVars flagged 'RequiresDelayedSync'
  /// only the 'DelayedSync' value is restored.
  virtual void EndTemporaryChange() = 0; // [tested]

  /// Ends the temporary change but keeps the new value, which from now on is persisted as usual.
  void MakeTemporaryChangePermanent() { m_bIsTemporarilyChanged = false; } // [tested]

  /// Whether BeginTemporaryChange() was called and the change has not been ended yet.
  bool IsTemporarilyChanged() const { return m_bIsTemporarilyChanged; } // [tested]

  using CVarEvents = ezEvent<const ezCVarEvent&, ezMutex, ezStaticsAllocatorWrapper>;

  /// Code that needs to be execute whenever a cvar is changed can register itself here to be notified of such events.
  CVarEvents m_CVarEvents; // [tested]

  /// Broadcasts changes to ANY CVar. Thus code that needs to update when any one of them changes can use this to be notified.
  static ezEvent<const ezCVarEvent&> s_AllCVarEvents;

  /// Returns the name of the plugin which this CVar is declared in.
  ezStringView GetPluginName() const { return m_sPluginName; }

  /// Call this after creating or destroying CVars dynamically (not through loading plugins) to allow UIs to update their state.
  ///
  /// Broadcasts ezCVarEvent::ListOfVarsChanged.
  static void ListOfCVarsChanged(ezStringView sSetPluginNameTo);

protected:
  ezCVar(ezStringView sName, ezBitflags<ezCVarFlags> Flags, ezStringView sDescription);

  bool m_bIsTemporarilyChanged = false; ///< If true, ezCVarValue::BeforeTemporaryChange is persisted instead of 'DelayedSync'.

private:
  EZ_MAKE_SUBSYSTEM_STARTUP_FRIEND(Foundation, CVars);

  static void AssignSubSystemPlugin(ezStringView sPluginName);
  static void PluginEventHandler(const ezPluginEvent& EventData);

  /// Loads CVar values for the given vars from the given config file path. Returns the ezCVars which have actually been loaded.
  ///
  /// If uiDefaultsFileIndex is not ezInvalidIndex, the path is the project defaults file with that index
  /// (see SetProjectDefaultsFiles()): a loaded value then replaces the CVar's 'Default' value as well, and
  /// the CVar is marked with that index, so that no further defaults file touches it.
  static void LoadCVarsFromFileInternal(ezStringView path, const ezDynamicArray<ezCVar*>& vars, bool bSetAsCurrentValue, ezUInt32 uiDefaultsFileIndex, ezDynamicArray<ezCVar*>* pOutCVars);

  static void LoadProjectDefaults(bool bSetAsCurrentValue);

  /// Undoes what a project defaults file did to the 'Default' value.
  virtual void ResetDefaultValue() = 0;

  /// Stores the values of the given vars to the given config file path.
  static void SaveCVarsToFileInternal(ezStringView path, const ezDynamicArray<ezCVar*>& vars);

  static void WriteCVarsToStringInternal(ezStringBuilder& out_sContent, const ezDynamicArray<ezCVar*>& vars);

  bool m_bHasNeverBeenLoaded = true;      // next time 'LoadCVars' is called, its state will be changed
  ezUInt8 m_uiProjectDefaultsFile = 0xFF; // index into s_ProjectDefaultsFiles of the file that provided the 'Default' value, 0xFF for none
  ezStringView m_sName;
  ezStringView m_sDescription;
  ezStringView m_sPluginName;
  ezBitflags<ezCVarFlags> m_Flags;

  static ezString s_sStorageFolder;
  static ezHybridArray<ezString, 2> s_ProjectDefaultsFiles;
};

/// Each CVar stores several values internally. The 'Current' value is the most important one.
struct ezCVarValue
{
  enum Enum
  {
    Current,               ///< The value that should be used.
    Default,               ///< The value the CVar is considered to be unchanged at, and that it is reset to. A project defaults file (see SetProjectDefaultsFiles()) can replace it.
    HardcodedDefault,      ///< The value the CVar was constructed with. Unlike 'Default' this is never replaced.
    Stored,                ///< The value that was read from disk (or the default). Can be used to reset a CVar to the 'saved' state, if desired.
    DelayedSync,           ///< The state that will be stored for later. This is identical to 'Current' unless the 'RequiresDelayedSync' flag is set (in which case the 'Current' value only changes when the code requests so).
    BeforeTemporaryChange, ///< What is persisted while a temporary change is active (see ezCVar::BeginTemporaryChange()), meaningless otherwise.
    ENUM_COUNT
  };
};

/// [internal] Helper class to implement ezCVarInt, ezCVarFlag, ezCVarBool and ezCVarString.
template <typename Type, ezCVarType::Enum CVarType>
class ezTypedCVar : public ezCVar
{
public:
  ezTypedCVar(ezStringView sName, const Type& value, ezBitflags<ezCVarFlags> flags, ezStringView sDescription);

  /// Returns the 'current' value of the CVar. Same as 'GetValue(ezCVarValue::Current)'
  operator const Type&() const; // [tested]

  /// Returns the internal values of the CVar.
  const Type& GetValue(ezCVarValue::Enum val = ezCVarValue::Current) const; // [tested]

  /// Changes the CVar's value and broadcasts the proper events.
  ///
  /// Usually the 'Current' value is changed, unless the 'RequiresDelayedSync' flag is set.
  /// In that case only the 'DelayedSync' value is modified.
  void operator=(const Type& value); // [tested]

  virtual ezCVarType::Enum GetType() const override;
  virtual void SetToDelayedSyncValue() override;
  virtual void ResetDefaultValue() override { m_Values[ezCVarValue::Default] = m_Values[ezCVarValue::HardcodedDefault]; }
  virtual bool IsAtDefaultValue() const override { return GetPersistedValue() == m_Values[ezCVarValue::Default]; }
  virtual void BeginTemporaryChange() override;
  virtual void EndTemporaryChange() override;

  /// Checks whether a new value was set and now won't be visible until SetToDelayedSyncValue() is called.
  bool HasDelayedSyncValueChanged() const
  {
    return m_Values[ezCVarValue::Current] != m_Values[ezCVarValue::DelayedSync];
  }

private:
  friend class ezCVar;

  const Type& GetPersistedValue() const { return m_Values[m_bIsTemporarilyChanged ? ezCVarValue::BeforeTemporaryChange : ezCVarValue::DelayedSync]; }

  Type m_Values[ezCVarValue::ENUM_COUNT];
};

/// A CVar that stores a float value.
using ezCVarFloat = ezTypedCVar<float, ezCVarType::Float>;

/// A CVar that stores a bool value.
using ezCVarBool = ezTypedCVar<bool, ezCVarType::Bool>;

/// A CVar that stores an int value.
using ezCVarInt = ezTypedCVar<int, ezCVarType::Int>;

/// A CVar that stores a string.
using ezCVarString = ezTypedCVar<ezHybridString<32>, ezCVarType::String>;

#include <Foundation/Configuration/Implementation/CVar_inl.h>
