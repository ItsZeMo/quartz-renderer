// Quartz Renderer - simulator test harness.
// SPDX-License-Identifier: GPL-3.0-only
//
// Drives the real capture (texture.mm, pass.cpp) and encoder (encoder.mm)
// code on the iOS simulator, in an OpenGL ES 2 context like GD's, with a
// synthetic scene and synthetic audio, the same way Renderer does in game:
//   tryBeginFrame (harvest + ring check) -> issue(fade, scene) -> preview
// It also checks that the capture code restores every piece of GL state it
// touches (cocos2d keeps a GL state cache, so drift would break the game).
//
// Usage: harness <output.mp4> <codec: h264|hevc> <audio: on|off|stall> <frames>
#import <Foundation/Foundation.h>
#import <OpenGLES/EAGL.h>
#import <OpenGLES/ES2/gl.h>
#import <OpenGLES/ES2/glext.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../src/render/encoder.hpp"
#include "../src/render/pass.hpp"
#include "../src/render/texture.hpp"

using namespace quartz;

static int W = 1280;
static int H = 720;
static int FPS = 60;
static constexpr int RATE = 48000;
static constexpr int SCREEN_W = 1170;
static constexpr int SCREEN_H = 540;

static int g_failures = 0;
#define CHECK(cond, ...)                         \
    do {                                         \
        if (!(cond)) {                           \
            std::printf("CHECK FAILED: " __VA_ARGS__); \
            std::printf("\n");                   \
            g_failures++;                        \
        }                                        \
    } while (0)

static void fillRect(int x, int y, int w, int h, float r, float g, float b) {
    glScissor(x, y, w, h);
    glClearColor(r, g, b, 1.f);
    glClear(GL_COLOR_BUFFER_BIT);
}

// The "game": GL convention, y = 0 is the BOTTOM of the scene.
static void drawScene(int frame, int frames) {
    // well-behaved like cocos: leave the clear colour as it was
    GLfloat saved[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE, saved);
    glEnable(GL_SCISSOR_TEST);
    fillRect(0, 0, W, H, 0.10f, 0.15f, 0.40f);                   // background
    fillRect(0, H - 80, 120, 80, 1.f, 0.f, 0.f);                  // top-left red marker
    fillRect(W - 120, 0, 120, 80, 0.f, 1.f, 0.f);                 // bottom-right green marker
    int barX = static_cast<int>(static_cast<double>(frame) / frames * (W - 20));
    fillRect(barX, 100, 20, H - 200, 1.f, 1.f, 0.f);              // moving yellow bar
    if (frame % FPS == 0 && frame > 0) fillRect(200, 200, W - 400, H - 400, 1.f, 1.f, 1.f);  // flash each second
    glDisable(GL_SCISSOR_TEST);
    glClearColor(saved[0], saved[1], saved[2], saved[3]);
}

struct CocosLikeState {
    GLuint program = 0, texture = 0, vbo = 0, vao = 0;
};

// Sets up GL state the way cocos2d leaves it between draws, so we can check
// the capture code puts it back.
static CocosLikeState makeCocosState() {
    CocosLikeState s;
    s.program = linkQuadProgram(kQuadVertexShader, kCopyFragmentShader);
    glGenTextures(1, &s.texture);
    glBindTexture(GL_TEXTURE_2D, s.texture);
    unsigned char px[4] = {1, 2, 3, 4};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glGenBuffers(1, &s.vbo);
    glGenVertexArraysOES(1, &s.vao);
    return s;
}

static void applyCocosState(CocosLikeState const& s) {
    // ccGLEnableVertexAttribs caches the enables of VAO 0; after sprite draws
    // they are pos/color/tex = 1/1/1. A CCTextureAtlas VAO is then left bound.
    glBindVertexArrayOES(0);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glBindVertexArrayOES(s.vao);
    glUseProgram(s.program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s.texture);
    glBindBuffer(GL_ARRAY_BUFFER, 0);  // cocos draws with client-side arrays
    glEnableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0.25f, 0.5f, 0.75f, 1.f);
}

