# Window manager process

GUI.BIN is a short session launcher. It connects to this persistent WM process
and launches DESKTOP.BIN, the replaceable desktop-shell client. Closing a client
does not stop WM. TEXT requests cooperative shutdown of every session member,
then WM releases compositor resources and restores the text display.

The kernel desktop module is the trusted window server: it owns private surfaces,
z-order, input routing, resize transforms, composition, dirty regions and monitor
scanout. Only WM pumps this server. This is a process/lifetime split, not an IPC
security boundary: current apps still use the existing KernelApi calls.

Bottom-corner resize scales a client's fixed logical canvas. This deliberately
preserves all existing application framebuffer pointers. Applications do not
yet receive layout/reflow resize events. The desktop shell explicitly reacquires
its own surface on display-layout changes; no other client buffer is replaced.

Monitor changes are validated as a complete layout, queued to WM, and applied
only after allocating a sufficiently large compositor canvas. Failed changes
restore previous modes where possible; SETTINGS adds a user confirmation timer.
