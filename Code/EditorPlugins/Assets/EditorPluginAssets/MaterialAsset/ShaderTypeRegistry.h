#pragma once

#include <Foundation/Basics.h>
#include <Foundation/Configuration/Singleton.h>
#include <Foundation/Configuration/Startup.h>
#include <Foundation/Serialization/AbstractObjectGraph.h>
#include <Foundation/Strings/String.h>
#include <Foundation/Time/Timestamp.h>

struct ezPhantomRttiManagerEvent;
struct ezPluginEvent;

class ezShaderTypeRegistry
{
  EZ_DECLARE_SINGLETON(ezShaderTypeRegistry);

public:
  ezShaderTypeRegistry();
  ~ezShaderTypeRegistry();

  /// Returns the phantom type that contains the material parameters of the given shader. The type is updated, if the shader file has changed.
  ///
  /// If bAllowMissingFile is set and the file doesn't exist (yet), a type without any properties is returned.
  /// The next call after the file was created will then patch the type and all its instances. In this case sShaderPath has to be absolute.
  const ezRTTI* GetShaderType(ezStringView sShaderPath, bool bAllowMissingFile = false);
  const ezRTTI* GetShaderBaseType() const { return m_pBaseType; }

private:
  EZ_MAKE_SUBSYSTEM_STARTUP_FRIEND(EditorFramework, ShaderTypeRegistry);

  struct ShaderData
  {
    ShaderData() = default;

    ezString m_sShaderPath;
    ezString m_sAbsShaderPath;
    ezTimestamp m_fileModifiedTime;
    const ezRTTI* m_pType = nullptr;
  };
  void UpdateShaderType(ShaderData& data, bool bAllowMissingFile = false);

  void RegisterBaseType();
  void PhantomTypeRegistryEventHandler(const ezPhantomRttiManagerEvent& e);

  void PluginEventHandler(const ezPluginEvent& e);

  ezMap<ezString, ShaderData> m_ShaderTypes;
  const ezRTTI* m_pBaseType = nullptr;
};