static void verifyCocosState(CocosLikeState const& s, GLint expectedFbo, char const* where) {
    GLint v = 0;
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING_OES, &v);
    CHECK(v == (GLint)s.vao, "%s: VAO %d != %u", where, v, s.vao);
    glGetIntegerv(GL_CURRENT_PROGRAM, &v);
    CHECK(v == (GLint)s.program, "%s: program %d != %u", where, v, s.program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &v);
    CHECK(v == GL_TEXTURE0, "%s: active texture %d", where, v);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &v);
    CHECK(v == (GLint)s.texture, "%s: texture %d != %u", where, v, s.texture);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &v);
    CHECK(v == 0, "%s: array buffer %d", where, v);
    GLint e0 = 0, e1 = 0, e2 = 0;
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e0);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e1);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e2);
    CHECK(e0 == 1 && e1 == 0 && e2 == 1, "%s: attribs %d%d%d", where, e0, e1, e2);
    // VAO 0 must still match cocos' cache, even though another VAO is bound
    glBindVertexArrayOES(0);
    glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e0);
    glGetVertexAttribiv(1, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e1);
    glGetVertexAttribiv(2, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &e2);
    glBindVertexArrayOES(s.vao);
    CHECK(e0 == 1 && e1 == 1 && e2 == 1, "%s: VAO 0 attribs %d%d%d (cocos cache desync)", where, e0, e1, e2);
    CHECK(glIsEnabled(GL_BLEND), "%s: blend disabled", where);
    glGetIntegerv(GL_BLEND_SRC_RGB, &v);
    CHECK(v == GL_ONE, "%s: blend src %d", where, v);
    glGetIntegerv(GL_BLEND_DST_RGB, &v);
    CHECK(v == GL_ONE_MINUS_SRC_ALPHA, "%s: blend dst %d", where, v);
    CHECK(!glIsEnabled(GL_SCISSOR_TEST), "%s: scissor enabled", where);
    GLfloat c[4];
    glGetFloatv(GL_COLOR_CLEAR_VALUE, c);
    CHECK(std::fabs(c[0] - 0.25f) < 1e-3 && std::fabs(c[2] - 0.75f) < 1e-3, "%s: clear color changed", where);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &v);
    CHECK(v == expectedFbo, "%s: framebuffer %d != %d", where, v, expectedFbo);
    GLenum err = glGetError();
    CHECK(err == GL_NO_ERROR, "%s: glGetError 0x%x", where, err);
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc < 5) {
            std::printf("usage: harness <out> <h264|hevc> <on|off|stall> <frames>\n");
            return 2;
        }
        setvbuf(stdout, nullptr, _IONBF, 0);
        std::string out = argv[1];
        bool hevc = std::strcmp(argv[2], "hevc") == 0;
        std::string audioMode = argv[3];
        int frames = std::atoi(argv[4]);
        if (argc >= 8) {
            W = std::atoi(argv[5]);
            H = std::atoi(argv[6]);
            FPS = std::atoi(argv[7]);
        }

        setGLLogger([](int level, std::string const& m) { std::printf("[gl %d] %s\n", level, m.c_str()); });

        EAGLContext* ctx = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
        if (!ctx || ![EAGLContext setCurrentContext:ctx]) {
            std::printf("no ES2 context\n");
            return 1;
        }

        // stand-in for the EAGLView default framebuffer
        GLuint screenFbo = 0, screenRb = 0;
        glGenFramebuffers(1, &screenFbo);
        glGenRenderbuffers(1, &screenRb);
        glBindRenderbuffer(GL_RENDERBUFFER, screenRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, SCREEN_W, SCREEN_H);
        glBindFramebuffer(GL_FRAMEBUFFER, screenFbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, screenRb);

        EncoderConfig cfg;
        cfg.path = out;
        cfg.width = W;
        cfg.height = H;
        cfg.fps = FPS;
        cfg.bitrateMbps = 12.0;
        cfg.codec = hevc ? VideoCodec::HEVC : VideoCodec::H264;
        cfg.container = Container::MP4;
        cfg.audioSampleRate = audioMode == "off" ? 0 : RATE;
        cfg.audioInputChannels = 2;
        cfg.audioBitrate = 320'000;
        cfg.maxFrameDelay = std::max(1, RenderTexture::ringSizeFor(W, H) - 2);

        std::string error;
        auto encoder = VideoEncoder::create(
            cfg, [](int level, std::string const& m) { std::printf("[enc %d] %s\n", level, m.c_str()); }, error);
        if (!encoder) {
            std::printf("encoder create failed: %s\n", error.c_str());
            return 1;
        }

        RenderTexture texture;
        if (!texture.init(W, H, encoder->pixelBufferPool(), error)) {
            std::printf("texture init failed: %s\n", error.c_str());
            return 1;
        }

        CocosLikeState cocos = makeCocosState();
        applyCocosState(cocos);
        glBindFramebuffer(GL_FRAMEBUFFER, screenFbo);

        std::deque<int64_t> ptsQueue;
        auto harvest = [&](bool block) {
            while (!ptsQueue.empty()) {
                CVPixelBufferRef pb = texture.tryHarvest(block);
                if (!pb) break;
                encoder->pushVideo(pb, ptsQueue.front());
                ptsQueue.pop_front();
                if (!block) continue;
            }
        };

        auto start = std::chrono::steady_clock::now();
        int stalledFrames = 0;
        int64_t updateIndex = 0;
        std::vector<float> audio;
        int64_t audioPos = 0;
        while (updateIndex < frames) {
            // Renderer::tryBeginFrame
            harvest(false);
            if (texture.issuedCount() - encoder->videoFramesWritten() >= texture.ringSize()) {
                texture.displayPreview(screenFbo, SCREEN_W, SCREEN_H);
                stalledFrames++;
                if (stalledFrames % 5000 == 0) {
                    std::printf("stalled: frame %lld issued %lld written %lld inflight %d failed %d '%s'\n",
                                (long long)updateIndex, (long long)texture.issuedCount(),
                                (long long)encoder->videoFramesWritten(), texture.inFlight(),
                                encoder->hasFailed() ? 1 : 0, encoder->errorMessage().c_str());
                }
                if (stalledFrames > 100000) {
                    std::printf("ABORT: stalled\n");
                    return 3;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                continue;
            }

            int frame = static_cast<int>(updateIndex);
            ++updateIndex;
            if (frame % 30 == 0) {
                std::printf("frame %d issued %lld written %lld zeroCopy %d\n", frame, (long long)texture.issuedCount(),
                            (long long)encoder->videoFramesWritten(), texture.isZeroCopy() ? 1 : 0);
            }
            double t = static_cast<double>(updateIndex) / FPS;
            float fade = static_cast<float>(std::clamp(t / 0.5, 0.0, 1.0));

            // audio up to the end of this frame, like Renderer::update
            bool withAudio = audioMode == "on" || audioMode == "cancel" || audioMode == "noframes" ||
                             audioMode == "ahead";
            if (withAudio) {
                int64_t target = updateIndex * RATE / FPS;
                int64_t n = target - audioPos;
                audio.resize(static_cast<size_t>(n) * 2);
                for (int64_t i = 0; i < n; ++i) {
                    int64_t s = audioPos + i;
                    double v = 0.1 * std::sin(2 * M_PI * 440.0 * s / RATE);
                    // a loud click at the start of every second (same as the flash frames)
                    if (s % RATE < RATE / 500 && s >= RATE) v = 0.9;
                    audio[i * 2] = audio[i * 2 + 1] = static_cast<float>(v * fade);
                }
                encoder->pushAudio(audio.data(), static_cast<size_t>(n), audioPos);
                audioPos = target;
            }

            // "noframes": every capture fails (Renderer stops after 30 of them);
            // "ahead": the last third of the frames has audio but no picture
            bool capture = audioMode != "noframes" && !(audioMode == "ahead" && frame >= frames * 2 / 3);
            if (!capture) continue;

            ptsQueue.push_back(updateIndex - 1);
            bool ok = texture.issue(fade, [&] { drawScene(frame, frames); });
            CHECK(ok, "issue failed at frame %d", frame);
            if (!ok) ptsQueue.pop_back();
            verifyCocosState(cocos, (GLint)screenFbo, "after issue");

            texture.displayPreview(screenFbo, SCREEN_W, SCREEN_H);
            verifyCocosState(cocos, (GLint)screenFbo, "after preview");
        }

        if (audioMode == "cancel") {
            // Renderer::abortStart: cancel mid-render, destroy, file must be gone
            auto t0 = std::chrono::steady_clock::now();
            encoder->cancel();
            encoder.reset();
            texture.destroy();
            double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            bool exists = [[NSFileManager defaultManager] fileExistsAtPath:[NSString stringWithUTF8String:out.c_str()]];
            CHECK(!exists, "cancelled render left a file behind");
            CHECK(secs < 5.0, "cancel took %.2fs", secs);
            std::printf("RESULT cancel ok=%d time=%.2fs failures=%d\n", g_failures == 0, secs, g_failures);
            return g_failures == 0 ? 0 : 1;
        }

        // Renderer::signalStop -> flushPending -> finish
        while (texture.inFlight() > 0 && !ptsQueue.empty()) harvest(true);
        std::mutex m;
        std::condition_variable cv;
        bool done = false, okDone = false;
        std::string doneError;
        encoder->finish([&](bool ok, std::string const& e) {
            std::lock_guard lock(m);
            done = true;
            okDone = ok;
            doneError = e;
            cv.notify_all();
        });
        {
            std::unique_lock lock(m);
            bool finished = cv.wait_for(lock, std::chrono::seconds(60), [&] { return done; });
            CHECK(finished, "encoder did not finish within 60 s (deadlock?)");
        }
        double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        if (audioMode == "noframes") {
            CHECK(!okDone && doneError == "No frames were recorded", "expected 'No frames were recorded', got ok=%d '%s'",
                  okDone ? 1 : 0, doneError.c_str());
            CHECK(seconds < 30.0, "noframes took %.2fs", seconds);
            texture.destroy();
            encoder.reset();
            std::printf("RESULT noframes ok=%d time=%.2fs failures=%d error='%s'\n", g_failures == 0, seconds,
                        g_failures, doneError.c_str());
            return g_failures == 0 ? 0 : 1;
        }

        int expectedFrames = audioMode == "ahead" ? frames * 2 / 3 : frames;
        CHECK(okDone, "encoder reported failure: %s", doneError.c_str());
        CHECK(encoder->videoFramesWritten() == expectedFrames, "frames written %lld != %d",
              (long long)encoder->videoFramesWritten(), expectedFrames);

        // preview pixel check: the preview is letterboxed and not flipped
        glBindFramebuffer(GL_FRAMEBUFFER, screenFbo);
        unsigned char px[4] = {0};
        // letterboxed into 1170x540, centred
        float scale = std::min(float(SCREEN_W) / W, float(SCREEN_H) / H);
        int boxX = int((SCREEN_W - W * scale) / 2), boxY = int((SCREEN_H - H * scale) / 2);
        glReadPixels(boxX + 10, SCREEN_H - boxY - 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        CHECK(px[0] > 200 && px[1] < 60 && px[2] < 60, "preview top-left is not red: %d %d %d", px[0], px[1], px[2]);
        if (boxX > 4) {
            glReadPixels(boxX / 2, SCREEN_H / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            CHECK(px[0] < 10 && px[1] < 10 && px[2] < 10, "letterbox bar is not black: %d %d %d", px[0], px[1], px[2]);
        }

        texture.destroy();
        encoder.reset();

        std::printf("RESULT ok=%d frames=%d stalled=%d time=%.2fs failures=%d error='%s'\n", okDone ? 1 : 0, frames,
                    stalledFrames, seconds, g_failures, doneError.c_str());
        return g_failures == 0 && okDone ? 0 : 1;
    }
}
