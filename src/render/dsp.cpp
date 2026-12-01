// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "dsp.hpp"

#include <Geode/binding/FMODAudioEngine.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace geode::prelude;

namespace quartz {
    // FMOD channel order: FL FR C LFE SL SR [BL BR]
    static void mixToStereo(float const* in, unsigned int frames, int channels, float attenuation,
                            std::vector<float>& out, AudioMonitorRing* monitor, std::vector<float>& scratch) {
        constexpr float k = 0.70710678f;
        size_t base = out.size();
        out.resize(base + static_cast<size_t>(frames) * 2);
        float* dst = out.data() + base;
        if (monitor) scratch.resize(static_cast<size_t>(frames) * 2);

        for (unsigned int i = 0; i < frames; ++i) {
            float const* f = in + static_cast<size_t>(i) * static_cast<size_t>(std::max(channels, 1));
            float l = 0.f, r = 0.f;
            if (channels == 1) {
                l = r = f[0];
            } else if (channels >= 2) {
                l = f[0];
                r = f[1];
                if (channels >= 3) {
                    l += k * f[2];
                    r += k * f[2];
                }
                if (channels >= 6) {
                    l += k * f[4];
                    r += k * f[5];
                }
                if (channels >= 8) {
                    l += k * f[6];
                    r += k * f[7];
                }
            }
            // Silicate clamps first, then applies the fade
            l = std::clamp(l, -1.f, 1.f);
            r = std::clamp(r, -1.f, 1.f);
            dst[i * 2] = l * attenuation;
            dst[i * 2 + 1] = r * attenuation;
            if (monitor) {
                // the preview gets the un-faded signal, the fade is applied on playback
                scratch[i * 2] = l;
                scratch[i * 2 + 1] = r;
            }
        }

        if (monitor) monitor->push(scratch.data(), scratch.size());
    }

    FMOD_RESULT F_CALLBACK AudioRecorder::readCallback(FMOD_DSP_STATE*, float* inBuffer, float* outBuffer,
                                                       unsigned int length, int inChannels, int* outChannels) {
        auto* rec = AudioRecorder::get();
        int channels = inChannels > 0 ? inChannels : 2;
        int outCh = (outChannels && *outChannels > 0) ? *outChannels : channels;

        if (rec->m_attached && rec->m_gateOpen && inBuffer) {
            mixToStereo(inBuffer, length, channels, rec->m_attenuation, rec->m_buffer,
                        rec->m_monSystem ? &rec->m_monRing : nullptr, rec->m_scratch);
            rec->m_mixedSamples += length;
        }

        // nothing reaches the (non-realtime) output while rendering
        if (outBuffer) {
            std::memset(outBuffer, 0, static_cast<size_t>(length) * static_cast<size_t>(outCh) * sizeof(float));
        }
        return FMOD_OK;
    }

    FMOD_RESULT F_CALLBACK AudioRecorder::monitorReadCallback(FMOD_SOUND*, void* data, unsigned int datalen) {
        auto* rec = AudioRecorder::get();
        auto* out = static_cast<float*>(data);
        const unsigned int n = datalen / sizeof(float);
        const size_t got = rec->m_monRing.pop(out, n);

        const float gain = rec->m_monVolume.load(std::memory_order_relaxed) *
                           rec->m_monAttenuation.load(std::memory_order_relaxed);
        for (size_t i = 0; i < got; ++i) out[i] *= gain;
        if (got < n) std::memset(out + got, 0, (n - got) * sizeof(float));
        return FMOD_OK;
    }

