#pragma once

#include <Core/CoreDLL.h>
#include <Core/ResourceManager/Implementation/Declarations.h>
#include <Foundation/Reflection/Reflection.h>
#include <Foundation/Strings/String.h>

/// If this is set to EZ_ON, stack traces are recorded for every resource handle.
///
/// This can be used to find the places that create resource handles but do not properly clean them up.
#define EZ_RESOURCEHANDLE_STACK_TRACES EZ_OFF

class ezResource;

template <typename T>
class ezResourceLock;

template <typename T>
class ezBorrowedResourceHandle;

// These out-of-line helper functions allow to forward declare resource handles without knowledge about the resource class.
EZ_CORE_DLL void IncreaseResourceRefCount(ezResource* pResource, const void* pOwner);
EZ_CORE_DLL void DecreaseResourceRefCount(ezResource* pResource, const void* pOwner);

#if EZ_ENABLED(EZ_RESOURCEHANDLE_STACK_TRACES)
EZ_CORE_DLL void MigrateResourceRefCount(ezResource* pResource, const void* pOldOwner, const void* pNewOwner);
#else
EZ_ALWAYS_INLINE void MigrateResourceRefCount(ezResource* pResource, const void* pOldOwner, const void* pNewOwner)
{
  EZ_IGNORE_UNUSED(pResource);
  EZ_IGNORE_UNUSED(pOldOwner);
  EZ_IGNORE_UNUSED(pNewOwner);
}
#endif

/// The typeless implementation of resource handles. A typed interface is provided by ezTypedResourceHandle.
class EZ_CORE_DLL ezTypelessResourceHandle
{
public:
  EZ_ALWAYS_INLINE ezTypelessResourceHandle() = default;

  /// [internal] Increases the refcount of the given resource.
  ezTypelessResourceHandle(ezResource* pResource);

  /// Increases the refcount of the given resource
  EZ_ALWAYS_INLINE ezTypelessResourceHandle(const ezTypelessResourceHandle& rhs)
  {
    m_pResource = rhs.m_pResource;

    if (m_pResource)
    {
      IncreaseResourceRefCount(m_pResource, this);
    }
  }

  /// Move constructor, no refcount change is necessary.
  EZ_ALWAYS_INLINE ezTypelessResourceHandle(ezTypelessResourceHandle&& rhs)
  {
    m_pResource = rhs.m_pResource;
    rhs.m_pResource = nullptr;

    if (m_pResource)
    {
      MigrateResourceRefCount(m_pResource, &rhs, this);
    }
  }

  /// Releases any referenced resource.
  EZ_ALWAYS_INLINE ~ezTypelessResourceHandle() { Invalidate(); }

  /// Returns whether the handle stores a valid pointer to a resource.
  EZ_ALWAYS_INLINE bool IsValid() const { return m_pResource != nullptr; }

  /// Clears any reference to a resource and reduces its refcount.
  void Invalidate();

  /// Returns the Resource ID hash of the exact resource that this handle points to, without acquiring the resource.
  /// The handle must be valid.
  ezUInt64 GetResourceIDHash() const;

  /// Returns the Resource ID of the exact resource that this handle points to, without acquiring the resource.
  /// If the handle is not valid, an empty string is returned.
  ezStringView GetResourceID() const;

  /// The returns the resource description, if available, otherwise the resource ID.
  /// This is mainly for logging, where you want the more user friendly description, but the ID, if no description is available.
  /// If the handle is not valid, an empty string is returned.
  ezStringView GetResourceIdOrDescription() const;

  /// Releases the current reference and increases the refcount of the given resource.
  void operator=(const ezTypelessResourceHandle& rhs);

  /// Move operator, no refcount change is necessary.
  void operator=(ezTypelessResourceHandle&& rhs);

  /// Checks whether the two handles point to the same resource.
  EZ_ALWAYS_INLINE bool operator==(const ezTypelessResourceHandle& rhs) const { return m_pResource == rhs.m_pResource; }

  /// Checks whether the two handles point to the same resource.
  EZ_ALWAYS_INLINE bool operator!=(const ezTypelessResourceHandle& rhs) const { return m_pResource != rhs.m_pResource; }

  /// For storing handles as keys in maps
  EZ_ALWAYS_INLINE bool operator<(const ezTypelessResourceHandle& rhs) const { return m_pResource < rhs.m_pResource; }

  /// Checks whether the handle points to the given resource.
  EZ_ALWAYS_INLINE bool operator==(const ezResource* rhs) const { return m_pResource == rhs; }

  /// Checks whether the handle points to the given resource.
  EZ_ALWAYS_INLINE bool operator!=(const ezResource* rhs) const { return m_pResource != rhs; }

