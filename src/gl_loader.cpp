#include "gl_loader.h"
#include <string>

PFN_glGenVertexArrays glGenVertexArrays = nullptr;
PFN_glBindVertexArray glBindVertexArray = nullptr;
PFN_glDeleteVertexArrays glDeleteVertexArrays = nullptr;
PFN_glGenBuffers glGenBuffers = nullptr;
PFN_glBindBuffer glBindBuffer = nullptr;
PFN_glBufferData glBufferData = nullptr;
PFN_glBufferSubData glBufferSubData = nullptr;
PFN_glDeleteBuffers glDeleteBuffers = nullptr;
PFN_glEnableVertexAttribArray glEnableVertexAttribArray = nullptr;
PFN_glVertexAttribPointer glVertexAttribPointer = nullptr;
PFN_glVertexAttribDivisor glVertexAttribDivisor = nullptr;
PFN_glCreateShader glCreateShader = nullptr;
PFN_glShaderSource glShaderSource = nullptr;
PFN_glCompileShader glCompileShader = nullptr;
PFN_glGetShaderiv glGetShaderiv = nullptr;
PFN_glGetShaderInfoLog glGetShaderInfoLog = nullptr;
PFN_glCreateProgram glCreateProgram = nullptr;
PFN_glAttachShader glAttachShader = nullptr;
PFN_glLinkProgram glLinkProgram = nullptr;
PFN_glGetProgramiv glGetProgramiv = nullptr;
PFN_glGetProgramInfoLog glGetProgramInfoLog = nullptr;
PFN_glGetUniformLocation glGetUniformLocation = nullptr;
PFN_glUniform1i glUniform1i = nullptr;
PFN_glUniform1f glUniform1f = nullptr;
PFN_glUniform2f glUniform2f = nullptr;
PFN_glUniform3f glUniform3f = nullptr;
PFN_glUniform4f glUniform4f = nullptr;
PFN_glUniformMatrix4fv glUniformMatrix4fv = nullptr;
PFN_glDrawArraysInstanced glDrawArraysInstanced = nullptr;
PFN_glUseProgram glUseProgram = nullptr;
PFN_glDeleteProgram glDeleteProgram = nullptr;
PFN_glGenFramebuffers glGenFramebuffers = nullptr;
PFN_glBindFramebuffer glBindFramebuffer = nullptr;
PFN_glDeleteFramebuffers glDeleteFramebuffers = nullptr;
PFN_glGenRenderbuffers glGenRenderbuffers = nullptr;
PFN_glBindRenderbuffer glBindRenderbuffer = nullptr;
PFN_glDeleteRenderbuffers glDeleteRenderbuffers = nullptr;
PFN_glRenderbufferStorage glRenderbufferStorage = nullptr;
PFN_glFramebufferRenderbuffer glFramebufferRenderbuffer = nullptr;
PFN_glCheckFramebufferStatus glCheckFramebufferStatus = nullptr;

static PROC getProc(const char* name) {
    PROC p = wglGetProcAddress(name);
    if (!p || p == (PROC)1 || p == (PROC)2 || p == (PROC)3 || p == (PROC)-1) {
        static HMODULE gl = LoadLibraryA("opengl32.dll");
        p = gl ? GetProcAddress(gl, name) : nullptr;
    }
    return p;
}

bool loadGLFunctions(std::string& err) {
    bool ok = true;
    struct Entry { const char* name; void** dst; };
    Entry table[] = {
        {"glGenVertexArrays", (void**)&glGenVertexArrays},
        {"glBindVertexArray", (void**)&glBindVertexArray},
        {"glDeleteVertexArrays", (void**)&glDeleteVertexArrays},
        {"glGenBuffers", (void**)&glGenBuffers},
        {"glBindBuffer", (void**)&glBindBuffer},
        {"glBufferData", (void**)&glBufferData},
        {"glBufferSubData", (void**)&glBufferSubData},
        {"glDeleteBuffers", (void**)&glDeleteBuffers},
        {"glEnableVertexAttribArray", (void**)&glEnableVertexAttribArray},
        {"glVertexAttribPointer", (void**)&glVertexAttribPointer},
        {"glVertexAttribDivisor", (void**)&glVertexAttribDivisor},
        {"glCreateShader", (void**)&glCreateShader},
        {"glShaderSource", (void**)&glShaderSource},
        {"glCompileShader", (void**)&glCompileShader},
        {"glGetShaderiv", (void**)&glGetShaderiv},
        {"glGetShaderInfoLog", (void**)&glGetShaderInfoLog},
        {"glCreateProgram", (void**)&glCreateProgram},
        {"glAttachShader", (void**)&glAttachShader},
        {"glLinkProgram", (void**)&glLinkProgram},
        {"glGetProgramiv", (void**)&glGetProgramiv},
        {"glGetProgramInfoLog", (void**)&glGetProgramInfoLog},
        {"glGetUniformLocation", (void**)&glGetUniformLocation},
        {"glUniform1i", (void**)&glUniform1i},
        {"glUniform1f", (void**)&glUniform1f},
        {"glUniform2f", (void**)&glUniform2f},
        {"glUniform3f", (void**)&glUniform3f},
        {"glUniform4f", (void**)&glUniform4f},
        {"glUniformMatrix4fv", (void**)&glUniformMatrix4fv},
        {"glDrawArraysInstanced", (void**)&glDrawArraysInstanced},
        {"glUseProgram", (void**)&glUseProgram},
        {"glDeleteProgram", (void**)&glDeleteProgram},
        {"glGenFramebuffers", (void**)&glGenFramebuffers},
        {"glBindFramebuffer", (void**)&glBindFramebuffer},
        {"glDeleteFramebuffers", (void**)&glDeleteFramebuffers},
        {"glGenRenderbuffers", (void**)&glGenRenderbuffers},
        {"glBindRenderbuffer", (void**)&glBindRenderbuffer},
        {"glDeleteRenderbuffers", (void**)&glDeleteRenderbuffers},
        {"glRenderbufferStorage", (void**)&glRenderbufferStorage},
        {"glFramebufferRenderbuffer", (void**)&glFramebufferRenderbuffer},
        {"glCheckFramebufferStatus", (void**)&glCheckFramebufferStatus},
    };
    for (auto& e : table) {
        *e.dst = (void*)getProc(e.name);
        if (!*e.dst) { err = std::string("Missing OpenGL function: ") + e.name; ok = false; }
    }
    return ok;
}
