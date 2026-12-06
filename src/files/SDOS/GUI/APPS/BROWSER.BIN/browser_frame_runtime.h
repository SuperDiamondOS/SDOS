#include "browser_frame_policy.h"
static void js_frame_clear(struct JsFrame* f) {
    if(!f->pending||!js_frame_attached(f))js_blob_frame_cancel(f);
    if(f->realm>0){
        int realm=f->realm;
        js_blob_retire_realm(realm);
        int image_base=100000+(int)f->id*100000;js_lazy_clear_range(image_base,image_base+100000);
        js->frame_close(realm);
        for(unsigned i=1;i<=js_count;i++)if(js_nodes[i]&&js_nodes[i]->realm==realm){
            for(usize j=0;j<g_image_count;j++)if(g_images[j].layout_node==js_nodes[i])g_images[j].layout_node=0;
            js_nodes[i]=0;js_boxes[i]=(struct JsBox){0};
        }
        for(usize i=0;i<g_css_count;)if(g_css[i].scope&&g_css[i].scope->realm==realm){
            for(usize j=i+1;j<g_css_count;j++)g_css[j-1]=g_css[j];g_css_count--;
        }else i++;
        for(unsigned i=0;i<g_css_variable_count;)if(g_css_variables[i].scope&&g_css_variables[i].scope->realm==realm){
            for(unsigned j=i+1;j<g_css_variable_count;j++)g_css_variables[j-1]=g_css_variables[j];g_css_variable_count--;
        }else i++;
        css_box_count=0;
    }
    browser_dom_destroy(&f->document);f->realm=-1;f->loaded=0;f->initial=0;js_dirty=js_styles_dirty=1;
}
static void js_frame_close_tree(struct JsFrame* f,unsigned depth) {
    if(depth>=JS_FRAME_LIMIT)return;
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* child=&js_frame_state->frames[i];
        if(child!=f&&child->id&&child->parent==f->id)js_frame_close_tree(child,depth+1);
    }
    f->disabled=1;js_frame_clear(f);
}
static int js_frame_load_document(struct JsFrame* f) {
    struct BrowserDomNode* node=js_nodes[f->id];
    struct JsFrame* parent=node?js_frame_by_realm(node->realm):0;
    if(!node||!parent||!js_frame_access_live(parent))return -1;
    int parent_realm=parent->realm;
    /* Keep a fresh inherited document usable until the destination commits.
       Pending non-initial realms remain revoked by js_frame_access_live. */
    f->disabled=0;f->pending=0;
    const char* sandbox=browser_dom_attr(node,"sandbox");
    int scripts=parent->scripts&&(!sandbox||class_has(sandbox,"allow-scripts"));
    int opaque=parent->opaque||(sandbox&&!class_has(sandbox,"allow-same-origin"));
    const char* srcdoc=browser_dom_attr(node,"srcdoc");const char* src=browser_dom_attr(node,"src");
    int blank=srcdoc||!src||!*src||ci_equal(src,"about:blank");
    char* url=js_frame_state->navigation_url;char* origin=js_frame_state->navigation_origin;
    struct HttpResponse response;response_init(&response);int rc=0;
    if(blank){str_copy(url,parent->url,BROWSER_URL_MAX);str_copy(origin,parent->origin,BROWSER_URL_MAX);}
    else {
        while(html_space(*src))src++;usize length=str_len(src);while(length&&html_space(src[length-1]))length--;
        if(length>=BROWSER_URL_MAX)return -1;
        if(ci_starts(src,"blob:")){
            for(usize i=0;i<length;i++)url[i]=src[i];url[length]=0;
            rc=js_blob_frame_response(f,parent,url,&response,origin,BROWSER_URL_MAX);
        }else{
            absolute_url_from(parent->url,src,url,BROWSER_URL_MAX);
            if(!ci_starts(url,"http://")&&!ci_starts(url,"https://")&&!(ci_starts(parent->url,"file://")&&ci_starts(url,"file://")))return -1;
            rc=fetch_resource_from(parent->url,url,BROWSER_FRAME_DOCUMENT_MAX,&response,url,BROWSER_URL_MAX);
            if(!rc&&!js_frame_headers_allowed(&response,url,parent))rc=-10004;
            if(!rc)js_frame_origin(url,origin,BROWSER_URL_MAX);
        }
        if(rc){local_response_free(js_kernel,&response);return rc;}
    }
    if(ci_equal(origin,"null"))opaque=1;
    if(opaque)str_copy(origin,"null",BROWSER_URL_MAX);
    if(f->disabled||f->pending||!js_frame_attached(f)||parent->realm!=parent_realm||!js_frame_access_live(parent)){
        local_response_free(js_kernel,&response);return 0;
    }
    const char* html=blank?(srcdoc?srcdoc:"<html><head></head><body></body></html>"):response.body;
    usize length=blank?str_len(html):response.body_length;
    if(length>BROWSER_FRAME_DOCUMENT_MAX){local_response_free(js_kernel,&response);return -1;}
    struct BrowserDomDocument next={0};rc=browser_dom_parse(&next,js_kernel,html,length);
    local_response_free(js_kernel,&response);
    if(rc<0||!next.root){browser_dom_destroy(&next);return -1;}
    /* Commit is the only point that retires the initial realm and descendants. */
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* child=&js_frame_state->frames[i];
        if(child->id&&child!=f&&child->parent==f->id)js_frame_close_tree(child,0);
    }
    js_frame_clear(f);f->document=next;f->scripts=scripts;f->opaque=opaque;f->loading=0;f->document_kind=blank?(srcdoc?2:1):0;
    str_copy(f->url,url,sizeof(f->url));str_copy(f->origin,origin,sizeof(f->origin));
    f->realm=js->frame_open(js_host,f);if(f->realm<1)return -1;
    f->document.root->tree_host=node;
    if(js_frame_bootstrap(f)||js_register_in(f->document.root,0,f->realm))return -1;
    double size[]={300,150};const char* w=browser_dom_attr(node,"width"),*h=browser_dom_attr(node,"height");
    if(w)size[0]=positive_number(w,300);if(h)size[1]=positive_number(h,150);
    if(js_call_in(f->realm,"__init",js_frame_document_url(f),size,2,0,0))return -1;
    f->viewport_width=(int)size[0];f->viewport_height=(int)size[1];
    double ids[]={f->id,f->parent};if(js_call_in(f->realm,"__frameInit",f->url,ids,2,0,0))return -1;
    load_document_styles(f->document.root,f->url);
    if(f->disabled||f->pending||!js_frame_attached(f))return 0;
    f->loaded=1;js_dirty=1;
    if(f->scripts)js_scripts_in(f->document.root,f->realm,f->url);
    if(f->disabled||f->pending||!js_frame_attached(f))return 0;
    if(js_call_in(f->realm,"__loaded","",0,0,0,0))js_log_error();
    double done[]={f->id,0};if(!f->pending)js_call_in(parent->realm,"__frameLoaded","",done,2,0,0);
    return 0;
}
static int js_frame_load(struct JsFrame* f) {
    int handle=-1;
    if(!open_media_http(js_kernel,&handle)){g_media_api=js_kernel;g_media_response_free=local_response_free;}
    f->loading=1;int rc=js_frame_load_document(f);f->loading=0;
    if(handle>=0)close_media_http(js_kernel,handle);
    else {g_media_api=0;g_media_response_free=0;}
    return rc;
}
static void js_frames_service(void) {
    if(!js_frame_state||js_frame_state->servicing||js_host_depth||js_busy||js_exit_requested||js_layout_locked||g_media_api)return;
    js_frame_state->servicing=1;
    for(unsigned i=1;i<=js_count;i++)if(browser_dom_is(js_nodes[i],"iframe")&&browser_dom_connected(js_nodes[i]))js_frame_ensure(i);
    /* Destruction cannot be starved by a sibling that navigates every turn. */
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* f=&js_frame_state->frames[i];if(!f->id)continue;
        if(f->disabled==1||!js_frame_attached(f)){
            if(f->realm>0)js_frame_close_tree(f,0);
            f->disabled=1;
        }
    }
    for(unsigned step=0;step<JS_FRAME_LIMIT-1;step++){
        unsigned i=1+(js_frame_state->navigation_cursor+step)%(JS_FRAME_LIMIT-1);
        struct JsFrame* f=&js_frame_state->frames[i];if(!f->id||!js_frame_attached(f))continue;
        if(f->disabled==2&&!f->pending)continue;
        if(f->disabled==1){f->disabled=0;f->pending=1;}
        if(f->pending){
            js_frame_state->navigation_cursor=i%(JS_FRAME_LIMIT-1);
            int rc=js_frame_load(f);
            if(rc){js_frame_clear(f);f->disabled=2;f->pending=0;browser_debug_log(2,"Iframe navigation failed");}
            break; /* One document per turn; native network waits service the UI. */
        }
        if(f->loaded&&f->width>0&&f->height>0&&(f->width!=f->viewport_width||f->height!=f->viewport_height)){
            f->viewport_width=f->width;f->viewport_height=f->height;double size[]={f->width,f->height};
            if(js_call_in(f->realm,"__resize","",size,2,0,0))js_log_error();
        }
    }
    unsigned queued=js_frame_state->write-js_frame_state->read;if(queued>8)queued=8;
    while(queued--){
        struct JsMessage message=js_frame_state->messages[js_frame_state->read++%JS_MESSAGE_LIMIT];
        struct JsFrame* target=js_frame_by_id(message.target);
        if(target&&target->realm==message.target_realm&&!target->disabled&&(target->loaded||!target->id)&&js_frame_attached(target)&&
           (ci_equal(message.target_origin,"*")||(!target->opaque&&!ci_equal(message.target_origin,"null")&&resource_same_origin(target->origin,message.target_origin)))){
            double ids[]={message.source};if(js_call_in(target->realm,"__message",message.origin,ids,1,message.bytes,message.size))js_log_error();
        }
        js_frame_state->message_bytes-=message.size;js_kernel->mem_free(message.bytes);
    }
    js_frame_state->servicing=0;
}
static const struct BrowserDomDocument* browser_frame_document(const struct BrowserDomNode* node) {
    struct JsFrame* f=node?js_frame_by_id(node->js_id):0;
    return f&&f->loaded&&!f->disabled?&f->document:0;
}
