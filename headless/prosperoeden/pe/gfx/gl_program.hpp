// ProsperoEden - GLSL program compilation.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "pe/core/log.hpp"

// Keep each caller's GL dispatch. The launcher links the SDK entry points
// directly. Eden loads its functions with glad after creating the game context.
#ifdef GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#else
#include <glad/glad.h>
#endif

namespace pe::gfx
{

// Local linkage keeps glad and direct SDK calls separate even with LTO.
static GLuint build_program(const char *label, const char *vertex_source, const char *fragment_source,
                            const char *version = "#version 460 core\n")
{
    const GLuint program = glCreateProgram();
    if (!program)
        return 0;
    const auto attach = [&](GLenum stage, const char *source)
    {
        const char *sources[] = {version, source};
        const GLuint shader = glCreateShader(stage);
        if (!shader)
            return false;
        glShaderSource(shader, 2, sources, nullptr);
        glCompileShader(shader);
        GLint ok = GL_FALSE;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok)
            glAttachShader(program, shader);
        else
        {
            char info[512]{};
            glGetShaderInfoLog(shader, sizeof(info), nullptr, info);
            sys::log("shader %s (%s) failed: %s", label,
                     stage == GL_VERTEX_SHADER ? "vertex" : "fragment", info);
        }
        glDeleteShader(shader);
        return ok != GL_FALSE;
    };
    if (attach(GL_VERTEX_SHADER, vertex_source) && attach(GL_FRAGMENT_SHADER, fragment_source))
    {
        glLinkProgram(program);
        GLint ok = GL_FALSE;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (ok)
            return program;
        char info[512]{};
        glGetProgramInfoLog(program, sizeof(info), nullptr, info);
        sys::log("program %s link failed: %s", label, info);
    }
    glDeleteProgram(program);
    return 0;
}

} // namespace pe::gfx
