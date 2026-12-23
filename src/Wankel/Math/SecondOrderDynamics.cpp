#include "wkpch.h"
#include "SecondOrderDynamics.h"

#include <algorithm>
#include <cmath>

#include "Math.h"

namespace Wankel {

SecondOrderDynamics::SecondOrderDynamics(float frequency, float damping, float response, float initialValue) {
    SetDynamics(frequency, damping, response);

    m_PreviousInput = initialValue;
    m_Output = initialValue;
    m_OutputVelocity = 0.0f;
}


float SecondOrderDynamics::Update(float dt, float target) {
    if (dt <= 0.0f)
        return m_Output;

    float inputVelocity = (target - m_PreviousInput) / dt;
    float start = m_PreviousInput;
    m_PreviousInput = target;

    // Fixed-size sub-steps with the target eased across them: one long step changes the spring with every frame
    // time (the stability clamp below), which jitters on a slow machine.
    constexpr float kMaxStep = 1.0f / 240.0f;
    int steps = std::clamp((int)std::ceil(dt / kMaxStep), 1, 64);
    float h = dt / (float)steps;
    float stableK2 = std::max(m_K2, 1.1f * (h * h / 4.0f + h * m_K1 / 2.0f));
    for (int i = 1; i <= steps; i++) {
        float x = start + (target - start) * ((float)i / (float)steps);
        m_Output += m_OutputVelocity * h;
        float acceleration = (x + m_K3 * inputVelocity - m_Output - m_K1 * m_OutputVelocity) / stableK2;
        m_OutputVelocity += acceleration * h;
    }
    return m_Output;
}


void SecondOrderDynamics::AddImpulse(float velocityDelta) {
    m_OutputVelocity += velocityDelta;
}


void SecondOrderDynamics::Reset(float value) {
    m_PreviousInput = value;
    m_Output = value;
    m_OutputVelocity = 0.0f;
}


void SecondOrderDynamics::SetDynamics(float frequency, float damping, float response) {
    frequency = std::max(frequency, 0.001f);

    m_K1 = damping / (Math::PI * frequency);
    m_K2 = 1.0f / ((2.0f * Math::PI * frequency) * (2.0f * Math::PI * frequency));
    m_K3 = response * damping / (2.0f * Math::PI * frequency);
}

} // namespace Wankel