  /// Returns the type information of the resource or nullptr if the handle is invalid.
  const ezRTTI* GetResourceType() const;

protected:
  ezResource* m_pResource = nullptr;

private:
  // you must go through the resource manager to get access to the resource pointer
  friend class ezResourceManager;
  friend class ezResourceHandleWriteContext;
  friend class ezResourceHandleReadContext;
  friend class ezResourceHandleStreamOperations;

  template <typename T>
  friend class ezBorrowedResourceHandle;
};

template <>
struct ezHashHelper<ezTypelessResourceHandle>
{
  EZ_ALWAYS_INLINE static ezUInt32 Hash(const ezTypelessResourceHandle& value) { return ezHashingUtils::StringHashTo32(value.GetResourceIDHash()); }

  EZ_ALWAYS_INLINE static bool Equal(const ezTypelessResourceHandle& a, const ezTypelessResourceHandle& b) { return a == b; }
};

/// The ezTypedResourceHandle controls access to an ezResource.
///
/// All resources must be referenced using ezTypedResourceHandle instances (instantiated with the proper resource type as the template
/// argument). You must not store a direct pointer to a resource anywhere. Instead always store resource handles. To actually access a
/// resource, use ezResourceManager::BeginAcquireResource and ezResourceManager::EndAcquireResource after you have finished using it.
///
/// ezTypedResourceHandle implements reference counting on resources. It also allows to redirect resources to fallback resources when they
/// are not yet loaded (if possible).
///
/// As long as there is one resource handle that references a resource, it is considered 'in use' and thus might not get unloaded.
/// So be careful where you store resource handles.
/// If necessary you can call Invalidate() to clear a resource handle and thus also remove the reference to the resource.
template <typename RESOURCE_TYPE>
class ezTypedResourceHandle
{
public:
  using ResourceType = RESOURCE_TYPE;

  /// A default constructed handle is invalid and does not reference any resource.
  ezTypedResourceHandle() = default;

  /// Increases the refcount of the given resource.
  explicit ezTypedResourceHandle(ResourceType* pResource)
    : m_hTypeless(pResource)
  {
  }

  /// Creates an owning handle to the resource that hBorrowed references, which increases its refcount.
  ///
  /// Explicit, so that every place that turns a borrowed handle into a reference is visible.
  explicit ezTypedResourceHandle(const ezBorrowedResourceHandle<ResourceType>& hBorrowed)
    : m_hTypeless(hBorrowed.m_pResource)
  {
  }

  /// Increases the refcount of the given resource.
  ezTypedResourceHandle(const ezTypedResourceHandle<ResourceType>& rhs)
    : m_hTypeless(rhs.m_hTypeless)
  {
  }

  /// Move constructor, no refcount change is necessary.
  ezTypedResourceHandle(ezTypedResourceHandle<ResourceType>&& rhs)
    : m_hTypeless(std::move(rhs.m_hTypeless))
  {
  }

  template <typename BaseOrDerivedType>
  ezTypedResourceHandle(const ezTypedResourceHandle<BaseOrDerivedType>& rhs)
    : m_hTypeless(rhs.m_hTypeless)
  {
    static_assert(std::is_base_of<ResourceType, BaseOrDerivedType>::value || std::is_base_of<BaseOrDerivedType, ResourceType>::value, "Only related types can be assigned to handles of this type");

#if EZ_ENABLED(EZ_COMPILE_FOR_DEBUG)
    if (std::is_base_of<BaseOrDerivedType, ResourceType>::value)
    {
      EZ_ASSERT_DEBUG(rhs.IsValid(), "Cannot cast invalid base handle to derived type!");
      ezResourceLock<BaseOrDerivedType> lock(rhs, ezResourceAcquireMode::PointerOnly);
      EZ_ASSERT_DEBUG(ezDynamicCast<const ResourceType*>(lock.GetPointer()) != nullptr, "Types are not related!");
    }
#endif
  }

  /// Releases the current reference and increases the refcount of the given resource.
  void operator=(const ezTypedResourceHandle<ResourceType>& rhs) { m_hTypeless = rhs.m_hTypeless; }

  /// Move operator, no refcount change is necessary.
  void operator=(ezTypedResourceHandle<ResourceType>&& rhs) { m_hTypeless = std::move(rhs.m_hTypeless); }

  /// Checks whether the two handles point to the same resource.
  EZ_ALWAYS_INLINE bool operator==(const ezTypedResourceHandle<ResourceType>& rhs) const { return m_hTypeless == rhs.m_hTypeless; }

