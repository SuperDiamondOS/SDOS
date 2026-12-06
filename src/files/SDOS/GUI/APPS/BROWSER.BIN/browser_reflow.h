/* Layout owns media geometry, not decoder, buffer, or playback lifetime. */
static int browser_reflow_text_equal(const char* a,const char* b) {
    while(*a&&*a==*b){a++;b++;}return *a==*b;
}
static void browser_reflow_media_dispose(const struct KernelApi* api, struct BrowserImage* image) {
    if(image->video_decoder) {
        if(image->audio&&image->audio_codec==2&&g_aac_decoder_destroy)g_aac_decoder_destroy(image->video_decoder);
        else if(image->audio&&g_mp3_decoder_destroy)g_mp3_decoder_destroy(image->video_decoder);
        else if(g_h264_decoder_destroy)g_h264_decoder_destroy(image->video_decoder);
    }
    if(image->audio_decoder&&g_aac_decoder_destroy)g_aac_decoder_destroy(image->audio_decoder);
    if(image->media_cache)media_cache_destroy(image->media_cache);
    if(image->video_data)api->mem_free(image->video_data);
    if(image->animated)browser_animation_destroy(api,&image->animation);
    else browser_bitmap_destroy(api,&image->bitmap);
}

static struct BrowserImage* browser_reflow_media_save(const struct KernelApi* api) {
    if(!g_image_count)return 0;
    struct BrowserImage* saved=api->mem_alloc(g_image_count*sizeof(*saved));
    if(saved)for(usize i=0;i<g_image_count;i++)saved[i]=g_images[i];
    return saved;
}

static void browser_reflow_media_restore(const struct KernelApi* api,
                                         struct BrowserImage* saved,usize count) {
    int had_sound=0,kept_sound=0;
    for(usize i=0;i<count;i++)if(saved[i].audio||saved[i].video_has_audio)had_sound=1;
    for(usize i=0;i<g_image_count;i++) {
        struct BrowserImage* next=&g_images[i];
        /* Inline SVG is rerasterized from the current DOM/CSS, not a cached
           fetched resource. Reusing its old bitmap would hide mutations. */
        if(browser_dom_is(next->layout_node,"svg"))continue;
        for(usize j=0;j<count;j++) {
            struct BrowserImage* old=&saved[j];
            if(!old->layout_node||old->layout_node!=next->layout_node||old->video!=next->video||
               old->audio!=next->audio||!browser_reflow_text_equal(old->url,next->url)||
               !browser_reflow_text_equal(old->media_url,next->media_url))continue;
            int line=next->line,indent=next->indent_px,align=next->align,w=next->box_width,h=next->box_height;
            int width_requested=next->width_requested,height_requested=next->height_requested;
            browser_reflow_media_dispose(api,next);
            *next=*old;*old=(struct BrowserImage){0};
            next->line=line;next->indent_px=indent;next->align=align;next->box_width=w;next->box_height=h;
            next->width_requested=width_requested;next->height_requested=height_requested;
            next->display_width=w;next->display_height=h;image_fit_to_box(next);
            next->video_control_x=next->video_control_y=next->video_control_width=0;
            break;
        }
        if(next->audio||next->video_has_audio)kept_sound=1;
    }
    for(usize i=0;i<count;i++)browser_reflow_media_dispose(api,&saved[i]);
    if(saved)api->mem_free(saved);
    if(had_sound&&!kept_sound&&api->audio_stop)api->audio_stop();
}
