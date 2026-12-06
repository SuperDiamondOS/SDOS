/* The private NETWORK installer mirrors navigable HTML Blobs before exposing
   their URLs. Native DOM mutations pin an entry without calling back into JS.
   Revocation removes lookup authority, not an already-started request's pin. */
#define JS_BLOB_FRAME_BYTES (64U*1024U*1024U)
#define JS_BLOB_FRAME_ENTRIES 256U
struct JsBlobFrameEntry {
    struct JsBlobFrameEntry* next;
    int owner,live,opaque;
    unsigned owner_id,pins;
    usize size;
    char url[BROWSER_URL_MAX],origin[BROWSER_URL_MAX];
    u8 bytes[];
};
static void js_blob_entry_free(struct JsBlobFrameEntry* entry) {
    struct JsBlobFrameEntry** link=&js_frame_state->blobs;
    while(*link&&*link!=entry)link=&(*link)->next;
    if(!*link)return;
    *link=entry->next;js_frame_state->blob_bytes-=entry->size;js_frame_state->blob_count--;
    js_kernel->mem_free(entry);
}
static void js_blob_frame_cancel(struct JsFrame* f) {
    if(f->blob){struct JsBlobFrameEntry* entry=f->blob;f->blob=0;entry->pins--;if(!entry->live&&!entry->pins)js_blob_entry_free(entry);}
    f->blob_generation=0;f->blob_url[0]=0;
}
static void js_blob_retire_realm(int realm) {
    if(!js_frame_state||realm<0)return;
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* f=&js_frame_state->frames[i];
        if(f->blob_generation&&f->blob_parent_realm==realm)js_blob_frame_cancel(f);
    }
    struct JsBlobFrameEntry* entry=js_frame_state->blobs;
    while(entry){struct JsBlobFrameEntry* next=entry->next;
        if(entry->owner==realm){entry->live=0;if(!entry->pins)js_blob_entry_free(entry);}entry=next;
    }
}
static void js_blob_free_all(void) {
    while(js_frame_state->blobs)js_blob_entry_free(js_frame_state->blobs);
}
static int js_blob_key_equal(const char* url,const char* key) {
    usize i=0;while(url[i]&&url[i]!='#'&&url[i]==key[i])i++;
    return (!url[i]||url[i]=='#')&&!key[i];
}
static int js_blob_register(struct JsFrame* source,const char* text,const double* n,usize count,
                            const u8* bytes,usize size,struct WebReply* out) {
    (void)n;out->kind=1;out->number=0;
    if(count||!text||!js_frame_access_live(source)||size>BROWSER_FRAME_DOCUMENT_MAX||(!bytes&&size))return -1;
    usize length=0;while(text[length]&&text[length]!='\n')length++;
    if(length>=BROWSER_URL_MAX||text[length]!='\n')return -1;
    const char* type=text+length+1;usize mime=0;
    while(type[mime]&&type[mime]!=';'&&!html_space(type[mime]))mime++;
    if(!resource_name(type,mime,"text/html"))return -1;
    const char* origin=js_frame_effective_origin(source);usize origin_size=str_len(origin);
    if(length!=5U+origin_size+1U+36U||!ci_starts(text,"blob:"))return -1;
    for(usize i=0;i<origin_size;i++)if(text[5+i]!=origin[i])return -1;
    if(text[5+origin_size]!='/')return -1;
    for(unsigned i=0;i<36;i++){
        char c=text[6+origin_size+i];
        if(i==8||i==13||i==18||i==23){if(c!='-')return -1;}
        else if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return -1;
    }
    for(struct JsBlobFrameEntry* e=js_frame_state->blobs;e;e=e->next){
        usize i=0;while(i<length&&e->url[i]==text[i])i++;
        if(i==length&&!e->url[i])return -1;
    }
    if(js_frame_state->blob_count>=JS_BLOB_FRAME_ENTRIES||size>JS_BLOB_FRAME_BYTES-js_frame_state->blob_bytes)return -1;
    struct JsBlobFrameEntry* entry=js_kernel->mem_alloc(sizeof(*entry)+size+1U);if(!entry)return -1;
    *entry=(struct JsBlobFrameEntry){.next=js_frame_state->blobs,.owner=source->realm,.owner_id=source->id,
        .live=1,.opaque=source->opaque||ci_equal(origin,"null"),.size=size};
    for(usize i=0;i<length;i++)entry->url[i]=text[i];entry->url[length]=0;
    str_copy(entry->origin,origin,sizeof(entry->origin));
    for(usize i=0;i<size;i++)entry->bytes[i]=bytes[i];entry->bytes[size]=0;
    js_frame_state->blobs=entry;js_frame_state->blob_bytes+=size;js_frame_state->blob_count++;
    out->number=1;return 0;
}
static int js_blob_revoke(struct JsFrame* source,const char* url,const double* n,usize count,usize size,struct WebReply* out) {
    (void)n;out->kind=1;out->number=0;if(count||size||!url)return -1;
    for(struct JsBlobFrameEntry* entry=js_frame_state->blobs;entry;entry=entry->next){
        /* Cross-realm revocation is deliberately not added by this change. */
        if(entry->owner==source->realm&&entry->owner_id==source->id&&js_blob_key_equal(url,entry->url)){
            entry->live=0;if(!entry->pins)js_blob_entry_free(entry);break;
        }
    }
    return 0;
}
static int js_blob_frame_url(struct JsFrame* f,char* out) {
    if(!f->id||f->id>js_count||!js_nodes[f->id]||browser_dom_attr(js_nodes[f->id],"srcdoc"))return 0;
    const char* src=browser_dom_attr(js_nodes[f->id],"src");if(!src)return 0;
    while(html_space(*src))src++;usize length=str_len(src);while(length&&html_space(src[length-1]))length--;
    if(!ci_starts(src,"blob:")||length>=BROWSER_URL_MAX)return 0;
    for(usize i=0;i<length;i++)out[i]=src[i];out[length]=0;return 1;
}
static void js_blob_frame_start(struct JsFrame* f) {
    js_blob_frame_cancel(f);f->pending=1;
    if(f->navigation_generation==0xffffffffU){f->disabled=2;f->pending=0;return;}
    f->navigation_generation++;
    struct JsFrame* parent=js_frame_by_id(f->parent);
    if(!parent||!js_frame_attached(f)||!js_frame_access_live(parent)||!js_blob_frame_url(f,f->blob_url))return;
    f->blob_generation=f->navigation_generation;f->blob_parent_realm=parent->realm;
    for(struct JsBlobFrameEntry* entry=js_frame_state->blobs;entry;entry=entry->next){
        if(!entry->live||!js_blob_key_equal(f->blob_url,entry->url))continue;
        if(entry->opaque&&(entry->owner!=parent->realm||entry->owner_id!=parent->id))break;
        f->blob=entry;entry->pins++;break;
    }
}
/* Walk only the inserted subtree, including shadow trees, without recursion or
   traversing an iframe's separate document. A leaf insertion is constant work. */