  /// Checks whether the two handles point to the same resource.
  EZ_ALWAYS_INLINE bool operator!=(const ezTypedResourceHandle<ResourceType>& rhs) const { return m_hTypeless != rhs.m_hTypeless; }

  /// For storing handles as keys in maps
  EZ_ALWAYS_INLINE bool operator<(const ezTypedResourceHandle<ResourceType>& rhs) const { return m_hTypeless < rhs.m_hTypeless; }

  /// Checks whether the handle points to the given resource.
  EZ_ALWAYS_INLINE bool operator==(const ezResource* rhs) const { return m_hTypeless == rhs; }

  /// Checks whether the handle points to the given resource.
  EZ_ALWAYS_INLINE bool operator!=(const ezResource* rhs) const { return m_hTypeless != rhs; }


  /// Returns the corresponding typeless resource handle.
  EZ_ALWAYS_INLINE operator const ezTypelessResourceHandle() const { return m_hTypeless; }

  /// Returns the corresponding typeless resource handle.
  EZ_ALWAYS_INLINE operator ezTypelessResourceHandle() { return m_hTypeless; }

  /// Returns whether the handle stores a valid pointer to a resource.
  EZ_ALWAYS_INLINE bool IsValid() const { return m_hTypeless.IsValid(); }

  /// Returns whether the handle stores a valid pointer to a resource.
  EZ_ALWAYS_INLINE explicit operator bool() const { return m_hTypeless.IsValid(); }

  /// Clears any reference to a resource and reduces its refcount.
  EZ_ALWAYS_INLINE void Invalidate() { m_hTypeless.Invalidate(); }

  /// Returns the Resource ID hash of the exact resource that this handle points to, without acquiring the resource.
  /// The handle must be valid.
  EZ_ALWAYS_INLINE ezUInt64 GetResourceIDHash() const { return m_hTypeless.GetResourceIDHash(); }

  /// Returns the Resource ID of the exact resource that this handle points to, without acquiring the resource.
  /// The handle must be valid.
  EZ_ALWAYS_INLINE ezStringView GetResourceID() const { return m_hTypeless.GetResourceID(); }

  /// The returns the resource description, if available, otherwise the resource ID.
  /// This is mainly for logging, where you want the more user friendly description, but the ID, if no description is available.
  /// If the handle is not valid, an empty string is returned.
  EZ_ALWAYS_INLINE ezStringView GetResourceIdOrDescription() const { return m_hTypeless.GetResourceIdOrDescription(); }

  /// Attempts to copy the given typeless handle to this handle.
  ///
  /// It is an error to assign a typeless handle that references a resource with a mismatching type.
  void AssignFromTypelessHandle(const ezTypelessResourceHandle& hHandle)
  {
    if (!hHandle.IsValid())
      return;

    EZ_ASSERT_DEV(hHandle.GetResourceType()->IsDerivedFrom<RESOURCE_TYPE>(), "Type '{}' does not match resource type '{}' in typeless handle.", ezGetStaticRTTI<RESOURCE_TYPE>()->GetTypeName(), hHandle.GetResourceType()->GetTypeName());

    m_hTypeless = hHandle;
  }

private:
  template <typename T>
  friend class ezTypedResourceHandle;

  template <typename T>
  friend class ezBorrowedResourceHandle;

  // you must go through the resource manager to get access to the resource pointer
  friend class ezResourceManager;
  friend class ezResourceHandleWriteContext;
  friend class ezResourceHandleReadContext;
  friend class ezResourceHandleStreamOperations;

  ezTypelessResourceHandle m_hTypeless;
};

/// A resource handle that does not keep the resource alive.
///
/// It references the same resource as the ezTypedResourceHandle it was created from, but it does not change the resource's reference
/// count, and it is a POD type without a destructor. Copying it is as cheap as copying a pointer, and many threads can copy handles to
/// the same resource without fighting over its reference count.
///
/// Only use it where someone else holds an ezTypedResourceHandle to the same resource while the borrowed handle is created, and the
/// resource can't be deallocated before the borrowed handle is used for the last time.
///
/// Like a regular handle, a borrowed handle is turned into a resource pointer through ezResourceLock (or
/// ezResourceManager::BeginAcquireResource), which takes care of loading fallbacks. Functions that only use a resource and don't store
/// it can take a borrowed handle, owning handles convert to it implicitly. To store the resource, create an owning handle with the
/// explicit ezTypedResourceHandle constructor.
template <typename RESOURCE_TYPE>
class ezBorrowedResourceHandle
{
public:
  EZ_DECLARE_POD_TYPE();

  using ResourceType = RESOURCE_TYPE;

  /// A default constructed handle is invalid and does not reference any resource.
  ezBorrowedResourceHandle() = default;

