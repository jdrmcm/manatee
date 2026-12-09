// GL entry points, loaded at runtime from the current context. The code only
// uses calls that exist in both GLES 3.0 and desktop GL 3.3 core (plus
// glTexStorage2D, which is GL 4.2 or ARB_texture_storage on desktop).
#pragma once

#define GL_GLES_PROTOTYPES 0
#include <GLES3/gl3.h>

#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#endif

#define MT_GL_FUNCS(X)                                                     \
  X(PFNGLACTIVETEXTUREPROC, glActiveTexture)                               \
  X(PFNGLATTACHSHADERPROC, glAttachShader)                                 \
  X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation)                     \
  X(PFNGLBINDBUFFERPROC, glBindBuffer)                                     \
  X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer)                           \
  X(PFNGLBINDTEXTUREPROC, glBindTexture)                                   \
  X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray)                           \
  X(PFNGLBLENDCOLORPROC, glBlendColor)                                     \
  X(PFNGLBLENDFUNCPROC, glBlendFunc)                                       \
  X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate)                       \
  X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer)                           \
  X(PFNGLBUFFERDATAPROC, glBufferData)                                     \
  X(PFNGLBUFFERSUBDATAPROC, glBufferSubData)                               \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus)             \
  X(PFNGLCLEARPROC, glClear)                                               \
  X(PFNGLCLEARCOLORPROC, glClearColor)                                     \
  X(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync)                             \
  X(PFNGLCOLORMASKPROC, glColorMask)                                       \
  X(PFNGLCOMPILESHADERPROC, glCompileShader)                               \
  X(PFNGLCREATEPROGRAMPROC, glCreateProgram)                               \
  X(PFNGLCREATESHADERPROC, glCreateShader)                                 \
  X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers)                               \
  X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)                     \
  X(PFNGLDELETEPROGRAMPROC, glDeleteProgram)                               \
  X(PFNGLDELETESHADERPROC, glDeleteShader)                                 \
  X(PFNGLDELETESYNCPROC, glDeleteSync)                                     \
  X(PFNGLDELETETEXTURESPROC, glDeleteTextures)                             \
  X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays)                     \
  X(PFNGLDEPTHMASKPROC, glDepthMask)                                       \
  X(PFNGLDISABLEPROC, glDisable)                                           \
  X(PFNGLDRAWARRAYSPROC, glDrawArrays)                                     \
  X(PFNGLDRAWELEMENTSPROC, glDrawElements)                                 \
  X(PFNGLENABLEPROC, glEnable)                                             \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray)           \
  X(PFNGLFENCESYNCPROC, glFenceSync)                                       \
  X(PFNGLFINISHPROC, glFinish)                                             \
  X(PFNGLFLUSHPROC, glFlush)                                               \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D)                 \
  X(PFNGLGENBUFFERSPROC, glGenBuffers)                                     \
  X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers)                           \
  X(PFNGLGENTEXTURESPROC, glGenTextures)                                   \
  X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays)                           \
  X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap)                             \
  X(PFNGLGETERRORPROC, glGetError)                                         \
  X(PFNGLGETINTEGERVPROC, glGetIntegerv)                                   \
  X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog)                       \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv)                                 \
  X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog)                         \
  X(PFNGLGETSHADERIVPROC, glGetShaderiv)                                   \
  X(PFNGLGETSTRINGPROC, glGetString)                                       \
  X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation)                     \
  X(PFNGLINVALIDATEFRAMEBUFFERPROC, glInvalidateFramebuffer)               \
  X(PFNGLLINKPROGRAMPROC, glLinkProgram)                                   \
  X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange)                             \
  X(PFNGLPIXELSTOREIPROC, glPixelStorei)                                   \
  X(PFNGLREADPIXELSPROC, glReadPixels)                                     \
  X(PFNGLSCISSORPROC, glScissor)                                           \
  X(PFNGLSHADERSOURCEPROC, glShaderSource)                                 \
  X(PFNGLTEXIMAGE2DPROC, glTexImage2D)                                     \
  X(PFNGLTEXPARAMETERIPROC, glTexParameteri)                               \
  X(PFNGLTEXSTORAGE2DPROC, glTexStorage2D)                                 \
  X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D)                               \
  X(PFNGLUNIFORM1FPROC, glUniform1f)                                       \
  X(PFNGLUNIFORM1IPROC, glUniform1i)                                       \
  X(PFNGLUNIFORM2FPROC, glUniform2f)                                       \
  X(PFNGLUNIFORM3FPROC, glUniform3f)                                       \
  X(PFNGLUNIFORM4FPROC, glUniform4f)                                       \
  X(PFNGLUNIFORMMATRIX3FVPROC, glUniformMatrix3fv)                         \
  X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv)                         \
  X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer)                                   \
  X(PFNGLUSEPROGRAMPROC, glUseProgram)                                     \
  X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer)                   \
  X(PFNGLVIEWPORTPROC, glViewport)

