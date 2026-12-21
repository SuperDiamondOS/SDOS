#ifndef SDOS_THEME_API_H
#define SDOS_THEME_API_H
#include "desktop_api.h"
#define DESK_THEME_ABI 2U
#define THEME_DESKTOP 1U
#define THEME_WM 2U
/* style (desktop themes): THEME_STYLE_FLAT draws a flat taskbar like common
   desktop systems: plain start button, the focused app highlighted with an
   accent underline, hover highlights. */
#define THEME_STYLE_FLAT 1U
/* THEME_STYLE_MODERN (with FLAT): a Windows 10 style shell that scales with
   the display: taller taskbar with the SDOS logo start button, a search box,
   icon buttons with accent underlines, two-line clock, a start menu with an
   app list and tiles, larger desktop icons and text on high-resolution
   screens, and a generated light-beam wallpaper when none is set. */
#define THEME_STYLE_MODERN 2U
struct DesktopTheme {u32 abi,size,kind;char name[32];u8 background,panel,panel_light,text,accent,button,border;struct DeskChrome chrome;u32 style;};
struct ThemeCanvas {u8* pixels;int width,height,stride;};
typedef int (*theme_info_fn)(struct DesktopTheme*,usize);
typedef void (*theme_panel_fn)(struct ThemeCanvas*,int,int,int,int);
static inline struct DesktopTheme theme_default(void){return (struct DesktopTheme){DESK_THEME_ABI,sizeof(struct DesktopTheme),THEME_DESKTOP,"Built-in",17,236,245,231,24,238,245,{0,24,24,245,238}};}
#endif
