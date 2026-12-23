#include "wkpch.h"
#include "KinematicsSystem.h"

#include "Wankel/ECS/Scene.h"
#include "Wankel/ECS/Components.h"
#include "Wankel/ECS/Components/MotionProfile.h"
#include "Wankel/Math/MatrixRotation.h"
//#include "Wankel/Math/SecondOrderDynamics.h"

#include <glm/gtx/quaternion.hpp>


namespace Wankel {

void KinematicsSystem::Update(Scene& scene, float dt) {
    auto& registry = scene.Registry();
    auto view = registry.view<Transform, Kinematics>();

    for (auto entity : view) {
        auto& tc = view.get<Transform>(entity);
        auto& kc = view.get<Kinematics>(entity);

        glm::vec3 worldPos = glm::vec3(tc.WorldTransform[3]);
        glm::vec3 newVel = {0.f, 0.f, 0.f};
        if (glm::length(worldPos - kc.PreviousWorldPosition) < m_dPosThreshold) {
            newVel = (worldPos - kc.PreviousWorldPosition) / glm::max(dt, 1e-6f);
        } else {
            newVel = kc.WorldVelocity;
        }
        kc.WorldAcceleration = (newVel - kc.WorldVelocity) / glm::max(dt, 1e-6f);
        kc.WorldVelocity = newVel;

        glm::quat currentRot = Math::RotationOf(tc.WorldTransform);
        glm::quat delta = currentRot * glm::inverse(kc.PreviousWorldRotation);

        // atan2 instead of glm::angle's acos(w): acos is coarse near w = 1, so tiny turns read as noisy speeds.
        if (delta.w < 0.0f)
            delta = -delta;
        glm::vec3 imaginary(delta.x, delta.y, delta.z);
        float sinHalf = glm::length(imaginary);
        float angle = 2.0f * std::atan2(sinHalf, delta.w);
        glm::vec3 axis = sinHalf > 1e-9f ? imaginary / sinHalf : glm::vec3(0.0f);

        glm::vec3 newAngVel = axis * (angle / glm::max(dt, 1e-6f));
        kc.WorldAngularAcceleration = (newAngVel - kc.WorldAngularVelocity) / glm::max(dt, 1e-6f);
        kc.WorldAngularVelocity = newAngVel;
        kc.PreviousWorldPosition = worldPos;
        kc.PreviousWorldRotation = currentRot;
    }
}
} // namespace Wankel
