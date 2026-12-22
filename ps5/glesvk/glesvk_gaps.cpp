// GL ES 3.x functions the UT3 host calls that glesvk does not implement yet. First pass: they link and do the least
// harm so the title can start and show how far the game gets. Each one marked TODO is real work in glesvk proper.
#include <GLES3/gl32.h>
#include <cstdio>

namespace {
GLuint g_next_query = 1;
void todo(const char *what) {
    static int count = 0;
    if (count++ < 40) std::fprintf(stderr, "[glesvk-gap] %s not implemented\n", what);
}
}  // namespace

extern "C" {
// Occlusion queries: everything reports visible (TODO: VK_QUERY_TYPE_OCCLUSION pool).
void glGenQueries(GLsizei n, GLuint *ids) { for (GLsizei i = 0; i < n; i++) ids[i] = g_next_query++; }
void glDeleteQueries(GLsizei, const GLuint *) {}
void glBeginQuery(GLenum, GLuint) {}
void glEndQuery(GLenum) {}
void glGetQueryiv(GLenum, GLenum pname, GLint *params) { *params = pname == 0x8864 /*GL_QUERY_COUNTER_BITS*/ ? 32 : 0; }
void glGetQueryObjectuiv(GLuint, GLenum pname, GLuint *params) { *params = pname == GL_QUERY_RESULT_AVAILABLE ? 1 : 1000; }

// Harmless state calls.
void glProgramParameteri(GLuint, GLenum, GLint) {}
void glSamplerParameterfv(GLuint, GLenum, const GLfloat *) {}   // border colour (TODO)
void glColorMaski(GLuint index, GLboolean r, GLboolean g, GLboolean b, GLboolean a) {   // TODO: per-attachment masks
    if (index == 0) glColorMask(r, g, b, a);
}

// State the layer has no equivalent for yet (TODO: stencil state + pipeline fields, blend equation/colour). They exist so
// the game's calls do not jump through a null pointer.
void glStencilMask(GLuint) {}
void glStencilFuncSeparate(GLenum, GLenum, GLint, GLuint) {}
void glStencilOpSeparate(GLenum, GLenum, GLenum, GLenum) {}
void glClearStencil(GLint) {}
void glBlendEquationSeparate(GLenum, GLenum) {}
void glBlendColor(GLfloat, GLfloat, GLfloat, GLfloat) {}
void glFlush(void) {}
void glGetBooleanv(GLenum, GLboolean *v) { *v = GL_FALSE; }
GLboolean glIsEnabled(GLenum) { return GL_FALSE; }
void glGetUniformfv(GLuint, GLint, GLfloat *p) { *p = 0.f; }
void glGetUniformiv(GLuint, GLint, GLint *p) { *p = 0; }

// Not drawn yet (TODO: instancing, base vertex, 3D and layered textures).
void glFramebufferTextureLayer(GLenum, GLenum, GLuint, GLint, GLint) { todo("glFramebufferTextureLayer"); }
void glTexStorage3D(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei) { todo("glTexStorage3D"); }
void glTexSubImage3D(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *) { todo("glTexSubImage3D"); }
}