#define MT_GL_DECLARE(type, name) extern type mt_##name;
MT_GL_FUNCS(MT_GL_DECLARE)
#undef MT_GL_DECLARE

// Call sites use the plain names.
#define glActiveTexture mt_glActiveTexture
#define glAttachShader mt_glAttachShader
#define glBindAttribLocation mt_glBindAttribLocation
#define glBindBuffer mt_glBindBuffer
#define glBindFramebuffer mt_glBindFramebuffer
#define glBindTexture mt_glBindTexture
#define glBindVertexArray mt_glBindVertexArray
#define glBlendColor mt_glBlendColor
#define glBlendFunc mt_glBlendFunc
#define glBlendFuncSeparate mt_glBlendFuncSeparate
#define glBlitFramebuffer mt_glBlitFramebuffer
#define glBufferData mt_glBufferData
#define glBufferSubData mt_glBufferSubData
#define glCheckFramebufferStatus mt_glCheckFramebufferStatus
#define glClear mt_glClear
#define glClearColor mt_glClearColor
#define glClientWaitSync mt_glClientWaitSync
#define glColorMask mt_glColorMask
#define glCompileShader mt_glCompileShader
#define glCreateProgram mt_glCreateProgram
#define glCreateShader mt_glCreateShader
#define glDeleteBuffers mt_glDeleteBuffers
#define glDeleteFramebuffers mt_glDeleteFramebuffers
#define glDeleteProgram mt_glDeleteProgram
#define glDeleteShader mt_glDeleteShader
#define glDeleteSync mt_glDeleteSync
#define glDeleteTextures mt_glDeleteTextures
#define glDeleteVertexArrays mt_glDeleteVertexArrays
#define glDepthMask mt_glDepthMask
#define glDisable mt_glDisable
#define glDrawArrays mt_glDrawArrays
#define glDrawElements mt_glDrawElements
#define glEnable mt_glEnable
#define glEnableVertexAttribArray mt_glEnableVertexAttribArray
#define glFenceSync mt_glFenceSync
#define glFinish mt_glFinish
#define glFlush mt_glFlush
#define glFramebufferTexture2D mt_glFramebufferTexture2D
#define glGenBuffers mt_glGenBuffers
#define glGenFramebuffers mt_glGenFramebuffers
#define glGenTextures mt_glGenTextures
#define glGenVertexArrays mt_glGenVertexArrays
#define glGenerateMipmap mt_glGenerateMipmap
#define glGetError mt_glGetError
#define glGetIntegerv mt_glGetIntegerv
#define glGetProgramInfoLog mt_glGetProgramInfoLog
#define glGetProgramiv mt_glGetProgramiv
#define glGetShaderInfoLog mt_glGetShaderInfoLog
#define glGetShaderiv mt_glGetShaderiv
#define glGetString mt_glGetString
#define glGetUniformLocation mt_glGetUniformLocation
#define glInvalidateFramebuffer mt_glInvalidateFramebuffer
#define glLinkProgram mt_glLinkProgram
#define glMapBufferRange mt_glMapBufferRange
#define glPixelStorei mt_glPixelStorei
#define glReadPixels mt_glReadPixels
#define glScissor mt_glScissor
#define glShaderSource mt_glShaderSource
#define glTexImage2D mt_glTexImage2D
#define glTexParameteri mt_glTexParameteri
#define glTexStorage2D mt_glTexStorage2D
#define glTexSubImage2D mt_glTexSubImage2D
#define glUniform1f mt_glUniform1f
#define glUniform1i mt_glUniform1i
#define glUniform2f mt_glUniform2f
#define glUniform3f mt_glUniform3f
#define glUniform4f mt_glUniform4f
#define glUniformMatrix3fv mt_glUniformMatrix3fv
#define glUniformMatrix4fv mt_glUniformMatrix4fv
#define glUnmapBuffer mt_glUnmapBuffer
#define glUseProgram mt_glUseProgram
#define glVertexAttribPointer mt_glVertexAttribPointer
#define glViewport mt_glViewport

namespace mt::gl {

using GetProcAddress = void* (*)(const char* name);

// Loads all entry points. Returns false and logs the first missing one.
bool load(GetProcAddress getProc);

bool isGLES();  // valid after load()
// Desktop GL needs GL_FRAMEBUFFER_SRGB enabled to encode on write; GLES
// always encodes for sRGB targets. Call after binding an sRGB target.
void enableSrgbWrite(bool on);
void checkError(const char* where);

}  // namespace mt::gl
