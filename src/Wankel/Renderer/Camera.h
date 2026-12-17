#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>

namespace Wankel {

class Camera {
public:
    Camera(float fov = 66.0f, float aspect = 16.0f / 9.0f, float nearClip = 0.01f, float farClip = 1000.0f);

    void SetPosition(const glm::vec3& position);
    void SetFOV(const float& fov);
    void SetAspect(const float& aspect);
    void SetNearClip(const float& nearClip);
    void SetFarClip(const float& farClip);
    // An orthographic projection `width` x `height` world units across (e.g. screen pixels); 0 x 0 = perspective.
    void SetOrthographic(float width, float height);
    bool IsOrthographic() const { return m_OrthoSize.x > 0.0f && m_OrthoSize.y > 0.0f; }
    const glm::vec3& GetPosition() const;

    // Rotation
    void SetOrientation(const glm::quat& orientation);
    const glm::quat& GetOrientation() const;

    // Movement directions
    glm::vec3 GetForward() const;
    glm::vec3 GetRight() const;
    glm::vec3 GetUp() const;

    float GetFOV() const;
    float GetNearClip() const;
    float GetFarClip() const;
    float GetAspect() const;

    // See CameraComponent::CullingMask (Wankel/ECS/Components/RenderComponents.h) - the render loop
    // ANDs this against each MeshRenderer::Layers to decide whether to submit it.
    void SetCullingMask(uint32_t mask) { m_CullingMask = mask; }
    uint32_t GetCullingMask() const { return m_CullingMask; }

    // Matrices
    glm::mat4 GetViewMatrix() const;
    glm::mat4 GetProjectionMatrix() const;


private:
    glm::vec3 m_Position {0.0f, 0.0f, 3.0f};
    glm::quat m_Orientation {1, 0, 0, 0}; // identity

    float m_FOV;
    float m_Aspect;
    float m_Near, m_Far;
    glm::vec2 m_OrthoSize {0.0f};

    uint32_t m_CullingMask = 0xFFFFFFFFu;
};

} // namespace Wankel
