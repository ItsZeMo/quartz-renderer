// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Port of Silicate's AudioRecorder (dsp.cpp + the FMOD hooks in
// hooks/FMODAudioEngine.cpp).
//
// While rendering, FMOD's output is switched to FMOD_OUTPUTTYPE_NOSOUND_NRT so
// the mixer only advances when System::update() is called. A custom DSP on the
// master channel group collects every mixed block. Each video frame the renderer
// opens the gate and calls FMODAudioEngine::update(dt); the System::update hook
// then mixes blocks until the audio clock reaches the end of that video frame,
// so music and SFX stay locked to the picture however fast the device renders.
#pragma once

#include <Geode/Geode.hpp>

#include <atomic>
#include <cstdint>
#include <vector>

namespace quartz {
    // Lock-free single producer / single consumer ring used by the audio
    // preview (Silicate's AudioMonitorRing).
    class AudioMonitorRing {
       public:
        void init(size_t capacity) {
            m_data.assign(capacity, 0.0f);
            m_capacity = capacity;
            clear();
        }

        void clear() {
            m_read.store(0, std::memory_order_relaxed);
            m_write.store(0, std::memory_order_relaxed);
        }

        void push(float const* src, size_t n) {
            if (m_capacity == 0) return;
            const size_t w = m_write.load(std::memory_order_relaxed);
            const size_t r = m_read.load(std::memory_order_acquire);
            const size_t space = m_capacity - (w - r);
            if (n > space) n = space;  // drop the overflow to bound latency
            for (size_t i = 0; i < n; ++i) m_data[(w + i) % m_capacity] = src[i];
            m_write.store(w + n, std::memory_order_release);
        }

        size_t pop(float* dst, size_t n) {
            if (m_capacity == 0) return 0;
            const size_t r = m_read.load(std::memory_order_relaxed);
            const size_t w = m_write.load(std::memory_order_acquire);
            const size_t take = std::min(n, w - r);
            for (size_t i = 0; i < take; ++i) dst[i] = m_data[(r + i) % m_capacity];
            m_read.store(r + take, std::memory_order_release);
            return take;
        }

       private:
        std::vector<float> m_data;
        size_t m_capacity = 0;
        std::atomic<size_t> m_write{0};
        std::atomic<size_t> m_read{0};
    };

    class AudioRecorder {
       public:
        static AudioRecorder* get() {
            static AudioRecorder instance;
            return &instance;
        }

        // init() + attach() of Silicate: creates the DSP, sets the render
        // volumes and switches FMOD to non-realtime output.
        geode::Result<> attach(double musicVolume, double sfxVolume, bool monitor);
        // detach() + uninit() of Silicate: restores volumes and output.
        void detach();

        bool isAttached() const { return m_attached; }
        int sampleRate() const { return m_sampleRate; }
        int channels() const { return m_channels; }

        // Advances the audio clock to `targetSample` (exclusive) by running one
        // FMODAudioEngine::update(dt) with the gate open. `attenuation` is the
        // fade applied to the collected samples (Silicate's m_fadeThreshold).
        void advance(float dt, int64_t targetSample, float attenuation);

        // Samples collected since the last takeCollected() call, interleaved
        // with channels() channels, starting at sample index collectedStart().
        std::vector<float>& collected() { return m_buffer; }
        int64_t collectedStart() const { return m_bufferStart; }
        void takeCollected() {
            m_bufferStart += static_cast<int64_t>(m_buffer.size() / std::max(1, m_channels));
            m_buffer.clear();
        }

        // --- used by the hooks
        bool shouldBlockEngineUpdate() const { return m_attached && !m_gateOpen; }
        FMOD_RESULT onSystemUpdate(FMOD::System* self);

        static FMOD_RESULT F_CALLBACK readCallback(FMOD_DSP_STATE* state, float* inBuffer, float* outBuffer,
                                                   unsigned int length, int inChannels, int* outChannels);
        static FMOD_RESULT F_CALLBACK monitorReadCallback(FMOD_SOUND* sound, void* data, unsigned int datalen);

       private:
        void startMonitor();
        void stopMonitor();

        bool m_attached = false;
        bool m_gateOpen = false;
        bool m_warnedNoProgress = false;

        FMOD::ChannelGroup* m_master = nullptr;
        FMOD::DSP* m_dsp = nullptr;

        int m_sampleRate = 0;
        int m_channels = 0;

        // audio clock: samples mixed by NRT updates since attach()
        int64_t m_mixedSamples = 0;
        int64_t m_targetSamples = 0;
        float m_attenuation = 1.0f;

        std::vector<float> m_buffer;
        std::vector<float> m_scratch;
        int64_t m_bufferStart = 0;

        float m_previousMusicVolume = 1.0f;
        float m_previousSFXVolume = 1.0f;
        float m_previousMasterPitch = 1.0f;
        FMOD_OUTPUTTYPE m_previousOutput = FMOD_OUTPUTTYPE_AUTODETECT;

        // audio preview (Silicate's monitor)
        FMOD::System* m_monSystem = nullptr;
        FMOD::Sound* m_monSound = nullptr;
        FMOD::Channel* m_monChannel = nullptr;
        AudioMonitorRing m_monRing;
        std::atomic<float> m_monVolume{1.0f};
        std::atomic<float> m_monAttenuation{1.0f};
    };
}
