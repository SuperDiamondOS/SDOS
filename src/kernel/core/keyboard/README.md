# Raw Keyboard Input

Set-1 keyboard bytes enter through the existing shared i8042 mouse/keyboard
router. The portable parser maintains a physical 512-scancode held array and
a bounded 128-event queue. Overflow drops oldest events, never held state.
Mouse bytes never enter this parser. No separate competing port reader exists.

KernelApi appends capture, event and state functions without reordering its
existing ABI. Capture is exclusive to the calling PID, including PID zero;
release and process return reset it. While captured, keyboard bytes do not also
produce cooked terminal characters. Existing text applications retain their
legacy input API. Pygame requests capture only while its display is open and
releases it on quit or interpreter cleanup.

Scancodes follow USB/HID numbering, and keycodes use SDL2's scancode mask for
non-ASCII keys. Shift/control/alt sides are tracked independently, as are
make/break, repeats and caps lock. Text currently uses the US ASCII layout.
Pause is reported as a down/up pulse. PrintScreen's synthetic shift bytes are
ignored. Host tests cover those sequences, overflow and held-key release.