    geode::Result<> AudioRecorder::attach(double musicVolume, double sfxVolume, bool monitor) {
        if (m_attached) return Ok();

        auto engine = FMODAudioEngine::get();
        if (!engine || !engine->m_system) return Err("FMOD is not initialised");
        FMOD::System* system = engine->m_system;

        m_master = nullptr;
        if (system->getMasterChannelGroup(&m_master) != FMOD_OK || !m_master) {
            return Err("Could not get the FMOD master channel group");
        }

        FMOD_DSP_DESCRIPTION desc = {};
        desc.pluginsdkversion = FMOD_PLUGIN_SDK_VERSION;
        std::snprintf(desc.name, sizeof(desc.name), "%s", "quartz recorder");
        desc.version = 0x00010000;
        desc.numinputbuffers = 1;
        desc.numoutputbuffers = 1;
        desc.read = &AudioRecorder::readCallback;

        m_dsp = nullptr;
        if (auto r = system->createDSP(&desc, &m_dsp); r != FMOD_OK || !m_dsp) {
            m_dsp = nullptr;
            return Err("Could not create the FMOD capture DSP (error {})", static_cast<int>(r));
        }

        int numDsps = 0;
        m_master->getNumDSPs(&numDsps);
        if (auto r = m_master->addDSP(numDsps, m_dsp); r != FMOD_OK) {
            m_dsp->release();
            m_dsp = nullptr;
            return Err("Could not attach the FMOD capture DSP (error {})", static_cast<int>(r));
        }
        m_dsp->setMeteringEnabled(true, false);

        m_previousMusicVolume = engine->getBackgroundMusicVolume();
        m_previousSFXVolume = engine->getEffectsVolume();

        // bots' "audio speed" features change the master pitch; renders must
        // be at 1x so the audio matches the fixed-step picture
        m_previousMasterPitch = 1.0f;
        m_master->getPitch(&m_previousMasterPitch);
        m_master->setPitch(1.0f);
        m_master->setPaused(false);

        int preRate = 0;
        FMOD_SPEAKERMODE preMode = FMOD_SPEAKERMODE_DEFAULT;
        system->getSoftwareFormat(&preRate, &preMode, nullptr);
        m_previousOutput = FMOD_OUTPUTTYPE_AUTODETECT;
        system->getOutput(&m_previousOutput);

        if (auto r = system->setOutput(FMOD_OUTPUTTYPE_NOSOUND_NRT); r != FMOD_OK) {
            m_master->removeDSP(m_dsp);
            m_dsp->release();
            m_dsp = nullptr;
            m_master->setPitch(m_previousMasterPitch);
            return Err("Could not switch FMOD to non-realtime output (error {})", static_cast<int>(r));
        }

        engine->setEffectsVolume(static_cast<float>(sfxVolume));
        engine->setBackgroundMusicVolume(static_cast<float>(musicVolume));

        int rate = 0;
        system->getSoftwareFormat(&rate, nullptr, nullptr);
        if (rate != preRate) {
            log::warn("[audio] FMOD software rate changed from {} Hz to {} Hz after switching to NRT", preRate, rate);
        }
        m_sampleRate = rate > 0 ? rate : 48000;
        m_channels = 2;  // the collected buffer is always stereo

        m_mixedSamples = 0;
        m_targetSamples = 0;
        m_attenuation = 1.0f;
        m_buffer.clear();
        m_bufferStart = 0;
        m_gateOpen = false;
        m_warnedNoProgress = false;
        m_attached = true;

        unsigned int blockLength = 0;
        int blockCount = 0;
        system->getDSPBufferSize(&blockLength, &blockCount);
        log::info("[audio] capturing at {} Hz, DSP block {} x {}", m_sampleRate, blockLength, blockCount);

        if (monitor) {
            m_monVolume.store(m_previousMusicVolume, std::memory_order_relaxed);
            this->startMonitor();
        }
        return Ok();
    }

    void AudioRecorder::detach() {
        if (!m_attached) return;

        this->stopMonitor();

        auto engine = FMODAudioEngine::get();
        if (m_master && m_dsp) m_master->removeDSP(m_dsp);
        if (m_dsp) {
            m_dsp->release();
            m_dsp = nullptr;
        }
        if (m_master) {
            m_master->setPitch(m_previousMasterPitch);
            m_master->setPaused(false);
        }

        m_attached = false;
        m_gateOpen = false;

        if (engine) {
            engine->setEffectsVolume(m_previousSFXVolume);
            engine->setBackgroundMusicVolume(m_previousMusicVolume);
            if (engine->m_system) {
                auto output = m_previousOutput == FMOD_OUTPUTTYPE_NOSOUND_NRT ? FMOD_OUTPUTTYPE_AUTODETECT
                                                                              : m_previousOutput;
                if (engine->m_system->setOutput(output) != FMOD_OK) {
                    engine->m_system->setOutput(FMOD_OUTPUTTYPE_AUTODETECT);
                }
            }
        }

        m_buffer.clear();
        m_buffer.shrink_to_fit();
        log::info("[audio] detached");
    }

    void AudioRecorder::advance(float dt, int64_t targetSample, float attenuation) {
        if (!m_attached) return;

        m_targetSamples = targetSample;
        m_attenuation = attenuation;
        m_monAttenuation.store(attenuation, std::memory_order_relaxed);

        // Silicate's unpause(): GD's own FMODAudioEngine::update calls are
        // blocked while rendering; this one runs after the game step so SFX
        // queued during the step are mixed into this frame.
        auto engine = FMODAudioEngine::get();
        m_gateOpen = true;
        engine->update(dt);
        // FMODAudioEngine::update normally calls System::update once, which
        // mixes up to the target in the hook. If it did not (or another mod's
        // hook skipped it), drive the mixer directly so the clock still lands
        // on the end of this video frame.
        if (m_mixedSamples < m_targetSamples && engine->m_system) {
            engine->m_system->update();
        }
        m_gateOpen = false;

        if (m_monSystem) m_monSystem->update();
    }

