#pragma once

#include <Core/World/World.h>
#include <JoltPlugin/JoltPluginDLL.h>
#include <JoltPlugin/System/JoltCollisionFiltering.h>

struct ezMsgMoveCharacterController;
struct ezMsgUpdateLocalBounds;

namespace JPH
{
  class CharacterVirtual;
  class TempAllocator;
} // namespace JPH

EZ_DECLARE_FLAGS(ezUInt32, ezJoltCharacterDebugFlags, PrintState, VisShape, VisContacts, VisCasts, VisGroundContact, VisFootCheck);
EZ_DECLARE_REFLECTABLE_TYPE(EZ_JOLTPLUGIN_DLL, ezJoltCharacterDebugFlags);

/// Base class for character controllers (CC).
///
/// This class provides general functionality for building a character controller.
/// It tries not to implement things that are game specific.
/// It is assumed that most games implement their own character controller to be able to build very specific behavior.
/// The ezJoltDefaultCharacterComponent is an example implementation that shows how this can be achieved on top of this class.
class EZ_JOLTPLUGIN_DLL ezJoltCharacterControllerComponent : public ezComponent
{
  EZ_DECLARE_ABSTRACT_COMPONENT_TYPE(ezJoltCharacterControllerComponent, ezComponent);

  //////////////////////////////////////////////////////////////////////////
  // ezComponent

public:
  virtual void SerializeComponent(ezWorldWriter& inout_stream) const override;
  virtual void DeserializeComponent(ezWorldReader& inout_stream) override;

protected:
  virtual void OnSimulationStarted() override;
  virtual void OnDeactivated() override;

  //////////////////////////////////////////////////////////////////////////
  // ezJoltCharacterControllerComponent

public:
  ezJoltCharacterControllerComponent();
  ~ezJoltCharacterControllerComponent();

  /// Describes a point where the CC collided with other geometry.
  struct ContactPoint
  {
    float m_fCastFraction = 0.0f;
    float m_fPenetrationDepth = 0.0f;
    ezVec3 m_vPosition;
    ezVec3 m_vSurfaceNormal;
    ezVec3 m_vContactNormal;
    JPH::BodyID m_BodyID;
    JPH::SubShapeID m_SubShapeID;
  };

  /// The CC will move through the given physics body.
  ///
  /// Currently only one such object can be set. This is mainly used to ignore an object that the player is currently carrying,
  /// so that there are no unintended collisions.
  ///
  /// Call ClearObjectToIgnore() to re-enable collisions.
  void SetObjectToIgnore(ezUInt32 uiObjectFilterID);

  /// \see SetObjectToIgnore()
  void ClearObjectToIgnore();

  /// Returns the Jolt body ID of the object that the character currently stands on, or ezInvalidIndex if there is none.
  ///
  /// Merely touching a body, e.g. from the side, doesn't count.
  ezUInt32 GetGroundBodyID() const;

public:
  /// The collision layer determines with which other actors this actor collides. \see ezJoltActorComponent
  ezUInt8 m_uiCollisionLayer = 0; // [ property ]

  /// In case a 'presence shape' is used, this defines which geometry the presence bodies collides with.
  ezUInt8 m_uiPresenceCollisionLayer = 0; // [ property ]

  /// What aspects of the CC to visualize.
  ezBitflags<ezJoltCharacterDebugFlags> m_DebugFlags; // [ property ]

  /// The maximum slope that the character can walk up.
  void SetMaxClimbingSlope(ezAngle slope);                           // [ property ]
  ezAngle GetMaxClimbingSlope() const { return m_MaxClimbingSlope; } // [ property ]

  ezUInt8 m_uiWeightCategory = 0;                                    // [ property ]
  float m_fWeightMass = 50.0f;                                       // [ property ]
  float m_fWeightScale = 1.0f;                                       // [ property ]

  /// The strength with which the character will push against objects that it is running into.
  void SetStrength(float fStrength);                // [ property ]
  float GetStrength() const { return m_fStrength; } // [ property ]

  float GetMass() const { return m_fMass; }

private:
  ezAngle m_MaxClimbingSlope = ezAngle::MakeFromDegree(45); // [ property ]
  float m_fStrength = 500.0f;                               // [ property ]

  float GetWeight_Mass() const { return m_fWeightMass; }
  float GetWeight_Scale() const { return m_fWeightScale; }
  void SetWeight_Mass(float fValue) { m_fWeightMass = fValue; }
  void SetWeight_Scale(float fValue) { m_fWeightScale = fValue; }

protected:
  /// Returns the time delta to use for updating the character. This may differ from the world delta.
  EZ_ALWAYS_INLINE float GetUpdateTimeDelta() const { return m_fUpdateTimeDelta; }

  /// Returns the inverse of update time delta.
  EZ_ALWAYS_INLINE float GetInverseUpdateTimeDelta() const { return m_fInverseUpdateTimeDelta; }

