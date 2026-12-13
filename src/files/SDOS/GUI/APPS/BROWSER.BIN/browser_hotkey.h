#ifndef SDOS_BROWSER_HOTKEY_H
#define SDOS_BROWSER_HOTKEY_H

#include "keyboard_event.h"

/* Caller-owned, allocation-free shortcut state. Feed every raw keyboard event
   before DevTools, text queues or page JS; now_ms is the 32-bit uptime clock.
   Test the returned flags, never forward CONSUMED events. On TOGGLE, toggle
   the panel and release the page's held keys when opening (js_release_keys).
   Reset on window focus loss, capture loss and navigation, not each poll.

   Ctrl+F12 or Ctrl+Shift+I: a fresh F12/I down while either/both Ctrl keys
   (and, for I, Shift) are held.
   Alternative: hold Ctrl, then overlap F and top-row 1 and 2 in any order, OR
   type F -> 1 -> 2 (releasing letters/digits between steps is allowed) within
   strictly less than 2000 ms from F. Ctrl must remain held throughout. Shift
   is allowed; Alt/GUI or an unrelated keydown cancels a pending alternative.
   No repeats advance a shortcut. After a toggle, all held shortcut keys must
   be released before another toggle; Ctrl itself may remain held.

   Ctrl+F/1/2/F12 are reserved prefixes and are consumed even if the sequence
   fails. Their repeats and keyups stay consumed after Ctrl is released.
   Modifier events pass through. Plain typing and unmatched keyups pass through
   so a previously forwarded keydown is not stranded. Reset drops all state;
   the caller must release page keys before discarding capture/navigation state.
   No fallback remapping of F11 or laptop media keys is performed here. */
#define BROWSER_HOTKEY_CONSUMED 1U
#define BROWSER_HOTKEY_TOGGLE 2U
#define BROWSER_HOTKEY_WINDOW_MS 2000U

struct BrowserHotkey {
    unsigned held, owned, chord, stage, started, latched;
};

static inline void browser_hotkey_reset(struct BrowserHotkey* state) {
    if (state) *state = (struct BrowserHotkey){0};
}

static inline unsigned browser_hotkey_event(struct BrowserHotkey* s,
                                           const struct KeyboardEvent* e,
                                           unsigned now_ms) {
    if (!s || !e || (e->type != SD_KEY_DOWN && e->type != SD_KEY_UP)) return 0;
    unsigned bit = e->scancode == 9 ? 1U : e->scancode == 30 ? 2U :
                   e->scancode == 31 ? 4U : e->scancode == 69 ? 8U :
                   e->scancode == 12 ? 16U : 0;
    int ctrl = (e->modifiers & 192U) && !(e->modifiers & (768U | 3072U));
    /* Ctrl+Shift+I (HID 'I' = 12) also toggles. Plain Ctrl+I stays the page's;
       a fresh I down without Shift is not a shortcut key at all. */
    if (bit == 16U && e->type == SD_KEY_DOWN && !(e->modifiers & 3U) && !(s->owned & 16U))
        return 0;
    int modifier = e->scancode >= 224 && e->scancode <= 231;
    unsigned result = bit && (s->owned & bit) ? BROWSER_HOTKEY_CONSUMED : 0;
    int fresh = e->type == SD_KEY_DOWN && !e->repeat && !(s->held & bit);

    if (!ctrl) { s->stage = 0; s->chord = 0; }
    if (s->stage && (unsigned)(now_ms - s->started) >= BROWSER_HOTKEY_WINDOW_MS)
        s->stage = 0;
    if (e->type == SD_KEY_UP) {
        s->held &= ~bit; s->owned &= ~bit; s->chord &= ~bit;
        if (!s->held) s->latched = 0;
        return result;
    }
    if (!bit) {
        if (!modifier && !e->repeat) { s->stage = 0; s->chord = 0; }
        return 0;
    }
    if (fresh) s->held |= bit;
    if (!ctrl) return result;
    /* Do not steal the release of a down already forwarded before Ctrl. */
    if (!fresh && (s->held & bit) && !(s->owned & bit)) return 0;
    s->owned |= bit;
    result = BROWSER_HOTKEY_CONSUMED;
    if (!fresh || s->latched) return result;
    s->chord |= bit & 7U;
    int toggle = bit == 8U || bit == 16U || (s->chord & 7U) == 7U;
    if (bit == 1U) { s->stage = 1; s->started = now_ms; }
    else if (bit == 2U) s->stage = s->stage == 1 ? 2U : 0U;
    else if (bit == 4U) { if (s->stage == 2) toggle = 1; s->stage = 0; }
    else s->stage = 0;
    if (toggle) {
        s->stage = 0; s->latched = 1;
        result |= BROWSER_HOTKEY_TOGGLE;
    }
    return result;
}

#endif
