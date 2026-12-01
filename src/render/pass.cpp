// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "pass.hpp"

#include <vector>

namespace quartz {
    static LogFn g_logger;

    void setGLLogger(LogFn fn) { g_logger = std::move(fn); }

    void glLog(int level, std::string const& message) {
        if (g_logger) g_logger(level, message);
    }

    char const* const kQuadVertexShader = R"(
attribute vec2 a_position;
attribute vec2 a_texCoord;
uniform vec4 u_rect;
uniform float u_flip;
varying highp vec2 v_texCoord;

void main() {
    vec2 pos = mix(u_rect.xy, u_rect.zw, a_position);
    gl_Position = vec4(pos, 0.0, 1.0);
    v_texCoord = vec2(a_texCoord.x, mix(a_texCoord.y, 1.0 - a_texCoord.y, u_flip));
}
)";

    // Same curve as Silicate's colorspace shaders: the fade threshold is
    // gamma-corrected with gamma 1.6 before it multiplies the colour.
    // u_bgra = 1.0 swaps red and blue so that a GL_RGBA glReadPixels yields
    // the BGRA byte order of the encoder's pixel buffers (readback fallback).
    char const* const kConvertFragmentShader = R"(
precision highp float;
varying highp vec2 v_texCoord;
uniform sampler2D u_texture;
uniform float u_fade;
uniform float u_bgra;

void main() {
    float corrected = pow(max(u_fade, 0.0), 1.0 / 1.6);
    vec3 rgb = texture2D(u_texture, v_texCoord).rgb * corrected;
    gl_FragColor = vec4(mix(rgb, rgb.bgr, u_bgra), 1.0);
}
)";

    char const* const kCopyFragmentShader = R"(
precision mediump float;
varying highp vec2 v_texCoord;
uniform sampler2D u_texture;

void main() {
    gl_FragColor = vec4(texture2D(u_texture, v_texCoord).rgb, 1.0);
}
)";

    GLuint compileShader(GLenum type, char const* source) {
        GLuint shader = glCreateShader(type);
        if (!shader) {
            glLog(LogError, "glCreateShader failed");
            return 0;
        }
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);

        GLint success = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success) {
            GLint length = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
            std::vector<char> info(static_cast<size_t>(length > 1 ? length : 1), '\0');
            glGetShaderInfoLog(shader, static_cast<GLsizei>(info.size()), nullptr, info.data());
            glLog(LogError, std::string("failed to compile shader: ") + info.data());
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    GLuint linkQuadProgram(char const* vertexSource, char const* fragmentSource) {
        GLuint vs = compileShader(GL_VERTEX_SHADER, vertexSource);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragmentSource);
        if (!vs || !fs) {
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            return 0;
        }

        GLuint program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glBindAttribLocation(program, kAttribPosition, "a_position");
        glBindAttribLocation(program, kAttribTexCoord, "a_texCoord");
        glLinkProgram(program);

        // shaders are owned by the program once linked
        glDetachShader(program, vs);
        glDetachShader(program, fs);
        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint linked = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE) {
            GLint length = 0;
            glGetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
            std::vector<char> info(static_cast<size_t>(length > 1 ? length : 1), '\0');
            glGetProgramInfoLog(program, static_cast<GLsizei>(info.size()), nullptr, info.data());
            glLog(LogError, std::string("failed to link shader program: ") + info.data());
            glDeleteProgram(program);
            return 0;
        }
        return program;
    }

    bool QuadProgram::create(char const* vertexSource, char const* fragmentSource) {
        program = linkQuadProgram(vertexSource, fragmentSource);
        if (!program) return false;
        uTexture = glGetUniformLocation(program, "u_texture");
        uFade = glGetUniformLocation(program, "u_fade");
        uRect = glGetUniformLocation(program, "u_rect");
        uFlip = glGetUniformLocation(program, "u_flip");
        uBgra = glGetUniformLocation(program, "u_bgra");
        return true;
    }

    void QuadProgram::destroy() {
        if (program) glDeleteProgram(program);
        program = 0;
        uTexture = uFade = uRect = uFlip = uBgra = -1;
    }
}