    FMOD_RESULT AudioRecorder::onSystemUpdate(FMOD::System* self) {
        // cheap check first: FMODAudioEngine::get() would create the engine
        // if this ran while it is still being constructed
        if (!m_attached) {
            return self->update();  // calls the next hook / the original
        }
        auto engine = FMODAudioEngine::get();
        if (!engine || self != engine->m_system) {
            return self->update();  // e.g. the audio preview's own system
        }
        if (!m_gateOpen) {
            return FMOD_OK;  // the mixer only advances when the renderer says so
        }

        // other mods (e.g. a bot's audio speed) may set the master pitch after
        // every engine update; the render is always 1x
        if (m_master) m_master->setPitch(1.0f);

        unsigned int blockLength = 0;
        int blockCount = 0;
        self->getDSPBufferSize(&blockLength, &blockCount);
        if (blockLength == 0) blockLength = 1024;

        // in NOSOUND_NRT every update mixes exactly one block
        int64_t needed = m_targetSamples - m_mixedSamples;
        int64_t maxIterations = needed > 0 ? needed / blockLength + 4 : 0;

        FMOD_RESULT result = FMOD_OK;
        for (int64_t i = 0; i < maxIterations && m_mixedSamples < m_targetSamples; ++i) {
            int64_t before = m_mixedSamples;
            result = self->update();
            if (m_mixedSamples == before) {
                // The update did not reach our DSP (FMOD may skip an idle graph).
                // Count the block as silence so the audio clock keeps pace with
                // the picture instead of drifting behind it.
                if (!m_warnedNoProgress) {
                    m_warnedNoProgress = true;
                    log::warn("[audio] FMOD::System::update did not reach the capture DSP (result {}); "
                              "inserting silence",
                              static_cast<int>(result));
                }
                m_buffer.resize(m_buffer.size() + static_cast<size_t>(blockLength) * 2, 0.0f);
                m_mixedSamples += blockLength;
            }
        }
        return result;
    }

    void AudioRecorder::startMonitor() {
        if (m_monSystem) return;

        if (FMOD::System_Create(&m_monSystem) != FMOD_OK || !m_monSystem) {
            m_monSystem = nullptr;
            log::warn("[monitor] failed to create FMOD system");
            return;
        }

        m_monSystem->setSoftwareFormat(m_sampleRate, FMOD_SPEAKERMODE_STEREO, 0);
        if (m_monSystem->init(32, FMOD_INIT_NORMAL, nullptr) != FMOD_OK) {
            m_monSystem->release();
            m_monSystem = nullptr;
            log::warn("[monitor] failed to init FMOD system");
            return;
        }

        m_monRing.init(static_cast<size_t>(m_sampleRate) * 2 / 2);  // half a second of stereo

        FMOD_CREATESOUNDEXINFO ex = {};
        ex.cbsize = sizeof(FMOD_CREATESOUNDEXINFO);
        ex.numchannels = 2;
        ex.defaultfrequency = m_sampleRate;
        ex.format = FMOD_SOUND_FORMAT_PCMFLOAT;
        ex.decodebuffersize = 1024;
        ex.length = static_cast<unsigned int>(m_sampleRate) * 2 * sizeof(float);
        ex.pcmreadcallback = &AudioRecorder::monitorReadCallback;

        if (m_monSystem->createSound(nullptr, FMOD_OPENUSER | FMOD_CREATESTREAM | FMOD_LOOP_NORMAL, &ex,
                                     &m_monSound) != FMOD_OK) {
            log::warn("[monitor] failed to create stream");
            this->stopMonitor();
            return;
        }

        m_monSystem->playSound(m_monSound, nullptr, false, &m_monChannel);
        log::info("[monitor] audio preview running at {} Hz", m_sampleRate);
    }

    void AudioRecorder::stopMonitor() {
        if (m_monChannel) {
            m_monChannel->stop();
            m_monChannel = nullptr;
        }
        if (m_monSound) {
            m_monSound->release();
            m_monSound = nullptr;
        }
        if (m_monSystem) {
            m_monSystem->close();
            m_monSystem->release();
            m_monSystem = nullptr;
        }
        m_monRing.clear();
    }
}
