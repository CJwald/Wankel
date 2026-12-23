#include "wkpch.h"
#include "PhysicsSystem.h"

#include <Wankel/ECS/Scene.h>
#include <Wankel/ECS/Components.h>

#include "../Collision/BroadPhase/AABB.h"
#include "../Collision/CollisionDispatcher.h"
#include "../Raycast/Raycast.h"

#include <limits>

namespace Wankel {

namespace {

bool IsStaticEntity(entt::registry& registry, entt::entity e) {
    auto* rb = registry.try_get<Rigidbody>(e);
    return !rb || rb->IsStatic;
}

// Ray origins along a body's core plus the radius around them, so rays from them cover the shape; 0 = no sweep.
int SweepOrigins(entt::registry& registry, entt::entity e, const glm::vec3& position, glm::vec3 (&origins)[3],
                 float& radius) {
    if (auto* sphere = registry.try_get<SphereCollider>(e)) {
        origins[0] = position + sphere->Offset;
        radius = sphere->Radius;
        return 1;
    }
    if (auto* capsule = registry.try_get<CapsuleCollider>(e)) {
        glm::vec3 center = position + capsule->Offset;
        glm::vec3 half(0.0f, capsule->HalfHeight, 0.0f);
        origins[0] = center - half;
        origins[1] = center;
        origins[2] = center + half;
        radius = capsule->Radius;
        return 3;
    }
    return 0;
}

} // namespace

void PhysicsSystem::Update(Scene& scene, float dt) {
    auto& registry = scene.Registry();

    registry.view<Transform, Rigidbody>().each(
        [](Transform& t, Rigidbody& rb) { rb.PreviousPosition = t.LocalPosition; });

    // INTEGRATE

    // Movement-driven velocity target-seeking (character controllers etc.)
    {
        auto view = registry.view<Rigidbody, Movement>();

        for (auto e : view) {
            auto& rb = registry.get<Rigidbody>(e);
            auto& m = registry.get<Movement>(e);

            if (rb.IsStatic)
                continue; // if body is static, no integration (go next)

            // ACCELERATION
            bool moving = glm::length(m.MoveIntent) > 0.001f;
            float accel = moving ? m.Acceleration : m.Deceleration;
            bool gravityOwnsVertical = Gravity.Enabled && rb.GravityScale > 0.0f && glm::abs(m.MoveIntent.y) < 0.001f;
            glm::vec3 controlledVel = rb.Velocity;
            if (gravityOwnsVertical)
                controlledVel.y = 0.0f;
            float controlledSpeed = glm::length(controlledVel);

            // Power ramp shapes the target speed over time (MaxSpeed * (t / RampTime)^RampPower), not the
            // per-frame step, so ground friction can't stall the near-zero start of the curve.
            float speedScale = 1.0f;
            if (!moving || !m.UsePowerRamp || m.RampTime <= 0.0f) {
                m.RampElapsed = 0.0f;
            } else if (m.MaxSpeed > 0.0f) {
                float power = glm::max(m.RampPower, 0.1f);
                // Resuming while already moving (or boost released) picks up the ramp at the current speed.
                float speedFraction = glm::min(controlledSpeed / m.MaxSpeed, 1.0f);
                m.RampElapsed = glm::max(m.RampElapsed + dt, m.RampTime * glm::pow(speedFraction, 1.0f / power));
                speedScale = glm::pow(glm::min(m.RampElapsed / m.RampTime, 1.0f), power);
                accel = glm::max(accel, power * m.MaxSpeed / m.RampTime); // keep up with the curve's steepest part
            }

            // VELOCITY
            glm::vec3 targetVel = m.MoveIntent * m.MaxSpeed * speedScale;

            // Faster than the current top speed (after a boost/dash, or releasing sprint): the excess speed
            // bleeds off at Deceleration only as far as the input keeps going the same way - turning trades
            // it away and pushing against it brakes, both at full acceleration.
            if (moving && controlledSpeed > m.MaxSpeed + 0.01f) {
                glm::vec3 inputDir = glm::normalize(m.MoveIntent);
                float along = glm::max(glm::dot(controlledVel / controlledSpeed, inputDir), 0.0f);
                float excess = glm::max(controlledSpeed - m.Deceleration * dt - m.MaxSpeed * speedScale, 0.0f);
                targetVel = inputDir * (m.MaxSpeed * speedScale + excess * along);
            }
            glm::vec3 deltaVel = targetVel - rb.Velocity;

            // Once there's no vertical input, hand vertical velocity fully to gravity (below) instead
            // of Movement decelerating it back toward 0 - see PlayerController::GravityScale /
            // Rigidbody::GravityScale. Untouched whenever gravity doesn't apply to this entity (e.g.
            // Flight mode at its default scale, or gravity-less worlds), so non-player Movement users
            // and Ctrl-descend in the Void are unaffected.
            if (gravityOwnsVertical)
                deltaVel.y = 0.0f;

            float deltaMag = glm::length(deltaVel);

            float maxDV = accel * dt;

            if (deltaMag > maxDV) {
                deltaVel = glm::normalize(deltaVel) * maxDV;
            }

            rb.Velocity += deltaVel;
        }
    }

    // Gravity - a constant force on every non-static Rigidbody, regardless of whether it has a
    // Movement component. Note: an entity with *both* Rigidbody and Movement (the player, today) has
    // its vertical velocity re-corrected toward Movement's own target almost every frame (Movement's
    // Acceleration/Deceleration are far larger than any reasonable gravity magnitude), so gravity
    // mostly cancels out for it - real player falling needs Movement's own model to stop treating all
    // axes as fully player-controlled (see docs/TODO.md item 6), not just this force existing.
    if (Gravity.Enabled) {
        auto view = registry.view<Rigidbody>();

        for (auto e : view) {
            auto& rb = registry.get<Rigidbody>(e);

            if (rb.IsStatic)
                continue;

            rb.Velocity += Gravity.Direction * Gravity.Magnitude * rb.GravityScale * dt;
        }
    }

    // Terminal velocity - clamps every non-static Rigidbody's speed before it's integrated into
    // position below, so an unbounded fall (or any other unbounded velocity source, eg. a hard
    // collision impulse) can't tunnel through a thin collider in one frame - see
    // GravitySettings::TerminalVelocity's own comment for why this is needed independent of the dt
    // clamp. Runs even when Gravity.Enabled is false - it's a general speed cap, not a gravity effect.
    {
        auto view = registry.view<Rigidbody>();

        for (auto e : view) {
            auto& rb = registry.get<Rigidbody>(e);

            if (rb.IsStatic)
                continue;

            float speed = glm::length(rb.Velocity);
            if (speed > Gravity.TerminalVelocity)
                rb.Velocity *= Gravity.TerminalVelocity / speed;
        }
    }

    // Position integration applies to every dynamic rigidbody, whether or
    // not it has a Movement component (e.g. thrown props, ragdolls, anything
    // whose velocity comes purely from collision response).
    //
    // Discrete collision (vs Mesh in CollisionDispatcher) only tests the *post-move* position, so a body
    // moving more than about its radius per step can cross thin terrain undetected. Such moves are swept
    // first: rays from the collider's core (SweepOrigins) against the terrain mesh, clamped short of the
    // nearest hit instead of stepping straight through it.
    {
        auto view = registry.view<Transform, Rigidbody>();
        constexpr float kSkin = 0.02f; // small stand-off so the body doesn't end up exactly touching the surface

        for (auto e : view) {
            auto& t = registry.get<Transform>(e);
            auto& rb = registry.get<Rigidbody>(e);

            if (rb.IsStatic)
                continue;

            glm::vec3 delta = rb.Velocity * dt;
            float travel = glm::length(delta);

            glm::vec3 origins[3];
            float radius = 0.0f;
            int originCount = SweepOrigins(registry, e, t.LocalPosition, origins, radius);
            if (originCount > 0 && travel > radius * 0.5f) {
                RaycastHit nearest;
                nearest.Distance = std::numeric_limits<float>::max();
                for (int i = 0; i < originCount; i++) {
                    RaycastHit hit;
                    if (RaycastMesh(scene, Ray {origins[i], delta}, hit, travel + radius) &&
                        hit.Distance < nearest.Distance)
                        nearest = hit;
                }
                if (nearest.Distance < std::numeric_limits<float>::max()) {
                    float safeDist = glm::max(nearest.Distance - radius - kSkin, 0.0f);
                    t.LocalPosition += (delta / travel) * safeDist;

                    float intoSurface = glm::dot(rb.Velocity, nearest.Normal);
                    if (intoSurface < 0.0f)
                        rb.Velocity -= nearest.Normal * intoSurface;

                    continue;
                }
            }

            t.LocalPosition += delta;
        }
    }

    // BUILD SPATIAL GRIDS
    //
    // Static colliders (terrain chunks in particular) almost never move or change, but
    // InsertAABB() spans every grid cell a collider's bounds touch - even at this grid's coarser,
    // static-tuned cell size (see m_StaticGrid's own comment), a full-world voxel terrain is still
    // thousands of colliders. Re-inserting every static collider from scratch on every single
    // Update() call was costing a full-world voxel terrain multiple *million* hash-map insertions a
    // frame for geometry that hadn't changed since the previous frame. The static grid is now cached
    // across frames and only rebuilt when MarkStaticCollidersDirty() says the static collider set
    // actually changed (terrain regenerated, a static prop spawned/despawned, etc) - the dynamic grid
    // (few, moving bodies) is cheap enough to still just rebuild every frame.
    if (m_StaticGridDirty) {
        RebuildStaticGrid(scene);
        m_StaticGridDirty = false;
    }
    RebuildDynamicGrid(scene);

    // COLLISION
    auto view = registry.view<Transform, Rigidbody>();

    // The broad-phase grids only contain entities with a collider
    // (AABBCollider, SphereCollider, CapsuleCollider, or MeshCollider), so
    // an entity with none of those (only Transform + Rigidbody) can
    // discover a pair but never be discovered as one. Track pairs already
    // resolved this frame by canonical (min, max)
    // entity key so a symmetric discovery doesn't resolve the same pair
    // twice, without assuming every pair is discovered from both directions.
    std::unordered_set<uint64_t> resolvedPairs;

    for (auto a : view) {
        auto& ta = registry.get<Transform>(a);
        auto& rba = registry.get<Rigidbody>(a);

        auto candidates = m_StaticGrid.Query(ta.LocalPosition);
        auto dynamicCandidates = m_DynamicGrid.Query(ta.LocalPosition);
        candidates.insert(candidates.end(), dynamicCandidates.begin(), dynamicCandidates.end());

        for (auto b : candidates) {
            if (a == b)
                continue;

            uint32_t idA = entt::to_integral(a);
            uint32_t idB = entt::to_integral(b);
            uint64_t pairKey = ((uint64_t)std::min(idA, idB) << 32) | std::max(idA, idB);

            if (!resolvedPairs.insert(pairKey).second)
                continue;

            CollisionManifold manifold;

            if (!ResolveCollision(scene, a, b, manifold))
                continue;

            if (!manifold.Colliding)
                continue;

            auto& tb = registry.get<Transform>(b);

            // The broad-phase grid only requires Transform + a collider, so
            // b may be static level geometry with no Rigidbody at all (e.g.
            // a collider-only wall). Treat that as implicitly static rather
            // than asserting/UB on an unconditional get<Rigidbody>(b).
            auto* rbbPtr = registry.try_get<Rigidbody>(b);
            bool bIsStatic = !rbbPtr || rbbPtr->IsStatic;

            if (rba.IsStatic && bIsStatic)
                continue;

            // Inverse mass: 0 for a static/collider-only body (infinite
            // mass - it never moves or absorbs velocity from a collision),
            // otherwise 1/Mass. Clamp Mass away from <=0 so a misconfigured
            // Rigidbody can't divide-by-zero and inject NaN into position
            // or velocity (the same failure mode the normal-matrix fix
            // upstream guards against).
            constexpr float kMinMass = 0.0001f;
            float invMassA = rba.IsStatic ? 0.0f : 1.0f / glm::max(rba.Mass, kMinMass);
            float invMassB = bIsStatic ? 0.0f : 1.0f / glm::max(rbbPtr->Mass, kMinMass);
            float invMassSum = invMassA + invMassB;

            if (ResolveWalkableGround(registry, a, b, ta, tb, rba, rbbPtr, bIsStatic, manifold))
                continue;

            // POSITION SOLVE - split penetration correction proportional to
            // each body's inverse mass (heavier moves less). This is a
            // strict generalization of the old fixed-share split: it
            // reduces to "static side doesn't move, dynamic side takes the
            // full correction" when one side has infinite mass, and to the
            // old flat 50/50 split when both dynamic sides have equal mass
            // - only differently-massed dynamic pairs actually change
            // behavior, matching what this item set out to fix.
            ta.LocalPosition -= manifold.Normal * manifold.Penetration * (invMassA / invMassSum);
            tb.LocalPosition += manifold.Normal * manifold.Penetration * (invMassB / invMassSum);

            // VELOCITY SOLVE - single-contact normal impulse (restitution 0
            // i.e. fully inelastic along the normal, matching the previous
            // "objects stop dead on contact" feel) distributed by mass,
            // instead of independently zeroing each body's own penetrating
            // velocity component regardless of what it hit. The old approach
            // wasn't actually momentum-conserving even for equal masses (both
            // bodies fully stopped rather than ending up moving together);
            // this is the standard textbook 2-body impulse formula and is
            // exact when one side is static. A tangential Coulomb friction
            // impulse (see below) now follows the same pattern.
            glm::vec3 velB = bIsStatic ? glm::vec3(0.0f) : rbbPtr->Velocity;
            glm::vec3 relativeVelocity = velB - rba.Velocity;
            float velAlongNormal = glm::dot(relativeVelocity, manifold.Normal);

            if (velAlongNormal < 0.0f) { // still closing; separating pairs need no resolution
                float normalImpulseMag = -velAlongNormal / invMassSum;
                glm::vec3 impulse = manifold.Normal * normalImpulseMag;

                if (!rba.IsStatic)
                    rba.Velocity -= impulse * invMassA;
                if (!bIsStatic)
                    rbbPtr->Velocity += impulse * invMassB;

                // FRICTION - tangential (in-surface) component of relative velocity, opposed up to
                // the Coulomb limit (coefficient * normal impulse magnitude) rather than fully
                // canceled outright - that clamp is exactly what lets a steep-enough slope still let
                // a body slide (gravity's along-slope component can exceed available friction) while
                // a shallow slope's smaller tangential velocity gets fully arrested. manifold.Friction
                // is the geometric mean of both colliders' own Friction (see
                // CollisionDispatcher::ResolveCollision). Below/at Gravity.SlopeSlideCutoffDegrees
                // (see its own comment) this clamp is bypassed entirely instead - a hard "never slides"
                // floor independent of Friction, for a surface that's shallow enough to just be
                // ground. abs() makes the angle check correct regardless of which way manifold.Normal
                // happens to point for this pair (CollisionDispatcher's lo/hi-type flip convention) -
                // a flat floor is 0 degrees, a vertical wall 90, either normal orientation.
                glm::vec3 tangentVelocity = relativeVelocity - velAlongNormal * manifold.Normal;
                float tangentSpeed = glm::length(tangentVelocity);

                if (tangentSpeed > 1e-5f) {
                    glm::vec3 tangent = tangentVelocity / tangentSpeed;
                    float tangentialVelAlongTangent = glm::dot(relativeVelocity, tangent);

                    float cosAngleFromUp =
                        glm::abs(glm::dot(glm::normalize(manifold.Normal), glm::vec3(0.0f, 1.0f, 0.0f)));
                    float slopeAngleDeg = glm::degrees(glm::acos(glm::clamp(cosAngleFromUp, 0.0f, 1.0f)));

                    // The shallow-slope "full cancel" branch below exists to stop an otherwise-passive
                    // body (nothing telling it where to go) from creeping/sliding down a shallow ramp
                    // under gravity alone. It must NOT apply while either side is actively seeking a
                    // nonzero Movement target this frame (a player/mob genuinely walking) - fully
                    // zeroing tangential velocity every single physics step fights Movement's own
                    // target-seeking (INTEGRATE, above) so hard the entity can never accelerate past
                    // roughly its own per-frame Acceleration allowance, capping real walking speed far
                    // below MaxSpeed instead of just preventing unintended sliding. A stationary entity
                    // (no Movement, or Movement with zero MoveIntent - e.g. standing still on a ramp)
                    // still gets full no-slide grip as before.
                    auto hasActiveMoveIntent = [&](entt::entity e) {
                        auto* m = registry.try_get<Movement>(e);
                        return m && glm::length(m->MoveIntent) > 0.001f;
                    };
                    bool activelyMoving = hasActiveMoveIntent(a) || hasActiveMoveIntent(b);

                    float frictionImpulseMag;
                    if (slopeAngleDeg <= Gravity.SlopeSlideCutoffDegrees && !activelyMoving) {
                        frictionImpulseMag =
                            -tangentialVelAlongTangent / invMassSum; // shallow enough - no slide at all
                    } else {
                        float maxFriction = manifold.Friction * normalImpulseMag;
                        frictionImpulseMag =
                            glm::clamp(-tangentialVelAlongTangent / invMassSum, -maxFriction, maxFriction);
                    }
                    glm::vec3 frictionImpulse = tangent * frictionImpulseMag;

                    if (!rba.IsStatic)
                        rba.Velocity -= frictionImpulse * invMassA;
                    if (!bIsStatic)
                        rbbPtr->Velocity += frictionImpulse * invMassB;
                }
            }
        }
    }

    registry.view<Transform, Rigidbody>().each(
        [](Transform& t, Rigidbody& rb) { rb.SimulatedPosition = t.LocalPosition; });
}

// A walking body (Movement, gravity owning its vertical) on static ground no steeper than SlopeSlideCutoffDegrees
// is lifted out vertically and only loses the vertical part of its velocity, so a slope costs it no speed.
bool PhysicsSystem::ResolveWalkableGround(entt::registry& registry, entt::entity a, entt::entity b, Transform& ta,
                                          Transform& tb, Rigidbody& rba, Rigidbody* rbb, bool bIsStatic,
                                          const CollisionManifold& manifold) const {
    if (!Gravity.Enabled || rba.IsStatic == bIsStatic)
        return false;
    bool aWalks = !rba.IsStatic;
    entt::entity walker = aWalks ? a : b;
    Rigidbody& rb = aWalks ? rba : *rbb;
    Transform& t = aWalks ? ta : tb;
    auto* movement = registry.try_get<Movement>(walker);
    if (!movement || rb.GravityScale <= 0.0f || glm::abs(movement->MoveIntent.y) >= 0.001f)
        return false;
    glm::vec3 up = aWalks ? -manifold.Normal : manifold.Normal; // from the ground toward the walker
    if (glm::length(up) < 1e-5f)
        return false;
    up = glm::normalize(up);
    if (up.y < glm::cos(glm::radians(Gravity.SlopeSlideCutoffDegrees)) || up.y < 0.05f)
        return false;

    t.LocalPosition.y += manifold.Penetration / up.y;
    float into = glm::dot(rb.Velocity, up);
    bool moving = glm::length(movement->MoveIntent) > 0.001f;
    if (into < 0.0f) {
        rb.Velocity.y -= into / up.y;
    } else if (moving && rb.Velocity.y <= 0.5f) {
        // Walking downhill: follow the surface instead of stepping off it.
        float along = -(up.x * rb.Velocity.x + up.z * rb.Velocity.z) / up.y;
        rb.Velocity.y = glm::min(rb.Velocity.y, along);
    }
    if (!moving)
        rb.Velocity = up * glm::max(glm::dot(rb.Velocity, up), 0.0f); // standing: no slide at all
    return true;
}

void PhysicsSystem::Interpolate(Scene& scene, float alpha) {
    bool enabled = Timestep.Interpolate;
    scene.Registry().view<Transform, Rigidbody>().each([&](Transform& t, Rigidbody& rb) {
        // Moved outside physics since its last step (teleport, respawn, world wrap) - show it there, don't streak.
        if (t.LocalPosition != rb.SimulatedPosition)
            rb.PreviousPosition = rb.SimulatedPosition = t.LocalPosition;
        bool interpolate = enabled && !rb.IsStatic;
        t.InterpolationOffset =
            interpolate ? (rb.PreviousPosition - t.LocalPosition) * (1.0f - alpha) : glm::vec3(0.0f);
    });
}

// Indexes every collider entity whose static-ness (see IsStaticEntity) matches this grid's
// role - same 4 collider-type blocks (and same reasons each needs its own Insert/InsertAABB
// pass) as before the static/dynamic split, just gated by IsStaticEntity so a given entity ends
// up in exactly one of the two grids.
namespace {

void BuildGrid(entt::registry& registry, SpatialHashGrid& grid, bool wantStatic) {
    auto aabbView = registry.view<Transform, AABBCollider>();
    for (auto e : aabbView) {
        if (IsStaticEntity(registry, e) != wantStatic)
            continue;
        auto& t = registry.get<Transform>(e);
        auto& c = registry.get<AABBCollider>(e);
        grid.Insert(e, t.LocalPosition + c.Offset);
    }

    // Sphere colliders must also be indexed, otherwise a sphere-vs-sphere
    // pair can never be discovered from either side (both spheres are
    // absent from the grid) even though sphere-vs-AABB and AABB-vs-AABB work.
    auto sphereView = registry.view<Transform, SphereCollider>();
    for (auto e : sphereView) {
        if (IsStaticEntity(registry, e) != wantStatic)
            continue;
        auto& t = registry.get<Transform>(e);
        auto& c = registry.get<SphereCollider>(e);
        grid.Insert(e, t.LocalPosition + c.Offset);
    }

    // Same reasoning as sphere colliders above - capsules must be indexed
    // too, otherwise pairs involving a capsule are never discovered.
    auto capsuleView = registry.view<Transform, CapsuleCollider>();
    for (auto e : capsuleView) {
        if (IsStaticEntity(registry, e) != wantStatic)
            continue;
        auto& t = registry.get<Transform>(e);
        auto& c = registry.get<CapsuleCollider>(e);
        grid.Insert(e, t.LocalPosition + c.Offset);
    }

    // Mesh colliders (static terrain) are usually much larger than one grid
    // cell, so a single center-point Insert() would make them undiscoverable
    // from most nearby dynamic bodies - InsertAABB() spans every cell the
    // mesh's world bounds actually touch instead.
    auto meshView = registry.view<Transform, MeshCollider>();
    for (auto e : meshView) {
        if (IsStaticEntity(registry, e) != wantStatic)
            continue;
        auto& t = registry.get<Transform>(e);
        auto& c = registry.get<MeshCollider>(e);
        if (!c.Mesh)
            continue;
        glm::vec3 origin = t.LocalPosition + c.Offset;
        AABB worldBounds {c.Mesh->LocalBounds().Min + origin, c.Mesh->LocalBounds().Max + origin};
        grid.InsertAABB(e, worldBounds);
    }
}

} // namespace

void PhysicsSystem::RebuildStaticGrid(Scene& scene) {
    m_StaticGrid.Clear();
    BuildGrid(scene.Registry(), m_StaticGrid, /*wantStatic=*/true);
}

void PhysicsSystem::RebuildDynamicGrid(Scene& scene) {
    m_DynamicGrid.Clear();
    BuildGrid(scene.Registry(), m_DynamicGrid, /*wantStatic=*/false);
}

} // namespace Wankel
