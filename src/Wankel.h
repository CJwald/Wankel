#pragma once

// -----------------------------
// Core
// -----------------------------
#include "Wankel/Core/Application.h"
#include "Wankel/Core/JobSystem.h"
#include "Wankel/Core/Layer.h"
#include "Wankel/Core/Log.h"
#include "Wankel/Core/Input.h"
#include "Wankel/Core/ControllerInput.h"
#include "Wankel/Core/GamepadCodes.h"

// -----------------------------
// Events
// -----------------------------
#include "Wankel/Core/Events/Event.h"
#include "Wankel/Core/Events/ApplicationEvent.h"
#include "Wankel/Core/Events/KeyEvent.h"
#include "Wankel/Core/Events/MouseEvent.h"

// -----------------------------
// ECS
// -----------------------------
#include "Wankel/ECS/Scene.h"
#include "Wankel/ECS/Entity.h"
#include "Wankel/ECS/Components.h"

// -----------------------------
// Networking
// -----------------------------
#include "Wankel/Networking/NetChannel.h"
#include "Wankel/Networking/NetDispatch.h"
#include "Wankel/Networking/NetHost.h"
#include "Wankel/Networking/NetMessage.h"
#include "Wankel/Networking/NetMessageTypes.h"
#include "Wankel/Networking/NetSerialize.h"
#include "Wankel/Networking/Replication/ReplicationComponents.h"
#include "Wankel/Networking/Replication/ReplicationRegistry.h"
#include "Wankel/Networking/Replication/ReplicationSystem.h"

// -----------------------------
// Renderer
// -----------------------------
#include "Wankel/Renderer/Renderer.h"
#include "Wankel/Renderer/Shader.h" // Maybe remove in the future
#include "Wankel/Renderer/StorageBuffer.h"
#include "Wankel/Renderer/Camera.h"

// -----------------------------
// Particles
// -----------------------------
#include "Wankel/Particles/ParticleEffect.h"
#include "Wankel/Particles/ParticleEffectLibrary.h"
#include "Wankel/Particles/ParticleLibrary.h"
#include "Wankel/Particles/ParticleSystem.h"
#include "Wankel/Particles/Editor/ParticleEditor.h"
#include "Wankel/Renderer/Editor/TerrainVariationPanel.h"
#include "Wankel/ECS/Systems/ParticleEmitterSystem.h"

// -----------------------------
// ImGui
// -----------------------------
#include "Wankel/Core/ImGui/ImGuiLayer.h"
#include "Wankel/Core/ImGui/ImGuiTheme.h"

// -----------------------------
// Math
// -----------------------------
#include "Wankel/Math/Math.h"
#include "Wankel/Math/Random.h"
#include "Wankel/Math/Noise.h"
#include "Wankel/Math/Hash.h"
#include "Wankel/Math/SeededRandom.h"
