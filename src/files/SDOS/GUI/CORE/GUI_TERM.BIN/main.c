#include "../GUI.BIN/gui_common.h"

/* The real terminal and commands write to this window's character cells. */
void app_main(const struct KernelApi* api) {
    int width,height;gui_load_resolution(api,&width,&height);
    if(gui_enter_graphics_mode(api,width,height))return;
    struct GuiCanvas c;gui_canvas_init(&c,api,width,height);
    if(!c.managed || !api->console_attach || !api->console_read) {
        api->print("Start GUI first to open a terminal window.\n");gui_canvas_close(&c);return;
    }
    const char* args=api->get_command_line?api->get_command_line():"";
    int single=args[0]=='-'&&args[1]=='c';
    int pid=api->proc_spawn("/SDOS/TERM/CORE/TERMINAL.BIN",args,1);
    if(pid<0 || api->console_attach(pid)){if(pid>0)api->proc_kill(pid);gui_canvas_close(&c);return;}
    u16 cells[80*25];
    for(;;) {
        int alive=0;struct ProcessInfo p;
        for(usize i=0;api->proc_list(i,&p);i++)if(p.pid==pid)alive=1;
        if(!alive&&!single)break;
        if(api->desktop_start(DESKTOP_EXIT_PENDING)>0)break;
        gui_clear(&c,17);
        gui_draw_window(&c,0,0,c.view_w,c.view_h,"SDOS Terminal");
        gui_fill_rect(&c,c.view_w-14,3,10,10,124);
        gui_draw_text(&c,c.view_w-13,4,231,"X");
        gui_fill_rect(&c,2,16,c.view_w-4,c.view_h-18,0);
        if(!api->console_read(cells,80*25)) {
            int columns=(c.view_w-8)/8,rows=(c.view_h-22)/8;
            if(columns>80)columns=80;
            if(rows>25)rows=25;
            for(int y=0;y<rows;y++)for(int x=0;x<columns;x++)
                gui_draw_char(&c,4+x*8,18+y*8,231,(char)cells[y*80+x]);
        }
        gui_present(&c);
        gui_idle(api);
    }
    gui_canvas_close(&c);
}
