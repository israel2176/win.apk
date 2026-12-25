// gl_images.cpp -- see gl_images.h.

#include "gl/gl_images.h"

#include <mutex>
#include <unordered_set>

#include "gl/gl_turn.h"

namespace winapk::host {

namespace {

// The names of the textures ever made from an image, in any context. A name used again for a texture of its own, or
// another context's texture of the same name, is copied into with a blit as well, to the same pixels.
std::mutex g_lock;
std::unordered_set<GLuint> g_textures;

bool from_image(GLuint texture) {
    std::lock_guard<std::mutex> hold(g_lock);
    return g_textures.count(texture) != 0;
}

GLuint bound_texture() {
    GLint name = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &name);
    return static_cast<GLuint>(name);
}

// The copy as a blit into a framebuffer of the texture's own; false, with nothing changed, for a texture that cannot
// be drawn into (ANGLE copies into such a one through memory, not through its storage).
bool blit_into(GLuint texture, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height) {
    GLint draw = 0;
    GLuint fbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool ok = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (ok) {
        const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);  // a blit's, not a copy's
        if (scissor) glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(x, y, x + width, y + height, xoffset, yoffset, xoffset + width, yoffset + height,
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (scissor) glEnable(GL_SCISSOR_TEST);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw));
    glDeleteFramebuffers(1, &fbo);
    return ok;
}

}  // namespace

void gl_image_target_texture(GlImageTargetTextureFn fn, GLenum target, GLeglImageOES image) {
    GlTurn turn(true);
    fn(target, image);
    if (target != GL_TEXTURE_2D) return;
    const GLuint texture = bound_texture();
    std::lock_guard<std::mutex> hold(g_lock);
    if (texture) g_textures.insert(texture);
}

void gl_copy_tex_sub_image_2d(GlCopyTexSubImage2DFn fn, GLenum target, GLint level, GLint xoffset, GLint yoffset,
                              GLint x, GLint y, GLsizei width, GLsizei height) {
    GlTurn turn(true);
    // An image has one level. A size below zero is an error, ANGLE's to report.
    if (target == GL_TEXTURE_2D && level == 0 && width >= 0 && height >= 0) {
        const GLuint texture = bound_texture();
        if (from_image(texture) && blit_into(texture, xoffset, yoffset, x, y, width, height)) return;
    }
    fn(target, level, xoffset, yoffset, x, y, width, height);
}

}  // namespace winapk::host
