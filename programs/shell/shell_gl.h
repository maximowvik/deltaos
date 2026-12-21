#ifndef SHELL_GL_H
#define SHELL_GL_H

int shgl_init(void);
int shgl_active(void);
int shgl_is_suspended(void);
int shgl_set_resolution(unsigned width, unsigned height, unsigned bpp);
int shgl_can_resume_after_external(void);
void shgl_invalidate(void);
void shgl_suspend(void);
void shgl_resume(void);
void shgl_scroll_add(int lines);
void shgl_scroll_reset(void);
void shgl_tick(void);
void shgl_redraw_now(void);
void shgl_mouse_event(int x, int y);

#endif
