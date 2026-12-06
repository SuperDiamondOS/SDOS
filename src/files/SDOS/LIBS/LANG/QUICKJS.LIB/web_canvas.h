#ifndef WEB_CANVAS_H
#define WEB_CANVAS_H
#include "web_api.h"
int web_canvas_command(const char*,const char*,const double*,usize,const u8*,usize);
const u32* web_canvas_pixels(int,int*,int*);
void web_canvas_close(void);
void web_service_pump(void);
#endif
