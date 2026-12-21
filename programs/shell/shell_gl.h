#ifndef SHELL_GL_H
#define SHELL_GL_H

int shgl_init(void);
int shgl_active(void);
void shgl_invalidate(void);
void shgl_suspend(void);
void shgl_resume(void);
void shgl_scroll_add(int lines);
void shgl_scroll_reset(void);
void shgl_tick(void);
void shgl_redraw_now(void);
void shgl_mouse_event(int x, int y);

#endif
