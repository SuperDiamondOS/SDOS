/* The window of a Java game, its keyboard and mouse (sdos.c). LWJGL 2 uses it through
   SdosDisplay, LWJGL 3 through its glfw.c. One window, one thread. */
#ifndef SDWIN_H
#define SDWIN_H
int sdwin_open(int w, int h, const char* title); /* 0: no window */
void sdwin_close(void);
int sdwin_surface(int w, int h); /* the picture OpenGL draws in; 0: no memory */
void sdwin_swap(void);
void sdwin_title(const char* title);
int sdwin_close_requested(void); /* once for each click on the close button */
void sdwin_screen(int* w, int* h);
/* The size to offer for the whole screen: half of a large screen's. A window of just this size is
   shown twice as wide and high; the picture then has a quarter of the pixels to draw. */
void sdwin_full(int* w, int* h);
void sdwin_place(int* x, int* y); /* of the picture on the screen */
/* x and y in the window counted from its bottom left, movement since the last call, buttons, inside */
void sdwin_mouse(int out[6]);
void sdwin_grab(int on);
/* The next key event (type, USB key number, text, repeat); 0: none. */
int sdwin_key(int out[4]);
#endif
