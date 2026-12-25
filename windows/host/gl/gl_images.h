// gl_images.h -- textures made from an EGLImage (glEGLImageTargetTexture2DOES), and the one call ANGLE's
// Direct3D 11 renderer cannot do to them.
//
// Renderer11::copyImage2D (Renderer11.cpp) takes the storage of every 2D texture for a TextureStorage11_2D. The
// storage of a texture made from an EGLImage is another class, TextureStorage11_EGLImage, so glCopyTexSubImage2D into
// one reads fields that are not there: an access violation in d3d11.dll, on whichever thread calls it (dEQP-EGL's
// sharing.gles2.multithread.*.images.*copytexsubimage2d*, 16 cases). The copy is made with glBlitFramebuffer
// instead, whose way to the texture's storage is the right one.
//
// The forwarders of the two calls (gl_stubs.inc) come here with ANGLE's functions.

#pragma once

#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

namespace winapk::host {

using GlImageTargetTextureFn = void(GL_APIENTRY*)(GLenum, GLeglImageOES);
using GlCopyTexSubImage2DFn = void(GL_APIENTRY*)(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei);

// glEGLImageTargetTexture2DOES through `fn`, in the display's turn: remembers the texture.
void gl_image_target_texture(GlImageTargetTextureFn fn, GLenum target, GLeglImageOES image);

// glCopyTexSubImage2D through `fn`, in the display's turn; into a remembered texture, with a blit.
void gl_copy_tex_sub_image_2d(GlCopyTexSubImage2DFn fn, GLenum target, GLint level, GLint xoffset, GLint yoffset,
                              GLint x, GLint y, GLsizei width, GLsizei height);

}  // namespace winapk::host
