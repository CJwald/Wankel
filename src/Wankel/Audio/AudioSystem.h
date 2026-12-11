#pragma once

#include "Wankel/Core/Base.h"

#include <glm/glm.hpp>

namespace Wankel {

class AudioClip;

// Fire-and-forget one-shot SFX over a fixed voice pool: a new sound takes a finished voice, else cuts off the
// oldest. Play is flat (UI, the player's own sounds); PlayAt is positional - stereo-panned around the listener
// and faded linearly to silence at maxDistance, like most games. No streaming, looping or occlusion.
class AudioSystem {
public:
    static void Init();
    static void Shutdown();

    static void Play(const Ref<AudioClip>& clip, float volume = 1.0f, float pitch = 1.0f);
    // Full volume within minDistance, silent from maxDistance; skipped when already out of range.
    static void PlayAt(const Ref<AudioClip>& clip, const glm::vec3& position, float volume = 1.0f,
                       float maxDistance = 16.0f, float minDistance = 1.0f, float pitch = 1.0f);

    // The ears PlayAt is heard from, usually the camera; forward and up orient the stereo pan.
    static void SetListener(const glm::vec3& position, const glm::vec3& forward,
                            const glm::vec3& up = glm::vec3(0.0f, 1.0f, 0.0f));
    static const glm::vec3& GetListenerPosition();

    static void SetMasterVolume(float volume);
};

} // namespace Wankel
