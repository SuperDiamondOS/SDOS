/* The remaining forms of the functions that take single numbers: other number types and
   pointers. No game here needs them, but LWJGL 3 loads a version of OpenGL only if every
   one of its functions is there. Each calls the form with floats, so lists record it too. */
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>

#define NUM(x) ((float)(x))
#define V1(n, s, T) void n##s##v(const T* v) { n##f(NUM(v[0])); }
#define V2(n, s, T) void n##s##v(const T* v) { n##f(NUM(v[0]), NUM(v[1])); }
#define V3(n, s, T) void n##s##v(const T* v) { n##f(NUM(v[0]), NUM(v[1]), NUM(v[2])); }
#define V4(n, s, T) void n##s##v(const T* v) { n##f(NUM(v[0]), NUM(v[1]), NUM(v[2]), NUM(v[3])); }
#define VECTORS(k, n) V##k(n, f, GLfloat) V##k(n, d, GLdouble) V##k(n, i, GLint) V##k(n, s, GLshort)
#define S1(n, s, T) void n##s(T a) { n##f(NUM(a)); }
#define S2(n, s, T) void n##s(T a, T b) { n##f(NUM(a), NUM(b)); }
#define S3(n, s, T) void n##s(T a, T b, T c) { n##f(NUM(a), NUM(b), NUM(c)); }
#define S4(n, s, T) void n##s(T a, T b, T c, T d) { n##f(NUM(a), NUM(b), NUM(c), NUM(d)); }
VECTORS(2, glVertex2) VECTORS(3, glVertex3) VECTORS(4, glVertex4)
S2(glVertex2, s, GLshort) S3(glVertex3, s, GLshort) S4(glVertex4, s, GLshort)
VECTORS(1, glTexCoord1) VECTORS(2, glTexCoord2) VECTORS(3, glTexCoord3) VECTORS(4, glTexCoord4)
S1(glTexCoord1, s, GLshort) S2(glTexCoord2, s, GLshort) S3(glTexCoord3, s, GLshort) S4(glTexCoord4, s, GLshort)
S1(glTexCoord1, i, GLint) S2(glTexCoord2, i, GLint) S3(glTexCoord3, i, GLint) S4(glTexCoord4, i, GLint)
VECTORS(2, glRasterPos2) VECTORS(3, glRasterPos3) VECTORS(4, glRasterPos4) VECTORS(2, glWindowPos2) VECTORS(3, glWindowPos3)

#define M(k, s, T, ...) void glMultiTexCoord##k##s##v(GLenum unit, const T* v) { glMultiTexCoord##k##f(unit, __VA_ARGS__); } void glMultiTexCoord##k##s##vARB(GLenum unit, const T* v) { glMultiTexCoord##k##f(unit, __VA_ARGS__); }
#define UNITS(s, T) M(1, s, T, NUM(v[0])) M(2, s, T, NUM(v[0]), NUM(v[1])) M(3, s, T, NUM(v[0]), NUM(v[1]), NUM(v[2])) M(4, s, T, NUM(v[0]), NUM(v[1]), NUM(v[2]), NUM(v[3]))
UNITS(f, GLfloat) UNITS(d, GLdouble) UNITS(i, GLint) UNITS(s, GLshort)

/* Whole numbers stand for 0 to 1, or -1 to 1 with a sign. */
#define c_b(x)  ((float)((2. * (x) + 1.) / 255.))
#define c_s(x)  ((float)((2. * (x) + 1.) / 65535.))
#define c_i(x)  ((float)((2. * (x) + 1.) / 4294967295.))
#define c_ub(x) ((float)((x) / 255.))
#define c_us(x) ((float)((x) / 65535.))
#define c_ui(x) ((float)((x) / 4294967295.))
#define c_f(x)  (x)
#define c_d(x)  ((float)(x))
#define C3V(n, s, T) void n##s##v(const T* v) { n##f(c_##s(v[0]), c_##s(v[1]), c_##s(v[2])); }
#define C4V(n, s, T) void n##s##v(const T* v) { n##f(c_##s(v[0]), c_##s(v[1]), c_##s(v[2]), c_##s(v[3])); }
#define C3(n, s, T) void n##s(T r, T g, T b) { n##f(c_##s(r), c_##s(g), c_##s(b)); }
#define C4(n, s, T) void n##s(T r, T g, T b, T a) { n##f(c_##s(r), c_##s(g), c_##s(b), c_##s(a)); }
#define SIGNED_AND_REAL(C, n) C(n, b, GLbyte) C(n, s, GLshort) C(n, i, GLint) C(n, f, GLfloat) C(n, d, GLdouble)
#define UNSIGNED(C, n) C(n, ub, GLubyte) C(n, us, GLushort) C(n, ui, GLuint)
#define WHOLE(C, n) C(n, s, GLshort) C(n, i, GLint) C(n, us, GLushort) C(n, ui, GLuint)
SIGNED_AND_REAL(C3V, glColor3) UNSIGNED(C3V, glColor3) WHOLE(C3, glColor3)
SIGNED_AND_REAL(C4V, glColor4) UNSIGNED(C4V, glColor4) WHOLE(C4, glColor4)
SIGNED_AND_REAL(C3V, glSecondaryColor3) UNSIGNED(C3V, glSecondaryColor3) WHOLE(C3, glSecondaryColor3)
SIGNED_AND_REAL(C3V, glNormal3) C3(glNormal3, s, GLshort)

void glFogCoordfv(const GLfloat* v) { glFogCoordf(v[0]); }
void glFogCoorddv(const GLdouble* v) { glFogCoordd(v[0]); }
void glEdgeFlagv(const GLboolean* v) { glEdgeFlag(v[0]); }
void glEvalCoord1fv(const GLfloat* v) { glEvalCoord1f(v[0]); }
void glEvalCoord1dv(const GLdouble* v) { glEvalCoord1d(v[0]); }
void glEvalCoord2fv(const GLfloat* v) { glEvalCoord2f(v[0], v[1]); }
void glEvalCoord2dv(const GLdouble* v) { glEvalCoord2d(v[0], v[1]); }
#define RECT(s, T) void glRect##s##v(const T* a, const T* b) { glRectf(NUM(a[0]), NUM(a[1]), NUM(b[0]), NUM(b[1])); }
RECT(f, GLfloat) RECT(d, GLdouble) RECT(i, GLint) RECT(s, GLshort)
S4(glRect, s, GLshort)

/* Colors by number of a palette: windows always have real colors, so these change nothing. */
#define INDEX(s, T) void glIndex##s(T c) { (void)c; } void glIndex##s##v(const T* c) { (void)c; }
INDEX(d, GLdouble) INDEX(f, GLfloat) INDEX(i, GLint) INDEX(s, GLshort) INDEX(ub, GLubyte)
void glIndexMask(GLuint m) { (void)m; }
void glIndexPointer(GLenum t, GLsizei s, const GLvoid* p) { (void)t; (void)s; (void)p; }
void glClearIndex(GLfloat c) { (void)c; }
