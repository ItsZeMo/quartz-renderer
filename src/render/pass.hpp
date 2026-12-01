// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// GL helpers shared by the capture pipeline. Port of Silicate's pass.cpp to
// OpenGL ES 2.0 / GLSL ES 1.00. This file has no Geode or cocos dependency so it
// can also be compiled into the simulator test harness.
#pragma once

#include <OpenGLES/ES2/gl.h>
#include <OpenGLES/ES2/glext.h>

#include <functional>
#include <string>

namespace quartz {
    using LogFn = std::function<void(int level, std::string const& message)>;

    enum LogLevel { LogInfo = 0, LogWarn = 1, LogError = 2 };

    void setGLLogger(LogFn fn);
    void glLog(int level, std::string const& message);

    // Attribute slots every quad program is linked with.
    constexpr GLuint kAttribPosition = 0;
    constexpr GLuint kAttribTexCoord = 1;

    GLuint compileShader(GLenum type, char const* source);
    // Links a program with a_position bound to kAttribPosition and a_texCoord
    // to kAttribTexCoord. Returns 0 on failure (and logs why).
    GLuint linkQuadProgram(char const* vertexSource, char const* fragmentSource);

    // A full-screen quad pass program (see shaders in pass.cpp).
    struct QuadProgram {
        GLuint program = 0;
        GLint uTexture = -1;
        GLint uFade = -1;
        GLint uRect = -1;
        GLint uFlip = -1;
        GLint uBgra = -1;

        bool create(char const* vertexSource, char const* fragmentSource);
        void destroy();
    };

    // Vertex shader: maps the unit quad to u_rect (NDC x0, y0, x1, y1) and
    // optionally flips the texture vertically (u_flip = 1.0).
    extern char const* const kQuadVertexShader;
    // Fragment shader of the convert pass: Silicate's fade curve
    // (rgb * pow(fade, 1 / 1.6)) with an opaque alpha.
    extern char const* const kConvertFragmentShader;
    // Fragment shader of the preview pass: plain copy.
    extern char const* const kCopyFragmentShader;
}
