// Minimal OpenGL 3.3 function loader (uses wglGetProcAddress from opengl32.lib).
#pragma once
#include <windows.h>
#include <GL/gl.h>
#include <cstddef>
#include <string>

typedef char GLchar;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_STREAM_DRAW 0x88E0
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_DEPTH_TEST 0x0B71
#define GL_DEPTH_BUFFER_BIT 0x0100
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_MULTISAMPLE 0x809D
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DEPTH_WRITEMASK 0x0B72
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_RGB8 0x8051
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#endif

typedef void (APIENTRY *PFN_glGenVertexArrays)(GLsizei, GLuint*);
typedef void (APIENTRY *PFN_glBindVertexArray)(GLuint);
typedef void (APIENTRY *PFN_glDeleteVertexArrays)(GLsizei, const GLuint*);
typedef void (APIENTRY *PFN_glGenBuffers)(GLsizei, GLuint*);
typedef void (APIENTRY *PFN_glBindBuffer)(GLenum, GLuint);
typedef void (APIENTRY *PFN_glBufferData)(GLenum, GLsizeiptr, const void*, GLenum);
typedef void (APIENTRY *PFN_glBufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*);
typedef void (APIENTRY *PFN_glDeleteBuffers)(GLsizei, const GLuint*);
typedef void (APIENTRY *PFN_glEnableVertexAttribArray)(GLuint);
typedef void (APIENTRY *PFN_glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
typedef void (APIENTRY *PFN_glVertexAttribDivisor)(GLuint, GLuint);
typedef GLuint (APIENTRY *PFN_glCreateShader)(GLenum);
typedef void (APIENTRY *PFN_glShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
typedef void (APIENTRY *PFN_glCompileShader)(GLuint);
typedef void (APIENTRY *PFN_glGetShaderiv)(GLuint, GLenum, GLint*);
typedef void (APIENTRY *PFN_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef GLuint (APIENTRY *PFN_glCreateProgram)(void);
typedef void (APIENTRY *PFN_glAttachShader)(GLuint, GLuint);
typedef void (APIENTRY *PFN_glLinkProgram)(GLuint);
typedef void (APIENTRY *PFN_glGetProgramiv)(GLuint, GLenum, GLint*);
typedef void (APIENTRY *PFN_glGetProgramInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef GLint (APIENTRY *PFN_glGetUniformLocation)(GLuint, const GLchar*);
typedef void (APIENTRY *PFN_glUniform1i)(GLint, GLint);
typedef void (APIENTRY *PFN_glUniform1f)(GLint, GLfloat);
typedef void (APIENTRY *PFN_glUniform2f)(GLint, GLfloat, GLfloat);
typedef void (APIENTRY *PFN_glUniform3f)(GLint, GLfloat, GLfloat, GLfloat);
typedef void (APIENTRY *PFN_glUniform4f)(GLint, GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (APIENTRY *PFN_glUniformMatrix4fv)(GLint, GLsizei, GLboolean, const GLfloat*);
typedef void (APIENTRY *PFN_glDrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei);
typedef void (APIENTRY *PFN_glUseProgram)(GLuint);
typedef void (APIENTRY *PFN_glDeleteProgram)(GLuint);
typedef void (APIENTRY *PFN_glGenFramebuffers)(GLsizei, GLuint*);
typedef void (APIENTRY *PFN_glBindFramebuffer)(GLenum, GLuint);
typedef void (APIENTRY *PFN_glDeleteFramebuffers)(GLsizei, const GLuint*);
typedef void (APIENTRY *PFN_glGenRenderbuffers)(GLsizei, GLuint*);
typedef void (APIENTRY *PFN_glBindRenderbuffer)(GLenum, GLuint);
typedef void (APIENTRY *PFN_glDeleteRenderbuffers)(GLsizei, const GLuint*);
typedef void (APIENTRY *PFN_glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (APIENTRY *PFN_glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum (APIENTRY *PFN_glCheckFramebufferStatus)(GLenum);

extern PFN_glGenVertexArrays glGenVertexArrays;
extern PFN_glBindVertexArray glBindVertexArray;
extern PFN_glDeleteVertexArrays glDeleteVertexArrays;
extern PFN_glGenBuffers glGenBuffers;
extern PFN_glBindBuffer glBindBuffer;
extern PFN_glBufferData glBufferData;
extern PFN_glBufferSubData glBufferSubData;
extern PFN_glDeleteBuffers glDeleteBuffers;
extern PFN_glEnableVertexAttribArray glEnableVertexAttribArray;
extern PFN_glVertexAttribPointer glVertexAttribPointer;
extern PFN_glVertexAttribDivisor glVertexAttribDivisor;
extern PFN_glCreateShader glCreateShader;
extern PFN_glShaderSource glShaderSource;
extern PFN_glCompileShader glCompileShader;
extern PFN_glGetShaderiv glGetShaderiv;
extern PFN_glGetShaderInfoLog glGetShaderInfoLog;
extern PFN_glCreateProgram glCreateProgram;
extern PFN_glAttachShader glAttachShader;
extern PFN_glLinkProgram glLinkProgram;
extern PFN_glGetProgramiv glGetProgramiv;
extern PFN_glGetProgramInfoLog glGetProgramInfoLog;
extern PFN_glGetUniformLocation glGetUniformLocation;
extern PFN_glUniform1i glUniform1i;
extern PFN_glUniform1f glUniform1f;
extern PFN_glUniform2f glUniform2f;
extern PFN_glUniform3f glUniform3f;
extern PFN_glUniform4f glUniform4f;
extern PFN_glUniformMatrix4fv glUniformMatrix4fv;
extern PFN_glDrawArraysInstanced glDrawArraysInstanced;
extern PFN_glUseProgram glUseProgram;
extern PFN_glDeleteProgram glDeleteProgram;
extern PFN_glGenFramebuffers glGenFramebuffers;
extern PFN_glBindFramebuffer glBindFramebuffer;
extern PFN_glDeleteFramebuffers glDeleteFramebuffers;
extern PFN_glGenRenderbuffers glGenRenderbuffers;
extern PFN_glBindRenderbuffer glBindRenderbuffer;
extern PFN_glDeleteRenderbuffers glDeleteRenderbuffers;
extern PFN_glRenderbufferStorage glRenderbufferStorage;
extern PFN_glFramebufferRenderbuffer glFramebufferRenderbuffer;
extern PFN_glCheckFramebufferStatus glCheckFramebufferStatus;

// Loads all function pointers. Returns false and sets err on failure.
bool loadGLFunctions(std::string& err);
