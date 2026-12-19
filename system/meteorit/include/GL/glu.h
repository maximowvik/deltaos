#ifndef DELTA_GLU_H
#define DELTA_GLU_H

#include "GL/gl.h"

#ifdef __cplusplus
extern "C" {
#endif

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar);
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top);
void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ,
               GLdouble centerX, GLdouble centerY, GLdouble centerZ,
               GLdouble upX, GLdouble upY, GLdouble upZ);
void gluSphere(GLdouble radius, GLint slices, GLint stacks);
void gluCylinder(GLdouble base, GLdouble top, GLdouble height,
                 GLint slices, GLint stacks);
void gluDisk(GLdouble inner, GLdouble outer, GLint slices, GLint loops);
int gluProject(GLdouble objX, GLdouble objY, GLdouble objZ,
               const GLdouble *model, const GLdouble *proj,
               const GLint *view, GLdouble *winX, GLdouble *winY,
               GLdouble *winZ);
int gluUnProject(GLdouble winX, GLdouble winY, GLdouble winZ,
                 const GLdouble *model, const GLdouble *proj,
                 const GLint *view, GLdouble *objX, GLdouble *objY,
                 GLdouble *objZ);
const GLubyte *gluErrorString(GLenum error);
int gluBuild2DMipmaps(GLenum target, GLint internalFormat,
                      GLsizei width, GLsizei height,
                      GLenum format, GLenum type, const void *data);

#ifdef __cplusplus
}
#endif

#endif /* DELTA_GLU_H */
