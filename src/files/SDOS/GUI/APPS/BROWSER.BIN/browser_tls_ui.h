/* Native browser chrome: page scripts and DOM links cannot grant consent. */
static void browser_tls_draw(struct GuiCanvas* canvas,int x,int y,int w,int h) {
    if(!browser_tls.warning)return;
    gui_fill_rect(canvas,x,y,w,h,124);
    const char* lines[]={"WARNING: UNVERIFIED HTTPS","This site's identity is NOT verified.",
        "An attacker could read or change data.","Approval allows forms, scripts and media",
        "on this host/port, in this tab only.","Other origins still require verification.",
        browser_tls.upload?"Continue explicitly resends your form.":request_error_action(-1000-(int)browser_tls.pending.certificate_error)};
    int row=0;
    for(unsigned i=0;i<sizeof(lines)/sizeof(*lines);i++) {
        int col=0;
        for(unsigned j=0;lines[i][j];j++) {
            if(col>=(w-16)/8){row++;col=0;}
            if(8+row*10>=h-42)break;
            gui_draw_char(canvas,x+8+col++*8,y+8+row*10,231,lines[i][j]);
        }
        row+=2;
    }
    const char* buttons[]={"CANCEL (recommended)",browser_tls.upload?"CONTINUE AND RESEND FORM":"CONTINUE ANYWAY"};
    for(int i=0;i<2;i++) {
        gui_fill_rect(canvas,x+4,y+h-38+i*19,w-8,16,i?88:238);
        for(int j=0;buttons[i][j]&&j<(w-16)/8;j++)
            gui_draw_char(canvas,x+8+j*8,y+h-35+i*19,231,buttons[i][j]);
    }
}
