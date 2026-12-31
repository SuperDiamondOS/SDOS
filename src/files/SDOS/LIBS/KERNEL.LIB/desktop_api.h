#ifndef SDOS_DESKTOP_API_H
#define SDOS_DESKTOP_API_H
#include "user_api.h"
#include "monitor_api.h"
#define DESK_REGIONS 1U
#define DESK_WINDOW 2U
#define DESK_REVISION 3U
#define DESK_CHANGED 4U
#define DESK_THEME 5U
#define DESK_VOLUME 6U
#define DESK_TRAY_REVISION 7U
#define DESK_DETACH_CONSOLE 8U
#define DESK_GLASS 9U
#define DESK_WINDOW_LIST 10U
#define DESK_WINDOW_FOCUS 11U
#define DESK_POINTER_LOCK 23U
#define DESK_POINTER_READ 24U
#define DESK_SURFACE32 25U
#define DESK_PRESENT32 26U
#define DESK_SURFACE_SIZE 27U
#define DESK_COUNTERS 28U /* u32[10], for tests: [2] pictures shown by windows, [3] screen updates */
#define DESK_LABEL 29U /* the caller's window gets a name and an icon (a DeskLabel; task is not used) */
#define DESK_LABEL_READ 30U /* those of the window of DeskLabel.task; -1: it has none */
#define DESK_FOCUSED 31U /* 1 while the caller's window has the focus, else 0; takes no data */
#define DESK_SMOOTH 32U /* the anti-aliasing setting: returns 0 or 1 without data; the desktop sets it with an int */
/* 32 to 34 are also the clipboard's (clipboard_api.h), 35 is DESK_SOUND (sound_capture.h). */
#define DESK_HOTKEY 36U /* how often Ctrl+Shift+R was pressed so far (start or end a screen recording); no data */
#define TRAY_PUT 16U
#define TRAY_REMOVE 17U
#define TRAY_LIST 18U
#define TRAY_EVENT 19U
#define TRAY_SEND 20U
#define TRAY_POPUP 21U
#define TRAY_PIXELS 22U
#define DESK_REGION_MAX 20
#define DESK_TRAY_MAX 32
#define TRAY_OPEN 1U
#define TRAY_CLICK 2U
#define TRAY_CLOSE 3U
#define TRAY_POPUP_W 288
#define TRAY_POPUP_H 192
struct DeskRect {int x,y,w,h;};
struct DeskRegions {u32 count;struct DeskRect rects[DESK_REGION_MAX];};
struct DeskWindow {int task,pid,x,y,w,h;};
/* What the taskbar shows for a window instead of its program's file name. The
   icon has pixels 0xAARRGGBB. DESK_TRAY_REVISION changes with every label too;
   a label lasts as long as the window. */
#define DESK_ICON_SIDE 32
struct DeskLabel {int task;u32 has_icon;char name[56];u32 icon[DESK_ICON_SIDE*DESK_ICON_SIDE];};
/* WINDOW reads an app window by full task id. WINDOW_LIST takes a task-id
   cursor in DeskWindow.task (start at 0), returning the next visible app at or
   after it; resume at returned task+1. Both return 0 on success, -1 if absent.
   WINDOW_FOCUS takes an int task id; apart from the desktop's own programs only
   for windows of programs that the caller may end. These typed operations are not limited by
   desktop_start's legacy 0x1000-wide encoded selector ranges. */
/* POINTER_LOCK takes an int: 1 hides the pointer and stops it while the caller's
   window has the focus, 0 ends that. Only the focused window can lock it.
   POINTER_READ gives the movement since the last call, not limited by the edges
   of the screen, and the buttons, with those pressed only between two calls;
   it returns -1 while the pointer is not locked for the caller. */
struct DeskPointer {int dx,dy;u8 buttons;};
/* True colours. SURFACE32 gives the caller's window a second surface with the size
   of the first one (window_surface). Pixels 0xffRRGGBB in it are shown exactly;
   where the top byte is not 255, as everywhere at first, the 256-colour surface is
   seen. The program draws into it directly and then calls PRESENT32 with the part
   (a DeskRect) that changed. Both return -1 without a window and on
   screens with only 256 colours; the surface lasts as long as the window. SURFACE_SIZE takes a DeskRect: w and h become the size of the
   window's surface, which must not exist yet and must fit on the desktop. With
   w=0 it returns the size of the desktop instead. */
struct DeskSurface32 {u32* pixels;int width,height;};
/* A copied style, never a function pointer into an unloadable application. */
/* DESK_CHROME_TEXT: light title bars. White/black title text pixels take
   text (focused) or inactive_text, everything else in the title band,
   including the app's red close box, takes the title color.
   DESK_CHROME_FRAME: a 1-pixel border on all four sides (border when
   focused, inactive_border otherwise) instead of only left and right. */
#define DESK_CHROME_TEXT  0x0002U
#define DESK_CHROME_FRAME 0x0004U
/* DESK_CHROME_HOVER: while the pointer is over a window's close box (the
   app's red 124 pixels in the title band), that box is shown red with a
   white cross; otherwise DESK_CHROME_TEXT folds it into the bar. */
#define DESK_CHROME_HOVER 0x0008U
struct DeskChrome {u32 enabled;u8 top,bottom,border,inactive,text,inactive_text,inactive_border,reserved;};
/* enabled bit 0 selects a theme; bits 8..15 give opacity (zero = opaque).
   Glass shell pixels use index 255 only inside these registered rectangles.
   The kernel copies the unpainted background; no client pointer is retained. */
struct DeskGlass {u32 count;struct DeskChrome style;struct DeskRect rects[MONITOR_MAX];const u8* background;int stride;};
/* Stable key identifies the user's placement preference across app restarts.
   Kernel copies icon/tooltip data; process exit removes all owned entries. */
struct TrayItem {u32 id;int pid;char key[48],label[64];u8 pixels[16*16];u32 flags;};
struct TrayEvent {u32 id,type;int x,y;};
struct TrayPopup {u32 id;int width,height;u8* pixels;};
/* DESK_VOLUME: -1 reads, 0..100 sets the software PCM master gain.
   TRAY_PUT id=0 registers; LIST takes a zero-based index in id.
   EVENT returns 1 for an event, 0 if empty; only the owner can read it.
   POPUP copies owner pixels; PIXELS copies them out to the shell only. */
#endif
