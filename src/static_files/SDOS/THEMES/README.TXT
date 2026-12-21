SDOS desktop and window themes
==============================
Open Settings, then Desktop settings.

Taskbar + clock: choose the display, its bar edge and local/all app filtering.
Choose every display or one primary display. Mirrored outputs share one desktop.
Choose app icons, names or both; 12/24-hour time, seconds and DD/MM/YYYY.

Tray icons: select an item, move it Up/Down, or move it into the overflow popup.
You can also drag tray icons onto one another to reorder them. The overflow
arrow opens a tray palette. Network, Sound and Battery use the same tray API.

Themes + wallpaper: cycle installed WM and DESKTOP .LIB files independently.
An empty theme selection uses the original built-in style. AERO.LIB is a
palette-based glass-inspired style, not GPU blur or alpha compositing.
NORMAL.LIB (choose it for both WM and DESKTOP) looks like common desktop
systems: white title bars with black text and a thin blue border, a flat
dark taskbar with the focused app underlined, and a dark start menu.
MODERN.LIB (the default for both WM and DESKTOP) is a Windows 10 style shell
that scales with the screen: 1x below 1300 pixels of height, 2x up to 2000,
3x above. It has a translucent dark taskbar with the SDOS start button, a
search box (type in the open start menu to filter apps, Enter launches the
first match), two-line clock, a start menu with an app list and tiles, white
title bars with an accent border, and a close box that turns red under the
pointer. Without a wallpaper it draws a blue light-beam background.
"Desktop text: smooth" anti-aliases the desktop and taskbar text (blended
with the palette); "sharp" draws the plain 8x8 font.
Missing or incompatible libraries fall back to the built-in appearance.

Wallpapers: type an absolute path to a PNG/JPEG, or choose built-in waves.
Fit preserves the whole image, Fill crops it, Stretch fills without preserving
aspect ratio. Each extended monitor displays the wallpaper independently.
The desktop uses the OS's indexed palette; images are not full-color scanout.
You may put your images in /SDOS/WALLPAPERS/.

Settings are saved per user in ~/.AppData/SDOS/settings/DESKTOP.CFG, with a
version and checksum (/SDOS/CONFIG/DESKTOP.CFG is read only when the user has
none). Delete the user's file to restore the defaults.

Sound volume applies to new PCM data; already queued audio is unchanged.
Changing the output device stops the old output and applies to next playback.
The network popup connects by SSID/password; an empty password means open Wi-Fi.
An available Ethernet link is preferred between requests, without interrupting
an existing TCP connection. Disconnect Wi-Fi restores the Ethernet backend.
Hardware radio power control
is not currently exposed by the Wi-Fi driver.

App developers: see desktop_api.h and theme_api.h in KERNEL.LIB's source folder.
TRAY_PUT copies a 16x16 indexed icon (255 transparent), label and stable key.
TRAY_EVENT delivers open/click/close events only to the registered owner.
TRAY_POPUP copies an app-rendered popup up to 288x192 pixels. The WM draws it
above windows. Apps cannot inject events into another app's tray icon.
Process exit removes all its icons and popup memory automatically.
Tray-only background apps should call DESK_DETACH_CONSOLE after connecting,
so they do not keep reading from the terminal that launched them.
Run /SDOS/GUI/TEST/TRAYTEST.BIN to exercise an app-owned popup.
