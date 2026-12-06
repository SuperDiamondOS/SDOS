#ifndef SDPY_CONSOLE_H
#define SDPY_CONSOLE_H
#include "user_api.h"
#include "python.h"
#include "tk_host.h"
#include "gui_clock.h"
struct Console {
    const struct KernelApi* api;
    unsigned head, count;
    char queued[256];
    void* gui;
    int key_capture;
    struct PyGuiClock clock;
};
extern const struct PyGuiHost py_sdos_gui;
int py_gui_output(void* context, const char* data, unsigned size);
#endif