  /// Returns the shape that the character is supposed to use next.
  ///
  /// The desired target state (radius, height, etc) has to be stored somewhere else (e.g. as members in derived classes).
  /// The shape can be cached.
  /// The shape may not get applied to the character, in case this is used by things like TryResize and the next shape is
  /// determined to not fit.
  virtual JPH::Ref<JPH::Shape> MakeNextCharacterShape() = 0;

  /// Returns the radius of the shape. This never changes at runtime.
  virtual float GetShapeRadius() const = 0;

  /// Called up to once per frame, but potentially less often, if physics updates were skipped due to high framerates.
  ///
  /// All shape modifications and moves should only be executed during this step.
  /// The given deltaTime should be used, rather than the world's time diff.
  virtual void UpdateCharacter() = 0;

  /// Called in frames in which UpdateCharacter() is skipped, because no physics step was executed.
  ///
  /// At high frame rates the physics simulation doesn't step every frame. Changes that are purely driven by input and
  /// don't need the simulation, such as turning the character around its up axis, can be applied here, so that they are
  /// visible every frame. Must not move the character or change its shape.
  virtual void UpdateCharacterWithoutSimulationStep() {}

  /// Gives access to the internally used JPH::CharacterVirtual.
  JPH::CharacterVirtual* GetJoltCharacter() { return m_pCharacter; }
  const JPH::CharacterVirtual* GetJoltCharacter() const { return m_pCharacter; }

  /// Attempts to change the character shape to the new one. Fails if the new shape overlaps with surrounding geometry.
  ezResult TryChangeShape(JPH::Shape* pNewShape);

  /// Moves the character using the given velocity and timestep, making it collide with and slide along obstacles.
  void RawMoveWithVelocity(const ezVec3& vVelocity, float fMaxStairStepUp, float fMaxStepDown);

  /// Variant of RawMoveWithVelocity() that takes a direction vector instead.
  void RawMoveIntoDirection(const ezVec3& vDirection);

  /// Variant of RawMoveWithVelocity() that takes a target position instead.
  void RawMoveToPosition(const ezVec3& vTargetPosition);

  /// Teleports the character to the destination position, even if it would get stuck there.
  void TeleportToPosition(const ezVec3& vGlobalFootPos);

  /// If the CC is slightly above the ground, this will move it down so that it touches the ground.
  ///
  /// If within the max distance no ground contact is found, the function does nothing and returns false.
  bool StickToGround(float fMaxDist);

  /// Gathers all contact points that are found by sweeping the shape along a direction
  void CollectCastContacts(ezDynamicArray<ContactPoint>& out_Contacts, const JPH::Shape* pShape, const ezVec3& vQueryPosition, const ezQuat& qQueryRotation, const ezVec3& vSweepDir) const;

  /// Gathers all contact points of the shape at the target position.
  ///
  /// Use fMaxSeparationDistance > 0 (e.g. 0.02f) to find contacts with walls/ground that the shape is touching but not penetrating.
  void CollectContacts(ezDynamicArray<ContactPoint>& out_Contacts, const JPH::Shape* pShape, const ezVec3& vQueryPosition, const ezQuat& qQueryRotation, float fMaxSeparationDistance) const;

  /// Detects the velocity at the contact point. If it is a dynamic body, a force pushing it away is applied.
  ///
  /// This is mainly used to get the velocity of the kinematic object that a character is standing on.
  /// It can then be incorporated into the movement, such that the character rides along.
  /// If the body at the contact point is dynamic, optionally a force can be applied, simulating that the character's
  /// weight pushes down on it.
  ezVec3 GetContactVelocityAndPushAway(const ContactPoint& contact, float fPushForce);

  /// Spawns a surface interaction prefab at the given contact point.
  ///
  /// hFallbackSurface is used, if no other surface could be determined from the contact point.
  void SpawnContactInteraction(const ContactPoint& contact, const ezHashedString& sSurfaceInteraction, ezSurfaceResourceHandle hFallbackSurface, const ezVec3& vInteractionNormal = ezVec3(0, 0, 1));

  /// Debug draws the contact point.
  void VisualizeContact(const ContactPoint& contact, const ezColor& color) const;

  /// Debug draws all the contact points.
  void VisualizeContacts(const ezDynamicArray<ContactPoint>& contacts, const ezColor& color) const;

private:
  friend class ezJoltWorldModule;

  void Update(ezTime deltaTime);

  float m_fMass = 50.0f;
  float m_fUpdateTimeDelta = 0.1f;
  float m_fInverseUpdateTimeDelta = 1.0f;
  JPH::CharacterVirtual* m_pCharacter = nullptr;

  void CreatePresenceBody();
  void RemovePresenceBody();
  void MovePresenceBody(ezTime deltaTime);

  ezUInt32 m_uiPresenceBodyID = ezInvalidIndex;

  ezJoltBodyFilter m_BodyFilter;
  ezUInt32 m_uiUserDataIndex = ezInvalidIndex;
};
