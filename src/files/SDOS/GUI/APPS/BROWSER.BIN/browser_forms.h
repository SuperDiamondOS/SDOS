/* Navigation is deferred until QuickJS unwinds; loading a page destroys its VM. */
struct BrowserFormNavigation {char url[BROWSER_URL_MAX];u8* body;usize size;int post;};
static struct BrowserFormNavigation* browser_form_navigation;
static void browser_form_cancel(void) {
    if(browser_form_navigation){js_kernel->mem_free(browser_form_navigation->body);js_kernel->mem_free(browser_form_navigation);browser_form_navigation=0;}
}
static int browser_form_queue(const char* url,int post,const u8* bytes,usize size) {
    if(str_len(url)>=BROWSER_URL_MAX||size>BROWSER_FORM_BODY_MAX||
       (!ci_starts(url,"http://")&&!ci_starts(url,"https://")&&
        !(ci_starts(g_url,"file://")&&ci_starts(url,"file://")&&!post))||
       (size&&(!bytes||!post)))return -1;
    struct BrowserFormNavigation* next=js_kernel->mem_alloc(sizeof(*next));if(!next)return -1;
    *next=(struct BrowserFormNavigation){0};str_copy(next->url,url,sizeof(next->url));next->size=size;next->post=post;
    if(size){next->body=js_kernel->mem_alloc(size);if(!next->body){js_kernel->mem_free(next);return -1;}for(usize i=0;i<size;i++)next->body[i]=bytes[i];}
    browser_form_cancel();browser_form_navigation=next;return 0;
}
static int browser_form_navigate(void) {
    struct BrowserFormNavigation* next=browser_form_navigation;if(!next||js_host_depth||js_busy)return 0;
    browser_form_navigation=0;const struct KernelApi* api=js_kernel;
    load_page_internal(api,next->url,next->post?"POST":"GET",next->post?"application/x-www-form-urlencoded":0,next->body,next->size,0);
    api->mem_free(next->body);api->mem_free(next);return 1;
}
static void browser_form_focus(unsigned id) {
    g_active_field=-1;g_open_select=-1;
    for(usize i=0;i<g_field_count;i++)if(id&&g_fields[i].js_id==id){
        g_active_field=(int)i;g_fields[i].cursor=str_len(g_fields[i].value);
        if(g_fields[i].select)g_open_select=(int)i;
        break;
    }
}
static void browser_form_sync(struct BrowserField* field) {
    unsigned id=field->js_id;if(!js||!id||id>js_count)return;
    if(!js_nodes[id])return;
    int realm=js_nodes[id]->realm;
    browser_dom_set_attribute(js_frame_document(js_frame_by_realm(realm)),js_nodes[id],"value",field->value);
    double n[]={id};if(js_call_in(realm,"__fieldValue",field->value,n,1,0,0))js_log_error();
}
static void browser_form_edit(struct BrowserField* field,char key) {
    unsigned id=field->js_id;
    if(js&&id&&id<=js_count&&(browser_dom_attr(js_nodes[id],"readonly")||browser_dom_attr(js_nodes[id],"disabled")))return;
    char previous[BROWSER_FIELD_VALUE_MAX];str_copy(previous,field->value,sizeof(previous));
    edit_field(field,key);
    usize i=0;while(previous[i]&&previous[i]==field->value[i])i++;
    if(previous[i]!=field->value[i])browser_form_sync(field);
}
static void browser_form_enter(const struct KernelApi* api,struct BrowserField* field) {
    if(js&&field->js_id&&js_nodes[field->js_id]){double n[]={field->js_id};if(js_call_in(js_nodes[field->js_id]->realm,"__submitFocused","",n,1,0,0))js_log_error();}
    else submit_form(api,field->form,-1);
}
