# RECORDER: the screen recorder

Records the desktop and what programs play to an MP4 file (H.264 and AAC), without a time limit.

## Using it

- Right-click on the desktop, **Record screen**; or **Screen recorder** in the start menu.
- **Ctrl+Shift+R** starts and ends a recording anywhere (not on arm32).
- While it records, a red icon is in the taskbar. A click on it shows time and size, **Stop** and **Open window**.
- From a terminal: `SCREENREC -o /path/x.mp4` and `SCREENREC STOP`, or this program itself:

```text
RECORDER.BIN --toggle | --stop
RECORDER.BIN --record [-o "/path/x.mp4"] [--fps 5..60] [--quality small|normal|best]
             [--seconds n] [--half] [--no-sound] [--overwrite]
```

Only one instance runs. A second one hands its command line to the first through the IPC port `recorder`;
only programs of the same user are obeyed. The settings are in `RECORDER.INI`, the videos in `~/videos`
unless another folder is chosen.

## What to know

- The list of all pictures is at the end of an MP4 file, so it is written when the recording ends. After a power
  loss, or when the program is killed, the file cannot be played.
- Some space is kept free for that list in `NAME.mp4.tmp`. When the disk is full, the recording ends by itself
  and the file can be played.
- At about 4 GB (the limit of FAT32) and when the resolution of the screen changes, it goes on in `NAME-2.mp4`.
- Pictures that could not be taken in time are repeated: the video keeps the right length and stays in step with the sound.
- The sound is taken before the volume setting. It is also recorded when no sound driver is there or it is disabled.
- Screens larger than 1920x1088 are recorded smaller.
- The Media Viewer shows the picture of these files but plays no sound.

## The files

| File | What it does |
| --- | --- |
| `main.c` | window, tray icon, settings, command lines |
| `record.c` | takes pictures (`DESK_CAPTURE` version 2) and sound (`DESK_SOUND`), keeps time, writes |
| `h264enc.c` | H.264, constrained baseline: only the macroblocks that changed are coded; no motion search, no deblocking |
| `aacenc.c` | AAC-LC, 48 kHz stereo |
| `mp4.c` | the MP4 file |

`h264enc.c` is listed in `SDOS_FAST` (`build.conf`): gcc builds it also with the SDC toolchain, because a picture of
1280x720 that changes everywhere took about seven times as long without an optimizing compiler.
