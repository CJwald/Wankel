#include "wkpch.h"
#include "Wankel/Core/Application.h"
#include "Wankel/Core/ImGui/ImGuiLayer.h"
#include "Wankel/Core/Input.h"
#include "Wankel/Renderer/Renderer.h"
#include "Wankel/Core/InputSystem.h"
#include "Wankel/Core/JobSystem.h"
#include "Wankel/Audio/AudioSystem.h"
#include "Wankel/Assets/AssetManager.h"

#include <chrono>
#include <thread>


namespace Wankel {
#define BIND_EVENT_FN(x) std::bind(&Application::x, this, std::placeholders::_1)


Application::Application(const ApplicationSpecification& spec) : m_Spec(spec) {
    s_Instance = this;

    if (!m_Spec.Headless) {
        m_Window = std::unique_ptr<Window>(Window::Create());
        m_Window->SetEventCallback(BIND_EVENT_FN(OnEvent));

        Renderer::Init();

        if (!InputSystem::Init())
            WK_CORE_WARNING("Gamepad input disabled: SDL failed to initialize");

        AudioSystem::Init();
    }

    JobSystem::Init(); // needed headless too - network I/O and world-gen work both run through it

    if (!m_Spec.Headless) {
        m_ImGuiLayer = new ImGuiLayer();
        PushOverlay(m_ImGuiLayer);
    }
}


Application::~Application() {
    JobSystem::Shutdown();
    AssetManager::Clear();
    if (!m_Spec.Headless) {
        // While m_Window's GL context still exists - Renderer's statics (e.g. terrain texture arrays)
        // would otherwise be freed by static destructors after it's gone, crashing on exit.
        Renderer::Shutdown();
        AudioSystem::Shutdown();
        InputSystem::Shutdown();
    }
}


void Application::PushLayer(Layer* layer) {
    m_LayerStack.PushLayer(layer);
    layer->OnAttach();
}


void Application::PushOverlay(Layer* layer) {
    m_LayerStack.PushOverlay(layer);
    layer->OnAttach();
}


void Application::Run() {
    // Headless has no Window::OnUpdate() vsync wait to pace the loop, so it paces itself against
    // m_Spec.TargetTickRate instead - a single config value so a server can drop from a 60Hz dev
    // target to 30Hz for a real release without touching this loop.
    using Clock = std::chrono::steady_clock;
    auto tickStart = Clock::now();

    // Smoothed like Scene's system timings, so the readout is steady.
    auto lap = [](Clock::time_point& mark, float& average) {
        auto now = Clock::now();
        average += (std::chrono::duration<float, std::milli>(now - mark).count() - average) * 0.1f;
        mark = now;
    };

    while (m_Running) {
        auto mark = Clock::now();
        JobSystem::RunMainThreadQueue();
        lap(mark, m_FrameTimings.MainThreadJobsMs);

        if (!m_Spec.Headless) {
            InputSystem::PollControllers();
            m_Window->OnUpdate();
            Renderer::Clear();
            lap(mark, m_FrameTimings.WindowMs);
        }

        for (Layer* layer : m_LayerStack)
            layer->OnUpdate();
        lap(mark, m_FrameTimings.LayersMs);

        if (!m_Spec.Headless) {
            Input::ResetMouseDelta();

            m_ImGuiLayer->Begin();

            for (Layer* layer : m_LayerStack)
                layer->OnImGuiRender(); // optional but recommended

            m_ImGuiLayer->End();
            lap(mark, m_FrameTimings.ImGuiMs);
        } else {
            auto tickDuration = std::chrono::duration<double>(1.0 / m_Spec.TargetTickRate);
            auto nextTick = tickStart + std::chrono::duration_cast<Clock::duration>(tickDuration);
            std::this_thread::sleep_until(nextTick);
            tickStart = Clock::now();
        }
    }
}


void Application::OnEvent(Event& event) {
    EventDispatcher dispatcher(event);

    dispatcher.Dispatch<WindowCloseEvent>(BIND_EVENT_FN(OnWindowClose));
    dispatcher.Dispatch<WindowResizeEvent>(BIND_EVENT_FN(OnWindowResize));

    for (auto it = m_LayerStack.end(); it != m_LayerStack.begin();) {
        (*--it)->OnEvent(event);
        if (event.IsHandled())
            break;
    }
}


bool Application::OnWindowClose(WindowCloseEvent& e) {
    m_Running = false;
    return true;
}


bool Application::OnWindowResize(WindowResizeEvent& e) {
    Renderer::OnWindowResize(e.GetWidth(), e.GetHeight());

    for (Layer* layer : m_LayerStack)
        layer->OnEvent(e);

    return false;
}


Application* Application::s_Instance = nullptr;


} // namespace Wankel
