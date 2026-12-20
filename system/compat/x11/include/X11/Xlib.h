#ifndef DELTA_COMPAT_X11_XLIB_H
#define DELTA_COMPAT_X11_XLIB_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct delta_x_display Display;
typedef unsigned long Window;
typedef unsigned long GC;
typedef unsigned long Atom;
typedef unsigned long Colormap;
typedef unsigned long XID;
typedef int Bool;
typedef int Status;
#define True 1
#define False 0
#define None 0L

#define KeyPress 2
#define KeyRelease 3
#define ButtonPress 4
#define ButtonRelease 5
#define MotionNotify 6
#define Expose 12
#define ConfigureNotify 22
#define ClientMessage 33

#define KeyPressMask (1L << 0)
#define KeyReleaseMask (1L << 1)
#define ButtonPressMask (1L << 2)
#define ButtonReleaseMask (1L << 3)
#define PointerMotionMask (1L << 6)
#define ExposureMask (1L << 15)
#define StructureNotifyMask (1L << 17)
#define KeymapStateMask (1L << 11)

#define XA_WM_NAME 39
#define XA_STRING 31

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Atom message_type;
    int format;
    union { char b[20]; short s[10]; long l[5]; } data;
} XClientMessageEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    unsigned long time;
    int x, y;
    int x_root, y_root;
    unsigned int state;
    unsigned int keycode;
    Bool same_screen;
} XKeyEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    unsigned long time;
    int x, y;
    int x_root, y_root;
    unsigned int state;
    unsigned int button;
    Bool same_screen;
} XButtonEvent;

typedef XButtonEvent XMotionEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    int x, y;
    int width, height;
    int count;
} XExposeEvent;

typedef union _XEvent {
    int type;
    XKeyEvent xkey;
    XButtonEvent xbutton;
    XMotionEvent xmotion;
    XExposeEvent xexpose;
    XClientMessageEvent xclient;
    long pad[24];
} XEvent;

typedef struct {
    unsigned long pixel;
    unsigned short red, green, blue;
    char flags;
    char pad;
} XColor;

Display *XOpenDisplay(const char *name);
int XCloseDisplay(Display *d);
int XDefaultScreen(Display *d);
int XDisplayWidth(Display *d, int screen);
int XDisplayHeight(Display *d, int screen);
unsigned long XBlackPixel(Display *d, int screen);
unsigned long XWhitePixel(Display *d, int screen);
Window XCreateSimpleWindow(Display *d, Window parent, int x, int y,
                           unsigned int width, unsigned int height,
                           unsigned int border_width, unsigned long border,
                           unsigned long background);
int XDestroyWindow(Display *d, Window w);
int XMapWindow(Display *d, Window w);
int XUnmapWindow(Display *d, Window w);
int XSelectInput(Display *d, Window w, long event_mask);
int XFlush(Display *d);
int XSync(Display *d, Bool discard);
GC XCreateGC(Display *d, Window w, unsigned long mask, void *values);
int XFreeGC(Display *d, GC gc);
int XSetForeground(Display *d, GC gc, unsigned long pixel);
int XFillRectangle(Display *d, Window w, GC gc, int x, int y,
                   unsigned int width, unsigned int height);
int XDrawRectangle(Display *d, Window w, GC gc, int x, int y,
                   unsigned int width, unsigned int height);
int XDrawLine(Display *d, Window w, GC gc, int x1, int y1, int x2, int y2);
int XDrawString(Display *d, Window w, GC gc, int x, int y,
                const char *text, int length);
int XDrawImageString(Display *d, Window w, GC gc, int x, int y,
                     const char *text, int length);
int XStoreName(Display *d, Window w, const char *name);
Atom XInternAtom(Display *d, const char *name, Bool only_if_exists);
int XSetWMProtocols(Display *d, Window w, Atom *protocols, int count);
Status XAllocColor(Display *d, Colormap cmap, XColor *color);
int XDefaultDepth(Display *d, int screen);
void XFree(void *data);
int XPending(Display *d);
int XNextEvent(Display *d, XEvent *event);
int XCheckTypedEvent(Display *d, int type, XEvent *event);
int XPeekEvent(Display *d, XEvent *event);

#ifdef __cplusplus
}
#endif
#endif