  /// References the same resource as hResource, without changing its reference count.
  EZ_ALWAYS_INLINE ezBorrowedResourceHandle(const ezTypedResourceHandle<ResourceType>& hResource) // NOLINT: implicit on purpose
    : m_pResource(hResource.m_hTypeless.m_pResource)
  {
  }

  EZ_ALWAYS_INLINE bool IsValid() const { return m_pResource != nullptr; }
  EZ_ALWAYS_INLINE explicit operator bool() const { return m_pResource != nullptr; }

  /// Clears the reference. The resource's reference count is not affected.
  EZ_ALWAYS_INLINE void Invalidate() { m_pResource = nullptr; }

  EZ_ALWAYS_INLINE bool operator==(const ezBorrowedResourceHandle& rhs) const { return m_pResource == rhs.m_pResource; }
  EZ_ALWAYS_INLINE bool operator!=(const ezBorrowedResourceHandle& rhs) const { return m_pResource != rhs.m_pResource; }
  EZ_ALWAYS_INLINE bool operator<(const ezBorrowedResourceHandle& rhs) const { return m_pResource < rhs.m_pResource; }
  EZ_ALWAYS_INLINE bool operator==(const ezTypedResourceHandle<ResourceType>& rhs) const { return m_pResource == rhs.m_hTypeless.m_pResource; }
  EZ_ALWAYS_INLINE bool operator!=(const ezTypedResourceHandle<ResourceType>& rhs) const { return m_pResource != rhs.m_hTypeless.m_pResource; }

  EZ_ALWAYS_INLINE friend bool operator==(const ezTypedResourceHandle<ResourceType>& lhs, const ezBorrowedResourceHandle& rhs) { return rhs == lhs; }
  EZ_ALWAYS_INLINE friend bool operator!=(const ezTypedResourceHandle<ResourceType>& lhs, const ezBorrowedResourceHandle& rhs) { return rhs != lhs; }

  /// Returns the Resource ID hash of the resource, without acquiring it. If the handle is not valid, 0 is returned.
  EZ_ALWAYS_INLINE ezUInt64 GetResourceIDHash() const { return m_pResource != nullptr ? static_cast<const ResourceType*>(m_pResource)->GetResourceIDHash() : 0; }

  /// Returns the Resource ID of the resource, without acquiring it. If the handle is not valid, an empty string is returned.
  EZ_ALWAYS_INLINE ezStringView GetResourceID() const { return m_pResource != nullptr ? static_cast<const ResourceType*>(m_pResource)->GetResourceID() : ezStringView(); }

private:
  // you must go through the resource manager to get access to the resource pointer
  friend class ezResourceManager;

  template <typename T>
  friend class ezTypedResourceHandle;

  ezResource* m_pResource = nullptr;
};

template <typename T>
struct ezHashHelper<ezTypedResourceHandle<T>>
{
  EZ_ALWAYS_INLINE static ezUInt32 Hash(const ezTypedResourceHandle<T>& value) { return ezHashingUtils::StringHashTo32(value.GetResourceIDHash()); }

  EZ_ALWAYS_INLINE static bool Equal(const ezTypedResourceHandle<T>& a, const ezTypedResourceHandle<T>& b) { return a == b; }
};

// Stream operations
class ezResource;

class EZ_CORE_DLL ezResourceHandleStreamOperations
{
public:
  template <typename ResourceType>
  static void WriteHandle(ezStreamWriter& inout_stream, const ezTypedResourceHandle<ResourceType>& hResource)
  {
    WriteHandle(inout_stream, hResource.m_hTypeless.m_pResource);
  }

  template <typename ResourceType>
  static void ReadHandle(ezStreamReader& inout_stream, ezTypedResourceHandle<ResourceType>& ref_hResourceHandle)
  {
    ReadHandle(inout_stream, ref_hResourceHandle.m_hTypeless);
  }

private:
  static void WriteHandle(ezStreamWriter& Stream, const ezResource* pResource);
  static void ReadHandle(ezStreamReader& Stream, ezTypelessResourceHandle& ResourceHandle);
};

/// Operator to serialize resource handles
template <typename ResourceType>
void operator<<(ezStreamWriter& inout_stream, const ezTypedResourceHandle<ResourceType>& hValue)
{
  ezResourceHandleStreamOperations::WriteHandle(inout_stream, hValue);
}

/// Operator to deserialize resource handles
template <typename ResourceType>
void operator>>(ezStreamReader& inout_stream, ezTypedResourceHandle<ResourceType>& ref_hValue)
{
  ezResourceHandleStreamOperations::ReadHandle(inout_stream, ref_hValue);
}
