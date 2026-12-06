#include "media_wait_render.h"
extern u32 fat32_required_missing_mask(void) __attribute__((weak));
extern u32 fat32_required_poll(void) __attribute__((weak));
extern int fat32_required_busy(void) __attribute__((weak));
extern int desktop_media_wait(u32) __attribute__((weak));
extern void terminal_media_wait(u32) __attribute__((weak));
extern void* kernel_api_mem_alloc(usize) __attribute__((weak));
extern void kernel_api_mem_free(void*) __attribute__((weak));
extern int media_wait_primary_surface(struct MediaWaitSurface*) __attribute__((weak));
extern void media_wait_primary_present(void) __attribute__((weak));
static u32 last_poll,shown_mask;
static volatile u32 paused_mask;
static int started,servicing,shown_kind;
static struct MediaWaitSurface saved_surface;
static u8* saved_pixels;
extern int users_in_recovery(void) __attribute__((weak));
static u32 required_mask(void){
    u32 mask=fat32_required_missing_mask?fat32_required_missing_mask()&3U:0;
    return users_in_recovery&&users_in_recovery()?mask&1U:mask;
}
u32 media_wait_mask(void){u32 mask=required_mask();return mask?mask:paused_mask;}
int media_wait_storage_busy(void){return fat32_required_busy&&fat32_required_busy();}
int media_wait_due(u32 now){
    u32 mask=required_mask();
    return !started||shown_mask!=mask||(!mask&&paused_mask)||
        (u32)(now-last_poll)>=MEDIA_WAIT_POLL_TICKS;
}
static int display(u32 mask) {
    if(mask==shown_mask)return 1;
    if(!mask) {
        if(shown_kind==1&&(!desktop_media_wait||!desktop_media_wait(0)))return 0;
        if(shown_kind==2&&saved_pixels) {
            usize size=(usize)saved_surface.width*saved_surface.height;
            for(usize i=0;i<size;i++)saved_surface.pixels[i]=saved_pixels[i];
            if(media_wait_primary_present)media_wait_primary_present();
            kernel_api_mem_free(saved_pixels);saved_pixels=0;
        }
        if(shown_kind==3&&terminal_media_wait)terminal_media_wait(0);
        shown_kind=0;shown_mask=0;return 1;
    }
    if(shown_kind==1) {
        if(!desktop_media_wait||!desktop_media_wait(mask))return 0;
    }else if(!shown_kind&&desktop_media_wait&&desktop_media_wait(mask))shown_kind=1;
    if(!shown_kind&&media_wait_primary_surface&&kernel_api_mem_alloc&&kernel_api_mem_free&&
       media_wait_primary_surface(&saved_surface)&&saved_surface.pixels&&
       saved_surface.width>0&&saved_surface.height>0&&
       (usize)saved_surface.height<=~(usize)0/(usize)saved_surface.width) {
        usize size=(usize)saved_surface.width*saved_surface.height;
        saved_pixels=kernel_api_mem_alloc(size);
        if(saved_pixels){for(usize i=0;i<size;i++)saved_pixels[i]=saved_surface.pixels[i];shown_kind=2;}
        else return 0; /* Keep blocked and retry; never destroy an unsaved frame. */
    }
    if(shown_kind==2) {
        media_wait_draw8(saved_surface.pixels,saved_surface.width,saved_surface.height,
                         0,0,saved_surface.width,saved_surface.height,mask);
        if(media_wait_primary_present)media_wait_primary_present();
    }
    if(!shown_kind&&terminal_media_wait)shown_kind=3;
    if(shown_kind==3)terminal_media_wait(mask);
    if(shown_kind)shown_mask=mask;
    return shown_kind!=0;
}
static void synchronize_display(void) {
    u32 mask=required_mask();
    if(mask)paused_mask=mask;
    /* A storage callback can clear its cache before task 0 restores scanout.
       Keep the scheduler's cached gate closed through the entire restoration. */
    if(display(mask)&&!mask)paused_mask=0;
}
void media_wait_step(u32 now) {
    if(servicing||media_wait_storage_busy())return;
    servicing=1;
    synchronize_display();
    if(!started){started=1;last_poll=now;}
    else if((u32)(now-last_poll)>=MEDIA_WAIT_POLL_TICKS) {
        last_poll=now;
        if(fat32_required_poll)(void)fat32_required_poll();
        /* Only the authoritative, identity-verified cache can unblock apps. */
        synchronize_display();
    }
    servicing=0;
}
__attribute__((weak)) void media_wait_idle(void) {
#if defined(SDOS_TASK_HOST_TEST)
    return;
#elif defined(SDOS_ARM32)
    extern void arm_board_idle(void);arm_board_idle();
#else
    __asm__ volatile("hlt":::"memory");
#endif
}
