# PAINT: the drawing program

`PAINT.BIN [picture]` opens PNG, JPG and WEBP and saves PNG.

- `main.c`: the window, tools, questions, undo (up to 24 steps, 24 MB).
- `picture.h`: drawing on a picture in memory: lines, shapes, fill.
- `png_write.c`: a PNG writer for pictures with the 256 colours of SDOS. It compresses with the
  fixed codes of deflate and looks for repetitions in the row and the row above.

| Key | |
|---|---|
| `p l b B o O f t e c` | pencil, line, box, full box, oval, full oval, fill, text, eraser, pick color |
| `1` to `5` | size |
| `+ -`, arrows | zoom, move a picture that is larger than the window |
| `Ctrl+Z`, `Ctrl+Y` | undo, redo |
| `Ctrl+N`, `Ctrl+O`, `Ctrl+S` | new, open, save |

The right mouse button draws with the second color; the eraser always uses it. Pictures have no
transparent parts and at most 2048 x 2048 pixels. Leaving the desktop (`TEXT`) closes Paint
without asking.
