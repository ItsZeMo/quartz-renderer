// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "texture.hpp"

#import <OpenGLES/EAGL.h>
#import <CoreVideo/CVOpenGLESTextureCache.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace quartz {
    static bool hasExtension(char const* extensions, char const* name) {
        if (!extensions || !name) return false;
        size_t len = std::strlen(name);
        char const* p = extensions;
        while ((p = std::strstr(p, name)) != nullptr) {
            bool startOk = (p == extensions) || p[-1] == ' ';
            bool endOk = p[len] == ' ' || p[len] == '\0';
            if (startOk && endOk) return true;
            p += len;
        }
        return false;
    }

    // ------------------------------------------------------------------
    // GL state snapshot

    void GLStateSnapshot::capture(bool hasVAO) {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &renderbuffer);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture0);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &arrayBuffer);
        vertexArray = 0;
        if (hasVAO) glGetIntegerv(GL_VERTEX_ARRAY_BINDING_OES, &vertexArray);
        for (GLuint i = 0; i < 3; ++i) {
            glGetVertexAttribiv(i, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &attribEnabled[i]);
        }
        blend = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_BLEND_SRC_RGB, &blendSrcRGB);
        glGetIntegerv(GL_BLEND_DST_RGB, &blendDstRGB);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &blendSrcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &blendDstAlpha);
        scissor = glIsEnabled(GL_SCISSOR_TEST);
        depthTest = glIsEnabled(GL_DEPTH_TEST);
        stencilTest = glIsEnabled(GL_STENCIL_TEST);
        cullFace = glIsEnabled(GL_CULL_FACE);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
    }

    static void setCap(GLenum cap, GLboolean on) {
        if (on) glEnable(cap);
        else glDisable(cap);
    }

    void GLStateSnapshot::restore(bool hasVAO) const {
        if (hasVAO) glBindVertexArrayOES(static_cast<GLuint>(vertexArray));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(arrayBuffer));
        // attribute enables live in the bound VAO, so restore them after it
        for (GLuint i = 0; i < 3; ++i) {
            if (attribEnabled[i]) glEnableVertexAttribArray(i);
            else glDisableVertexAttribArray(i);
        }
        glUseProgram(static_cast<GLuint>(program));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(texture0));
        glActiveTexture(static_cast<GLenum>(activeTexture));
        setCap(GL_BLEND, blend);
        glBlendFuncSeparate(blendSrcRGB, blendDstRGB, blendSrcAlpha, blendDstAlpha);
        setCap(GL_SCISSOR_TEST, scissor);
        setCap(GL_DEPTH_TEST, depthTest);
        setCap(GL_STENCIL_TEST, stencilTest);
        setCap(GL_CULL_FACE, cullFace);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(renderbuffer));
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(framebuffer));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    }

    // ------------------------------------------------------------------
    // RenderTexture

    bool RenderTexture::init(int width, int height, CVPixelBufferPoolRef pool, std::string& error) {
        this->destroy();

        EAGLContext* context = [EAGLContext currentContext];
        if (!context) {
            error = "No current OpenGL ES context";
            return false;
        }
        if (!pool) {
            error = "No pixel buffer pool";
            return false;
        }

        char const* extensions = reinterpret_cast<char const*>(glGetString(GL_EXTENSIONS));
        bool es3 = context.API >= kEAGLRenderingAPIOpenGLES3;
        m_hasVAO = es3 || hasExtension(extensions, "GL_OES_vertex_array_object");
        m_hasAppleSync = hasExtension(extensions, "GL_APPLE_sync");
        m_hasPackedDepthStencil = es3 || hasExtension(extensions, "GL_OES_packed_depth_stencil");

        GLint maxTexture = 0, maxRenderbuffer = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTexture);
        glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &maxRenderbuffer);
        int maxSize = std::min(maxTexture, maxRenderbuffer);
        if (width <= 0 || height <= 0 || width > maxSize || height > maxSize) {
            error = "Resolution " + std::to_string(width) + "x" + std::to_string(height) +
                    " is not supported by this GPU (max " + std::to_string(maxSize) + ")";
            return false;
        }

        glLog(LogInfo, std::string("[capture] GL ") + reinterpret_cast<char const*>(glGetString(GL_VERSION)) +
                           " | VAO " + (m_hasVAO ? "yes" : "no") + " | APPLE_sync " +
                           (m_hasAppleSync ? "yes" : "no") + " | packed depth/stencil " +
                           (m_hasPackedDepthStencil ? "yes" : "no"));

        GLStateSnapshot saved;
        saved.capture(m_hasVAO);

        CVReturn cvErr = CVOpenGLESTextureCacheCreate(kCFAllocatorDefault, nullptr, context, nullptr, &m_textureCache);
        if (cvErr != kCVReturnSuccess || !m_textureCache) {
            saved.restore(m_hasVAO);
            error = "CVOpenGLESTextureCacheCreate failed (" + std::to_string(cvErr) + ")";
            m_textureCache = nullptr;
            return false;
        }

        m_width = width;
        m_height = height;
        m_ringSize = ringSizeFor(width, height);
        m_pool = CVPixelBufferPoolRetain(pool);

        // scene colour target
        glGenTextures(1, &m_sceneTex);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_sceneTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

        glGenFramebuffers(1, &m_sceneFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_sceneTex, 0);

        // cocos clipping nodes need a stencil buffer
        glGenRenderbuffers(1, &m_sceneDepthStencil);
        glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepthStencil);
        if (m_hasPackedDepthStencil) {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepthStencil);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepthStencil);
        } else {
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, width, height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepthStencil);
        }

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            saved.restore(m_hasVAO);
            this->destroy();
            error = "Scene framebuffer incomplete (0x" + std::to_string(status) + ")";
            return false;
        }

        glGenFramebuffers(1, &m_outputFbo);

        // unit quad: position (0..1) and texcoord (0..1), drawn as a strip
        static const GLfloat quad[] = {
            0.f, 0.f, 0.f, 0.f,
            1.f, 0.f, 1.f, 0.f,
            0.f, 1.f, 0.f, 1.f,
            1.f, 1.f, 1.f, 1.f,
        };
        glGenBuffers(1, &m_quadVbo);
        glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);

        // Our quad gets its own VAO. cocos2d's ccGLEnableVertexAttribs caches
        // the attribute enables of VAO 0 and only calls glEnable/Disable when
        // its cache changes, so touching VAO 0 here (while another VAO, e.g. a
        // CCTextureAtlas one, is bound and gets restored) would leave sprites
        // drawing without texture coordinates.
        if (m_hasVAO) {
            glGenVertexArraysOES(1, &m_quadVao);
            glBindVertexArrayOES(m_quadVao);
            glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
            glEnableVertexAttribArray(kAttribPosition);
            glEnableVertexAttribArray(kAttribTexCoord);
            glVertexAttribPointer(kAttribPosition, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                                  reinterpret_cast<void*>(0));
            glVertexAttribPointer(kAttribTexCoord, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                                  reinterpret_cast<void*>(2 * sizeof(GLfloat)));
        }

        bool programsOk = m_convert.create(kQuadVertexShader, kConvertFragmentShader) &&
                          m_copy.create(kQuadVertexShader, kCopyFragmentShader);

        // IOSurface textures are the fast path on devices; the simulator's
        // software GLES renderer rejects them, so fall back to glReadPixels
        m_zeroCopy = programsOk && this->probeZeroCopy();
        bool readbackOk = true;
        if (programsOk && !m_zeroCopy) {
            glLog(LogWarn, "[capture] IOSurface textures are not available, using the glReadPixels fallback");
            readbackOk = this->createReadbackTarget(error);
        }

        saved.restore(m_hasVAO);

        if (!programsOk) {
            this->destroy();
            error = "Failed to compile the capture shaders";
            return false;
        }
        if (!readbackOk) {
            this->destroy();
            return false;
        }

        m_issued = 0;
        m_harvested = 0;
        m_hasFrame = false;
        m_initialized = true;
        return true;
    }

    bool RenderTexture::probeZeroCopy() {
        CVPixelBufferRef buffer = nullptr;
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, m_pool, &buffer) != kCVReturnSuccess || !buffer) {
            return false;
        }
        CVOpenGLESTextureRef texture = nullptr;
        CVReturn cvErr = CVOpenGLESTextureCacheCreateTextureFromImage(
            kCFAllocatorDefault, m_textureCache, buffer, nullptr, GL_TEXTURE_2D, GL_RGBA, m_width, m_height,
            GL_BGRA_EXT, GL_UNSIGNED_BYTE, 0, &texture);
        bool ok = cvErr == kCVReturnSuccess && texture;
        if (ok) {
            // also make sure it can actually be rendered into
            glBindFramebuffer(GL_FRAMEBUFFER, m_outputFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, CVOpenGLESTextureGetTarget(texture),
                                   CVOpenGLESTextureGetName(texture), 0);
            ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        } else {
            glLog(LogInfo, "[capture] CVOpenGLESTextureCacheCreateTextureFromImage probe failed (" +
                               std::to_string(cvErr) + ")");
        }
        if (texture) CFRelease(texture);
        CVPixelBufferRelease(buffer);
        CVOpenGLESTextureCacheFlush(m_textureCache, 0);
        return ok;
    }

    bool RenderTexture::createReadbackTarget(std::string& error) {
        glGenTextures(1, &m_readbackTex);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_readbackTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, m_width, m_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

        glGenFramebuffers(1, &m_readbackFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, m_readbackFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_readbackTex, 0);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            error = "Readback framebuffer incomplete (" + std::to_string(status) + ")";
            return false;
        }
        return true;
    }

    // Fallback: convert pass into a plain texture (red/blue swapped so a
    // GL_RGBA read gives BGRA bytes), then a synchronous glReadPixels into
    // the pixel buffer's memory.
    bool RenderTexture::readbackInto(CVPixelBufferRef buffer, float fadeThreshold) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_readbackFbo);
        glViewport(0, 0, m_width, m_height);
        static const float fullRect[4] = {-1.f, -1.f, 1.f, 1.f};
        this->drawQuad(m_convert, m_sceneTex, fullRect, 1.f, fadeThreshold, 1.f);

        if (CVPixelBufferLockBaseAddress(buffer, 0) != kCVReturnSuccess) {
            glLog(LogError, "[capture] CVPixelBufferLockBaseAddress failed");
            return false;
        }
        auto* base = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(buffer));
        size_t stride = CVPixelBufferGetBytesPerRow(buffer);
        size_t rowBytes = static_cast<size_t>(m_width) * 4;

        GLint packAlignment = 4;
        glGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        if (stride == rowBytes) {
            glReadPixels(0, 0, m_width, m_height, GL_RGBA, GL_UNSIGNED_BYTE, base);
        } else {
            m_readbackRows.resize(rowBytes * static_cast<size_t>(m_height));
            glReadPixels(0, 0, m_width, m_height, GL_RGBA, GL_UNSIGNED_BYTE, m_readbackRows.data());
            for (int y = 0; y < m_height; ++y) {
                std::memcpy(base + stride * static_cast<size_t>(y), m_readbackRows.data() + rowBytes * y, rowBytes);
            }
        }
        glPixelStorei(GL_PACK_ALIGNMENT, packAlignment);

        CVPixelBufferUnlockBaseAddress(buffer, 0);
        return true;
    }

    void RenderTexture::releaseSlot(Slot& slot) {
        if (slot.fence) {
            glDeleteSyncAPPLE(slot.fence);
            slot.fence = nullptr;
        }
        if (slot.texture) {
            CFRelease(slot.texture);
            slot.texture = nullptr;
        }
        if (slot.buffer) {
            CVPixelBufferRelease(slot.buffer);
            slot.buffer = nullptr;
        }
    }

    void RenderTexture::destroy() {
        for (auto& slot : m_slots) {
            this->releaseSlot(slot);
        }
        m_slots.clear();

        m_convert.destroy();
        m_copy.destroy();
        if (m_quadVao) glDeleteVertexArraysOES(1, &m_quadVao);
        m_quadVao = 0;
        if (m_quadVbo) glDeleteBuffers(1, &m_quadVbo);
        if (m_readbackFbo) glDeleteFramebuffers(1, &m_readbackFbo);
        if (m_readbackTex) glDeleteTextures(1, &m_readbackTex);
        m_readbackFbo = m_readbackTex = 0;
        m_readbackRows.clear();
        m_readbackRows.shrink_to_fit();
        if (m_outputFbo) glDeleteFramebuffers(1, &m_outputFbo);
        if (m_sceneFbo) glDeleteFramebuffers(1, &m_sceneFbo);
        if (m_sceneDepthStencil) glDeleteRenderbuffers(1, &m_sceneDepthStencil);
        if (m_sceneTex) glDeleteTextures(1, &m_sceneTex);
        m_quadVbo = m_outputFbo = m_sceneFbo = m_sceneDepthStencil = m_sceneTex = 0;

        if (m_textureCache) {
            CVOpenGLESTextureCacheFlush(m_textureCache, 0);
            CFRelease(m_textureCache);
            m_textureCache = nullptr;
        }
        if (m_pool) {
            CVPixelBufferPoolRelease(m_pool);
            m_pool = nullptr;
        }

        m_initialized = false;
        m_hasFrame = false;
        m_issued = 0;
        m_harvested = 0;
    }

    void RenderTexture::drawQuad(QuadProgram const& prog, GLuint texture, float const rect[4], float flip, float fade,
                                 float bgra) {
        glUseProgram(prog.program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture);
        if (prog.uTexture != -1) glUniform1i(prog.uTexture, 0);
        if (prog.uRect != -1) glUniform4f(prog.uRect, rect[0], rect[1], rect[2], rect[3]);
        if (prog.uFlip != -1) glUniform1f(prog.uFlip, flip);
        if (prog.uFade != -1) glUniform1f(prog.uFade, fade);
        if (prog.uBgra != -1) glUniform1f(prog.uBgra, bgra);

        if (m_quadVao) {
            glBindVertexArrayOES(m_quadVao);
        } else {
            // no VAO support: there is only one attribute state and the caller's
            // GLStateSnapshot restores it
            glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
            glEnableVertexAttribArray(kAttribPosition);
            glEnableVertexAttribArray(kAttribTexCoord);
            glDisableVertexAttribArray(2);
            glVertexAttribPointer(kAttribPosition, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                                  reinterpret_cast<void*>(0));
            glVertexAttribPointer(kAttribTexCoord, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                                  reinterpret_cast<void*>(2 * sizeof(GLfloat)));
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    bool RenderTexture::issue(float fadeThreshold, std::function<void()> const& drawScene) {
        if (!m_initialized) return false;

        CVPixelBufferRef buffer = nullptr;
        CVReturn cvErr = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, m_pool, &buffer);
        if (cvErr != kCVReturnSuccess || !buffer) {
            glLog(LogError, "[capture] CVPixelBufferPoolCreatePixelBuffer failed (" + std::to_string(cvErr) + ")");
            return false;
        }

        CVOpenGLESTextureRef texture = nullptr;
        if (m_zeroCopy) {
            cvErr = CVOpenGLESTextureCacheCreateTextureFromImage(
                kCFAllocatorDefault, m_textureCache, buffer, nullptr, GL_TEXTURE_2D, GL_RGBA, m_width, m_height,
                GL_BGRA_EXT, GL_UNSIGNED_BYTE, 0, &texture);
            if (cvErr != kCVReturnSuccess || !texture) {
                glLog(LogWarn, "[capture] CVOpenGLESTextureCacheCreateTextureFromImage failed (" +
                                   std::to_string(cvErr) + "), switching to the glReadPixels fallback");
                texture = nullptr;
                m_zeroCopy = false;

                GLStateSnapshot saved;
                saved.capture(m_hasVAO);
                std::string error;
                bool created = this->createReadbackTarget(error);
                saved.restore(m_hasVAO);
                if (!created) {
                    glLog(LogError, "[capture] " + error);
                    CVPixelBufferRelease(buffer);
                    return false;
                }
            }
        }

        // pass 0: the scene, at the output resolution
        GLint outerFbo = 0;
        GLint outerViewport[4];
        GLfloat outerClear[4];
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &outerFbo);
        glGetIntegerv(GL_VIEWPORT, outerViewport);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, outerClear);

        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneFbo);
        glViewport(0, 0, m_width, m_height);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glClearColor(outerClear[0], outerClear[1], outerClear[2], outerClear[3]);

        drawScene();

        // pass 1: flip + fade into the encoder's pixel buffer. Everything we
        // touch from here on is restored from this snapshot afterwards.
        GLStateSnapshot afterScene;
        afterScene.capture(m_hasVAO);

        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        Slot slot;
        slot.buffer = buffer;
        slot.texture = texture;
        bool ok = true;

        if (texture) {
            glBindFramebuffer(GL_FRAMEBUFFER, m_outputFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, CVOpenGLESTextureGetTarget(texture),
                                   CVOpenGLESTextureGetName(texture), 0);

            GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            if (status != GL_FRAMEBUFFER_COMPLETE) {
                glLog(LogError, "[capture] output framebuffer incomplete (" + std::to_string(status) + ")");
                ok = false;
            } else {
                glViewport(0, 0, m_width, m_height);
                static const float fullRect[4] = {-1.f, -1.f, 1.f, 1.f};
                this->drawQuad(m_convert, m_sceneTex, fullRect, 1.f, fadeThreshold, 0.f);
            }

            // don't keep the IOSurface attached to our FBO
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);

            if (ok && m_hasAppleSync) {
                slot.fence = glFenceSyncAPPLE(GL_SYNC_GPU_COMMANDS_COMPLETE_APPLE, 0);
            }
            // kick the GPU now so the frame is usually done by the next harvest
            glFlush();
        } else {
            ok = this->readbackInto(buffer, fadeThreshold);
            slot.ready = ok;
        }

        afterScene.restore(m_hasVAO);
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(outerFbo));
        glViewport(outerViewport[0], outerViewport[1], outerViewport[2], outerViewport[3]);

        if (!ok) {
            this->releaseSlot(slot);
            return false;
        }

        m_slots.push_back(slot);
        m_issued++;
        m_hasFrame = true;
        return true;
    }

    CVPixelBufferRef RenderTexture::tryHarvest(bool block) {
        if (m_slots.empty()) return nullptr;

        Slot& slot = m_slots.front();
        if (!slot.ready) {
            if (slot.fence) {
                GLbitfield flags = block ? GL_SYNC_FLUSH_COMMANDS_BIT_APPLE : 0;
                GLuint64 timeout = block ? 1'000'000'000ull : 0;  // 1s cap, as in Silicate
                GLenum status = glClientWaitSyncAPPLE(slot.fence, flags, timeout);
                if (status != GL_ALREADY_SIGNALED_APPLE && status != GL_CONDITION_SATISFIED_APPLE) {
                    if (status == GL_WAIT_FAILED_APPLE) {
                        glLog(LogWarn, "[capture] glClientWaitSyncAPPLE failed, falling back to glFinish");
                        glFinish();
                    } else {
                        return nullptr;  // still in flight
                    }
                }
            } else {
                // no fence support: make sure the GPU is done with it
                glFinish();
            }
        }

        CVPixelBufferRef buffer = slot.buffer;
        slot.buffer = nullptr;  // ownership moves to the caller
        this->releaseSlot(slot);
        m_slots.pop_front();
        m_harvested++;

        if ((m_harvested & 31) == 0 && m_textureCache) {
            CVOpenGLESTextureCacheFlush(m_textureCache, 0);
        }
        return buffer;
    }

    void RenderTexture::displayPreview(GLint targetFramebuffer, int targetWidth, int targetHeight) {
        if (!m_initialized || !m_hasFrame || targetWidth <= 0 || targetHeight <= 0) return;

        GLStateSnapshot saved;
        saved.capture(m_hasVAO);

        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(targetFramebuffer));
        glViewport(0, 0, targetWidth, targetHeight);
        glDisable(GL_BLEND);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);

        // fit the frame into the screen, keeping its aspect ratio
        float scale = std::min(static_cast<float>(targetWidth) / m_width,
                               static_cast<float>(targetHeight) / m_height);
        float w = m_width * scale;
        float h = m_height * scale;
        float x = (targetWidth - w) * 0.5f;
        float y = (targetHeight - h) * 0.5f;
        float rect[4] = {
            x / targetWidth * 2.f - 1.f,
            y / targetHeight * 2.f - 1.f,
            (x + w) / targetWidth * 2.f - 1.f,
            (y + h) / targetHeight * 2.f - 1.f,
        };
        this->drawQuad(m_copy, m_sceneTex, rect, 0.f, 1.f);

        saved.restore(m_hasVAO);
    }
}
