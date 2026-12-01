// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Port of Silicate's RenderTexture (texture.cpp) to OpenGL ES on iOS.
//
// Silicate (desktop GL 3):  scene -> FBO -> YUV shader passes -> glReadPixels
//                           into a ring of PBOs guarded by glFenceSync, mapped
//                           later and handed to FFmpeg.
// Quartz (OpenGL ES 2/3):   scene -> FBO -> convert pass (flip + fade) straight
//                           into an IOSurface-backed CVPixelBuffer (obtained
//                           through CVOpenGLESTextureCache) guarded by an
//                           APPLE_sync fence, handed to AVAssetWriter without
//                           any CPU copy. The hardware encoder converts BGRA to
//                           YUV itself.
//
// No Geode / cocos dependency: the scene is drawn through a callback so the
// same code runs in the simulator test harness.
#pragma once

#include <CoreVideo/CoreVideo.h>
#include <OpenGLES/ES2/gl.h>
#include <OpenGLES/ES2/glext.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "pass.hpp"

namespace quartz {
    // Snapshot of every piece of GL state our own passes touch. Restoring it
    // exactly keeps cocos2d's GL state cache (ccGLUseProgram, ccGLBindTexture2D,
    // ccGLEnableVertexAttribs, ccGLBlendFunc, ccGLBindVAO) in sync with GL.
    struct GLStateSnapshot {
        GLint framebuffer = 0;
        GLint renderbuffer = 0;
        GLint viewport[4] = {0, 0, 0, 0};
        GLint program = 0;
        GLint activeTexture = GL_TEXTURE0;
        GLint texture0 = 0;
        GLint arrayBuffer = 0;
        GLint vertexArray = 0;
        GLint attribEnabled[3] = {0, 0, 0};
        GLboolean blend = GL_FALSE;
        GLint blendSrcRGB = GL_ONE, blendDstRGB = GL_ZERO;
        GLint blendSrcAlpha = GL_ONE, blendDstAlpha = GL_ZERO;
        GLboolean scissor = GL_FALSE;
        GLboolean depthTest = GL_FALSE;
        GLboolean stencilTest = GL_FALSE;
        GLboolean cullFace = GL_FALSE;
        GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
        GLfloat clearColor[4] = {0, 0, 0, 0};

        void capture(bool hasVAO);
        void restore(bool hasVAO) const;
    };

    class RenderTexture {
       public:
        // Frames that may be in flight between issue() and the encoder.
        // Silicate used 8 PBO slots; on iOS a 4K BGRA buffer is 33 MB, so the
        // ring is sized to a memory budget (3..8 frames).
        static int ringSizeFor(int width, int height) {
            constexpr double budget = 120.0 * 1024 * 1024;
            double frameBytes = static_cast<double>(width) * height * 4.0;
            int n = static_cast<int>(budget / frameBytes);
            return n < 3 ? 3 : (n > 8 ? 8 : n);
        }
        int ringSize() const { return m_ringSize; }

        // Must be called on the GL thread with the game's context current.
        // The pool must produce BGRA, IOSurface-backed, GLES-compatible
        // buffers of exactly width x height.
        bool init(int width, int height, CVPixelBufferPoolRef pool, std::string& error);
        void destroy();
        bool isInitialized() const { return m_initialized; }

        // Silicate's RenderTexture::issue(): draws the scene into the scene
        // FBO, then renders the convert pass into a fresh pixel buffer and
        // fences it. Returns false if no pixel buffer could be obtained.
        bool issue(float fadeThreshold, std::function<void()> const& drawScene);

        // Silicate's tryHarvest(): returns the oldest in-flight pixel buffer
        // whose rendering has finished (+1 retained, caller releases), or
        // nullptr if it is still in flight. With block = true, waits up to 1s.
        CVPixelBufferRef tryHarvest(bool block);

        int64_t issuedCount() const { return m_issued; }
        int64_t harvestedCount() const { return m_harvested; }
        int inFlight() const { return static_cast<int>(m_slots.size()); }

        // Silicate's displayPreview(): letterboxed copy of the last scene frame
        // into the given framebuffer (the EAGLView's on iOS).
        void displayPreview(GLint targetFramebuffer, int targetWidth, int targetHeight);

        int width() const { return m_width; }
        int height() const { return m_height; }
        // true: render straight into IOSurface pixel buffers (devices);
        // false: glReadPixels fallback (e.g. the simulator)
        bool isZeroCopy() const { return m_zeroCopy; }

       private:
        struct Slot {
            CVPixelBufferRef buffer = nullptr;
            CVOpenGLESTextureRef texture = nullptr;
            GLsync fence = nullptr;
            bool ready = false;  // readback path: the data is already in the buffer
        };

        void drawQuad(QuadProgram const& prog, GLuint texture, float const rect[4], float flip, float fade,
                      float bgra = 0.f);
        void releaseSlot(Slot& slot);
        bool probeZeroCopy();
        bool createReadbackTarget(std::string& error);
        bool readbackInto(CVPixelBufferRef buffer, float fadeThreshold);

        bool m_initialized = false;
        int m_ringSize = 3;
        int m_width = 0;
        int m_height = 0;

        bool m_hasVAO = false;
        bool m_hasAppleSync = false;
        bool m_hasPackedDepthStencil = false;

        CVPixelBufferPoolRef m_pool = nullptr;
        CVOpenGLESTextureCacheRef m_textureCache = nullptr;

        GLuint m_sceneFbo = 0;
        GLuint m_sceneTex = 0;
        GLuint m_sceneDepthStencil = 0;
        GLuint m_outputFbo = 0;
        GLuint m_quadVbo = 0;
        GLuint m_quadVao = 0;

        bool m_zeroCopy = true;
        GLuint m_readbackFbo = 0;
        GLuint m_readbackTex = 0;
        std::vector<uint8_t> m_readbackRows;

        QuadProgram m_convert;
        QuadProgram m_copy;

        std::deque<Slot> m_slots;
        int64_t m_issued = 0;
        int64_t m_harvested = 0;
        bool m_hasFrame = false;
    };
}
