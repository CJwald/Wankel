#include "wkpch.h"
#include "AudioSystem.h"
#include "AudioClip.h"

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace Wankel {

namespace {

constexpr int kVoiceCount = 32;

struct Voice {
    ma_audio_buffer_ref BufferRef {};
    ma_sound Sound {};
    Ref<AudioClip> ClipRef; // keeps the clip's PCM data alive for as long as
                            // this voice references it, regardless of what
                            // the caller does with its own Ref afterward.
    bool Initialized = false;
};

ma_engine s_Engine;
Voice s_Voices[kVoiceCount];
int s_NextVoice = 0;
bool s_EngineInitialized = false;
glm::vec3 s_ListenerPosition {0.0f};

void ReleaseVoice(Voice& voice) {
    if (!voice.Initialized)
        return;

    ma_sound_uninit(&voice.Sound);
    ma_audio_buffer_ref_uninit(&voice.BufferRef);
    voice.ClipRef.reset();
    voice.Initialized = false;
}

} // namespace

void AudioSystem::Init() {
    ma_result result = ma_engine_init(nullptr, &s_Engine);
    if (result != MA_SUCCESS) {
        WK_CORE_ERROR("AudioSystem: ma_engine_init failed ({0})", (int)result);
        return;
    }

    s_EngineInitialized = true;
    WK_CORE_INFO("AudioSystem: initialized ({0} voices)", kVoiceCount);
}

void AudioSystem::Shutdown() {
    if (!s_EngineInitialized)
        return;

    for (auto& voice : s_Voices)
        ReleaseVoice(voice);

    ma_engine_uninit(&s_Engine);
    s_EngineInitialized = false;
}

namespace {

// A finished voice if there is one, else the oldest (round robin), released for reuse.
Voice& TakeVoice() {
    for (int i = 0; i < kVoiceCount; i++) {
        Voice& voice = s_Voices[(s_NextVoice + i) % kVoiceCount];
        if (!voice.Initialized || !ma_sound_is_playing(&voice.Sound)) {
            ReleaseVoice(voice);
            return voice;
        }
    }
    Voice& voice = s_Voices[s_NextVoice];
    s_NextVoice = (s_NextVoice + 1) % kVoiceCount;
    ReleaseVoice(voice);
    return voice;
}

// Initialises a voice over the clip's samples; null if miniaudio refused.
ma_sound* StartVoice(const Ref<AudioClip>& clip, bool spatial) {
    Voice& voice = TakeVoice();
    ma_result result = ma_audio_buffer_ref_init(ma_format_f32, 1, clip->GetSamples().data(), clip->GetSamples().size(),
                                                &voice.BufferRef);
    if (result != MA_SUCCESS) {
        WK_CORE_WARNING("AudioSystem: ma_audio_buffer_ref_init failed ({0})", (int)result);
        return nullptr;
    }
    // ma_audio_buffer_ref_init() leaves sampleRate at 0; it's a public field and setting it is the documented fix.
    voice.BufferRef.sampleRate = clip->GetSampleRate();

    ma_uint32 flags = spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION;
    result = ma_sound_init_from_data_source(&s_Engine, &voice.BufferRef, flags, nullptr, &voice.Sound);
    if (result != MA_SUCCESS) {
        WK_CORE_WARNING("AudioSystem: ma_sound_init_from_data_source failed ({0})", (int)result);
        ma_audio_buffer_ref_uninit(&voice.BufferRef);
        return nullptr;
    }
    voice.ClipRef = clip;
    voice.Initialized = true;
    return &voice.Sound;
}

bool Playable(const Ref<AudioClip>& clip) {
    return s_EngineInitialized && clip && !clip->GetSamples().empty();
}

} // namespace

void AudioSystem::Play(const Ref<AudioClip>& clip, float volume, float pitch) {
    if (!Playable(clip) || volume <= 0.0f)
        return;
    ma_sound* sound = StartVoice(clip, false);
    if (!sound)
        return;
    ma_sound_set_volume(sound, volume);
    ma_sound_set_pitch(sound, pitch);
    ma_sound_start(sound);
}

void AudioSystem::PlayAt(const Ref<AudioClip>& clip, const glm::vec3& position, float volume, float maxDistance,
                         float minDistance, float pitch) {
    if (!Playable(clip) || volume <= 0.0f)
        return;
    maxDistance = glm::max(maxDistance, 0.01f);
    minDistance = glm::clamp(minDistance, 0.0f, maxDistance * 0.99f);
    if (glm::distance(position, s_ListenerPosition) >= maxDistance)
        return; // inaudible: don't steal a voice for it
    ma_sound* sound = StartVoice(clip, true);
    if (!sound)
        return;
    ma_sound_set_volume(sound, volume);
    ma_sound_set_pitch(sound, pitch);
    ma_sound_set_position(sound, position.x, position.y, position.z);
    ma_sound_set_attenuation_model(sound, ma_attenuation_model_linear);
    ma_sound_set_min_distance(sound, minDistance);
    ma_sound_set_max_distance(sound, maxDistance);
    ma_sound_set_rolloff(sound, 1.0f);
    ma_sound_set_doppler_factor(sound, 0.0f); // one-shots don't move; skips the pitch wobble a moving listener gives
    ma_sound_start(sound);
}

void AudioSystem::SetListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up) {
    s_ListenerPosition = position;
    if (!s_EngineInitialized)
        return;
    ma_engine_listener_set_position(&s_Engine, 0, position.x, position.y, position.z);
    ma_engine_listener_set_direction(&s_Engine, 0, forward.x, forward.y, forward.z);
    ma_engine_listener_set_world_up(&s_Engine, 0, up.x, up.y, up.z);
}

const glm::vec3& AudioSystem::GetListenerPosition() {
    return s_ListenerPosition;
}

void AudioSystem::SetMasterVolume(float volume) {
    if (s_EngineInitialized)
        ma_engine_set_volume(&s_Engine, glm::max(volume, 0.0f));
}

} // namespace Wankel