static unsigned js_frames_start_attached(struct BrowserDomNode* root) {
    if(!js_frame_state||!root||!browser_dom_connected(root))return 0;
    struct BrowserDomNode* node=root;unsigned visited=0;
    while(visited<BROWSER_DOM_MAX_NODES){
        visited++;
        if(browser_dom_is(node,"iframe")){
            struct JsFrame* f=js_frame_ensure(node->js_id);
            if(f&&f->disabled==1&&!f->pending)js_blob_frame_start(f);
        }
        if(node->shadow_root){node=node->shadow_root;continue;}
        if(node->first_child){node=node->first_child;continue;}
        for(unsigned depth=0;;depth++){
            if(node==root||depth>=BROWSER_DOM_MAX_DEPTH)return visited;
            if(node->next_sibling){node=node->next_sibling;break;}
            if(node->parent){node=node->parent;continue;}
            struct BrowserDomNode* host=node->tree_host;
            if(!host||host->shadow_root!=node)return visited;
            node=host;
            if(node->first_child){node=node->first_child;break;}
        }
    }
    return visited;
}
static int js_blob_frame_response(struct JsFrame* f,struct JsFrame* parent,const char* url,
                                   struct HttpResponse* response,char* origin,usize capacity) {
    struct JsBlobFrameEntry* entry=f->blob;
    usize i=0;while(url[i]&&url[i]==f->blob_url[i])i++;
    if(!f->blob_generation||f->blob_generation!=f->navigation_generation||f->blob_parent_realm!=parent->realm||
       !js_frame_access_live(parent)||!js_frame_attached(f)||url[i]!=f->blob_url[i]||!entry){
        browser_debug_log(2,"Blob iframe: no live registry entry at navigation start");js_blob_frame_cancel(f);return -10004;
    }
    char* copy=js_kernel->mem_alloc(entry->size+1U);
    if(!copy){js_blob_frame_cancel(f);return -10002;}
    for(usize i=0;i<=entry->size;i++)copy[i]=(char)entry->bytes[i];
    response->status=200;response->body=copy;response->body_length=entry->size;
    response->body_capacity=entry->size+1U;response->body_owned=1;
    str_copy(origin,entry->origin,capacity);js_blob_frame_cancel(f);return 0;
}
