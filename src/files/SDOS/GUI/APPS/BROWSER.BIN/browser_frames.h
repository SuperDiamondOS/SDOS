/* Frame documents and message bytes belong to the page, never to its scripts. */
#define JS_FRAME_LIMIT 16
#define JS_MESSAGE_LIMIT 32
struct JsBlobFrameEntry;
struct JsFrame {
    unsigned id,parent;
    int realm,pending,loaded,opaque,disabled,scripts,initial,loading,document_kind;
    int x,y,width,height,viewport_width,viewport_height;
    struct BrowserDomDocument document;
    char url[BROWSER_URL_MAX],origin[BROWSER_URL_MAX];
    unsigned navigation_generation,blob_generation;
    int blob_parent_realm;
    struct JsBlobFrameEntry* blob;
    char blob_url[BROWSER_URL_MAX];
};
struct JsMessage {unsigned source,target;int realm,target_realm;char origin[BROWSER_URL_MAX],target_origin[BROWSER_URL_MAX];u8* bytes;usize size;};
struct JsFrameState {
    struct JsFrame frames[JS_FRAME_LIMIT];
    struct JsMessage messages[JS_MESSAGE_LIMIT];
    unsigned read,write,focus;
    usize message_bytes;
    char* web;usize web_size;char* binding;usize binding_size;
    char* crypto;usize crypto_size;
    char* streams;usize streams_size;
    char* network;usize network_size;char* storage;usize storage_size;char* worker;usize worker_size;
    struct WebInitialFrame initial;
    char origin_reply[1024];
    struct JsBlobFrameEntry* blobs;
    usize blob_bytes;unsigned blob_count;
    char navigation_url[BROWSER_URL_MAX],navigation_origin[BROWSER_URL_MAX];
    int servicing;
    unsigned navigation_cursor;
    u8 frame_node_ids[(BROWSER_DOM_MAX_NODES+8)/8];
};
static struct JsFrameState* js_frame_state;
static void js_blob_frame_cancel(struct JsFrame*);
static void js_blob_frame_start(struct JsFrame*);
static void js_blob_retire_realm(int);
static unsigned js_node_slot(void) {
    for(unsigned i=1;i<=js_count;i++)if(!js_nodes[i]&&
        (!js_frame_state||!(js_frame_state->frame_node_ids[i/8]&(1U<<(i%8)))))return i;
    return js_count<BROWSER_DOM_MAX_NODES?++js_count:0;
}
static int js_host(void*,const char*,const char*,const double*,usize,const u8*,usize,struct WebReply*);
static int js_register_in(struct BrowserDomNode*,unsigned,int);
static int js_scripts_in(struct BrowserDomNode*,int,const char*);
static struct JsFrame* js_frame_by_realm(int);
static int js_call_in(int realm,const char* name,const char* text,const double* n,usize count,const u8* bytes,usize size) {
    if(!js)return -1;
    struct JsFrame* f=realm?js_frame_by_realm(realm):0;
    if(realm&&(!f||!f->scripts)&&!ci_equal(name,"__node")&&!ci_equal(name,"__attribute")&&
       !ci_equal(name,"__init")&&!ci_equal(name,"__frameInit"))return 0;
    return realm?js->version>=3?js->frame_call(realm,name,text,n,count,bytes,size):-1:js->call(name,text,n,count,bytes,size);
}
static int js_eval_in(int realm,const char* source,usize length,const char* name) {
    return realm?js->version>=3?js->frame_eval(realm,source,length,name):-1:js->eval(source,length,name);
}
static struct JsFrame* js_frame_by_id(unsigned id) {
    if(!js_frame_state)return 0;
    if(!id)return &js_frame_state->frames[0];
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++)if(js_frame_state->frames[i].id==id)return &js_frame_state->frames[i];
    return 0;
}
static struct JsFrame* js_frame_by_realm(int realm) {
    if(!js_frame_state)return 0;
    if(!realm)return &js_frame_state->frames[0];
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++)if(js_frame_state->frames[i].realm==realm&&!js_frame_state->frames[i].disabled)return &js_frame_state->frames[i];
    return 0;
}
static struct BrowserDomDocument* js_frame_document(struct JsFrame* f) {return f&&f->id?&f->document:&g_document;}
static const char* js_frame_document_url(const struct JsFrame* f) {
    if(!f)return g_url;
    return f->initial||f->document_kind==1?"about:blank":f->document_kind==2?"about:srcdoc":f->url;
}
static const char* browser_node_base(const struct BrowserDomNode* node) {
    struct JsFrame* f=node?js_frame_by_realm(node->realm):0;return f?f->url:g_url;
}
static void browser_frame_geometry(const struct BrowserDomNode* node,int x,int y,int width,int height) {
    struct JsFrame* f=node?js_frame_by_id(node->js_id):0;if(!f)return;
    f->x=x;f->y=y;f->width=width;f->height=height;
}
static int js_focus_realm(void) {
    struct JsFrame* f=js_frame_state?js_frame_by_id(js_frame_state->focus):0;
    return f&&f->loaded&&!f->disabled?f->realm:0;
}
static int js_frame_origin(const char* url,char* out,usize cap) {
    if(!ci_starts(url,"http://")&&!ci_starts(url,"https://")){str_copy(out,"null",cap);return 0;}
    const char* p=url;while(*p&&*p!=':')p++;p+=3;
    while(*p&&*p!='/'&&*p!='?'&&*p!='#')p++;
    usize length=(usize)(p-url);if(length+1>cap)return -1;
    for(usize i=0;i<length;i++)out[i]=url[i];out[length]=0;return 0;
}
static int js_frame_allowed(struct JsFrame* f,const char* url) {
    if(!f)return resource_same_origin(g_url,url);
    if(f->opaque)return 0;
    if(ci_starts(f->url,"file://"))return ci_starts(url,"file://");
    return resource_same_origin(f->origin,url);
}
static int js_frame_attached(struct JsFrame* f) {
    return !f->id||(f->id<=js_count&&js_nodes[f->id]&&browser_dom_connected(js_nodes[f->id]));
}
static void js_frames_mark_detached(void) {
    if(!js_frame_state)return;
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* f=&js_frame_state->frames[i];
        if(f->id&&!js_frame_attached(f)){f->disabled=1;f->pending=0;js_blob_frame_cancel(f);js_blob_retire_realm(f->realm);}
    }
}
static void js_frames_retire_subtree(const struct BrowserDomNode* node) {
    if(!js_frame_state)return;
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++){
        struct JsFrame* f=&js_frame_state->frames[i];if(!f->id||f->id>js_count)continue;
        const struct BrowserDomNode* current=js_nodes[f->id];
        for(unsigned depth=0;current&&depth<BROWSER_DOM_MAX_DEPTH;depth++){
            if(current==node){f->disabled=1;f->pending=0;js_blob_frame_cancel(f);js_blob_retire_realm(f->realm);break;}
            current=current->parent?current->parent:current->tree_host;
        }
    }
}
static struct JsFrame* js_frame_ensure(unsigned id) {
    if(!js_frame_state||!id||id>js_count||!browser_dom_is(js_nodes[id],"iframe")||!browser_dom_connected(js_nodes[id]))return 0;
    struct JsFrame* found=js_frame_by_id(id);if(found)return found;
    struct JsFrame* parent=js_frame_by_realm(js_nodes[id]->realm);if(!parent)return 0;
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++)if(!js_frame_state->frames[i].id||
        (js_frame_state->frames[i].disabled==1&&js_frame_state->frames[i].realm<1&&!js_frame_attached(&js_frame_state->frames[i]))){
        /* WindowProxy IDs must never alias a later frame, even after its owning
           document closes. Ordinary retired document nodes can be reused. */
        js_frame_state->frame_node_ids[id/8]|=(u8)(1U<<(id%8));
        struct JsFrame* f=&js_frame_state->frames[i];*f=(struct JsFrame){.id=id,.parent=parent->id,.realm=-1,.pending=1};js_blob_frame_start(f);return f;
    }
    return 0;
}
/* The caller is selected by the engine's context opaque, never a JS-supplied
   source ID/origin. Ancestor retirement also revokes descendant references. */
static int js_frame_access_live(struct JsFrame* f) {
    for(unsigned depth=0;f&&depth<JS_FRAME_LIMIT;depth++){
        if(f->disabled||((f->pending||f->loading)&&!f->initial)||f->realm<0||!js_frame_attached(f))return 0;
        if(!f->id)return 1;
        f=js_frame_by_id(f->parent);
    }
    return 0;
}
static void js_frame_initial_abort(struct JsFrame* f) {
    for(unsigned i=1;i<=js_count;i++)if(js_nodes[i]&&js_nodes[i]->realm==f->realm){js_nodes[i]=0;js_boxes[i]=(struct JsBox){0};}
    browser_dom_destroy(&f->document);f->realm=-1;f->loaded=0;f->initial=0;f->pending=1;
}
static int js_frame_initial(struct JsFrame* source,const double* n,usize count,struct WebReply* out) {
    out->kind=1;out->number=0;
    if(count!=3||n[0]<1||n[0]>BROWSER_DOM_MAX_NODES||n[0]!=(unsigned)n[0]||
       n[1]<1||n[1]>2147483647.0||n[1]!=(int)n[1])return 0;
    struct JsFrame* f=js_frame_by_id((unsigned)n[0]);
    if(!f||f->parent!=source->id)return 0;
    if(n[2]==1){if(f->realm==(int)n[1])js_frame_initial_abort(f);return 0;}
    if(n[2]==2){
        if(f->realm==(int)n[1]&&!f->disabled&&js_frame_attached(f)){f->loaded=1;js_dirty=js_styles_dirty=1;out->number=1;}
        return 0;
    }
    if((n[2]!=0&&n[2]!=3)||f->realm>=0||f->disabled||!js_frame_attached(f)||!js_frame_access_live(source))return 0;
    struct BrowserDomNode* frame=js_nodes[f->id];
    const char* src=browser_dom_attr(frame,"src");
    /* Every fresh browsing context has an empty inherited document, including
       when a destination is already pending. Never evaluate that destination
       inside this synchronous bootstrap. */
    int destination=browser_dom_attr(frame,"srcdoc")||(src&&*src&&!ci_equal(src,"about:blank"));
    if(n[2]==3){out->number=1;return 0;}
    const char* sandbox=browser_dom_attr(frame,"sandbox");
    f->scripts=source->scripts&&(!sandbox||class_has(sandbox,"allow-scripts"));
    f->opaque=source->opaque||(sandbox&&!class_has(sandbox,"allow-same-origin"));
    str_copy(f->url,source->url,sizeof(f->url));str_copy(f->origin,f->opaque?"null":source->origin,sizeof(f->origin));
    f->realm=(int)n[1];f->pending=destination?1:0;f->initial=1;f->document_kind=1;
    static const char html[]="<html><head></head><body></body></html>";
    if(browser_dom_parse(&f->document,js_kernel,html,sizeof(html)-1)<0||!f->document.root)goto failed;
    struct BrowserDomNode* doc=f->document.root;
    struct BrowserDomNode* root=doc->first_child;
    struct BrowserDomNode* head=root?root->first_child:0;
    struct BrowserDomNode* body=head?head->next_sibling:0;
    if(!browser_dom_is(root,"html")||!browser_dom_is(head,"head")||!browser_dom_is(body,"body"))goto failed;
    struct BrowserDomNode* nodes[]={doc,root,head,body};
    struct WebInitialFrame* init=&js_frame_state->initial;
    *init=(struct WebInitialFrame){.host=js_host,.opaque=f,.base=f->url,.id=(int)f->id,.parent=(int)f->parent,
        .source={js_frame_state->crypto,js_frame_state->binding,js_frame_state->streams,js_frame_state->network,js_frame_state->storage,js_frame_state->worker,js_frame_state->web},
        .length={js_frame_state->crypto_size,js_frame_state->binding_size,js_frame_state->streams_size,js_frame_state->network_size,js_frame_state->storage_size,js_frame_state->worker_size,js_frame_state->web_size},
        .width=(int)positive_number(browser_dom_attr(frame,"width"),300),
        .height=(int)positive_number(browser_dom_attr(frame,"height"),150)};
    for(unsigned i=0;i<4;i++){
        unsigned slot=js_node_slot();if(!slot)goto failed;
        nodes[i]->realm=f->realm;nodes[i]->js_id=slot;js_nodes[slot]=nodes[i];init->nodes[i]=slot;
    }
    doc->tree_host=frame;f->viewport_width=init->width;f->viewport_height=init->height;
    out->kind=4;out->data=init;out->length=sizeof(*init);return 0;
failed:
    js_frame_initial_abort(f);out->number=-1;return 0;
}
static const char* js_frame_effective_origin(struct JsFrame* source) {
    char key[512];char* out=js_frame_state->origin_reply;
    if(source->opaque||!resource_http_origin(source->origin,key)){str_copy(out,"null",1024);return out;}
    /* resource_http_origin returns a comparison key, not a serialized URL. */
    usize end=str_len(key)-5,used=0;const char* scheme=key[0]=='1'?"https://":"http://";
    while(scheme[used]){out[used]=scheme[used];used++;}
    for(usize i=2;i<end;i++)out[used++]=key[i];
    unsigned port=0;for(usize i=end+1;i<end+5;i++)port=(port<<4)|(unsigned)(key[i]-'a');
    if(port!=(key[0]=='1'?443U:80U)){
        out[used++]=':';char digits[5];unsigned count=0;
        do{digits[count++]=(char)('0'+port%10);port/=10;}while(port);
        while(count)out[used++]=digits[--count];
    }
    out[used]=0;return out;
}
#include "browser_blob_frames.h"
static int js_frame_host(struct JsFrame* source,const char* op,const char* text,const double* n,usize count,const u8* bytes,usize size,struct WebReply* out) {
    if(!js_frame_state||!source)return -1;
    if(ci_equal(op,"frame-blob-register"))return js_blob_register(source,text,n,count,bytes,size,out);
    if(ci_equal(op,"frame-blob-revoke"))return js_blob_revoke(source,text,n,count,size,out);
    if(ci_equal(op,"frame-origin")){
        if(count||size||!js_frame_access_live(source))return -1;
        const char* origin=js_frame_effective_origin(source);
        out->kind=2;out->data=origin;out->length=str_len(origin);return 0;
    }
    if(ci_equal(op,"frame-initial"))return js_frame_initial(source,n,count,out);
    if(ci_equal(op,"frame-access")){
        out->kind=1;out->number=-1;
        if(count==2&&n[0]==source->realm&&(n[1]==3||n[1]==4)){
            out->number=n[1]==3?(double)source->id:(double)source->parent;return 0;
        }
        if(count!=2||n[0]<0||n[0]>2147483647.0||n[0]!=(double)(int)n[0]||(n[1]!=0&&n[1]!=1&&n[1]!=2))return 0;
        struct JsFrame* target=n[1]?js_frame_by_realm((int)n[0]):js_frame_by_id((unsigned)n[0]);
        if(!js_frame_access_live(source)||!js_frame_access_live(target)||source->opaque||target->opaque)return 0;
        /* "null" is not an origin shared by unrelated opaque/file documents. */
        if(ci_equal(source->origin,"null")||ci_equal(target->origin,"null")||
           !resource_same_origin(source->origin,target->origin))return 0;
        out->number=n[1]==2?(double)target->id:(double)target->realm;return 0;
    }
    unsigned id=count&&n[0]>=0&&n[0]<=BROWSER_DOM_MAX_NODES?(unsigned)n[0]:BROWSER_DOM_MAX_NODES+1;
    if(ci_equal(op,"frame-ensure")){
        if(id>js_count||!js_nodes[id]||js_nodes[id]->realm!=source->realm)return -1;
        struct JsFrame* f=js_frame_ensure(id);out->kind=1;out->number=f?f->id:0;return 0;
    }
    struct JsFrame* target=js_frame_by_id(id);
    if(ci_equal(op,"frame-child")){
        if(count!=2||n[1]<0||n[1]>=JS_FRAME_LIMIT)return -1;
        unsigned index=0;out->kind=1;out->number=-1;
        if(target)for(unsigned i=1;i<JS_FRAME_LIMIT;i++){struct JsFrame* child=&js_frame_state->frames[i];if(child->id&&child->parent==id&&!child->disabled&&js_frame_attached(child)&&index++==(unsigned)n[1]){out->number=child->id;break;}}
        return 0;
    }
    if(ci_equal(op,"frame-meta")){
        static char meta[160];str_copy(meta,"{\"closed\":",sizeof(meta));
        str_append(meta,sizeof(meta),!target||target->disabled||!js_frame_attached(target)?"true":"false");
        str_append(meta,sizeof(meta),",\"parent\":");append_usize_text(meta,sizeof(meta),target?target->parent:0);
        unsigned children=0;if(target)for(unsigned i=1;i<JS_FRAME_LIMIT;i++){struct JsFrame* child=&js_frame_state->frames[i];if(child->id&&child->parent==id&&!child->disabled&&js_frame_attached(child))children++;}
        str_append(meta,sizeof(meta),",\"length\":");append_usize_text(meta,sizeof(meta),children);
        str_append(meta,sizeof(meta),",\"realm\":");append_usize_text(meta,sizeof(meta),target&&target->realm>0?(unsigned)target->realm:0);
        str_append(meta,sizeof(meta),",\"pending\":");str_append(meta,sizeof(meta),target&&target->pending?"true":"false");
        str_append(meta,sizeof(meta),"}");out->kind=2;out->data=meta;out->length=str_len(meta);return 0;
    }
    if(ci_equal(op,"frame-focus")){if(target&&!target->disabled)js_frame_state->focus=target->id;return 0;}
    if(!ci_equal(op,"frame-post"))return -1;
    if(!target||target->disabled||!js_frame_attached(target))return 0;
    if(!bytes||size>1024U*1024U||js_frame_state->write-js_frame_state->read>=JS_MESSAGE_LIMIT||size>2U*1024U*1024U-js_frame_state->message_bytes)return -1;
    if(!ci_equal(text,"*")&&!ci_equal(text,"/")&&!ci_starts(text,"http://")&&!ci_starts(text,"https://"))return -1;
    u8* copy=js_kernel->mem_alloc(size);if(!copy)return -1;for(usize i=0;i<size;i++)copy[i]=bytes[i];
    struct JsMessage* message=&js_frame_state->messages[js_frame_state->write++%JS_MESSAGE_LIMIT];
    *message=(struct JsMessage){.source=source->id,.target=id,.realm=source->realm,.target_realm=target->realm,.bytes=copy,.size=size};
    str_copy(message->origin,source->origin,sizeof(message->origin));
    str_copy(message->target_origin,ci_equal(text,"/")?source->origin:text,sizeof(message->target_origin));
    js_frame_state->message_bytes+=size;return 0;
}
static int js_support_read(const char* path,char** text,usize* length) {
    usize got=0;if(js_kernel->fs_get_file_size(path,length)||!*length||*length>1024U*1024U)return -1;
    *text=js_kernel->mem_alloc(*length+1);if(!*text)return -1;
    if(js_kernel->fs_read_file(path,*text,*length,&got)||got!=*length)return -1;(*text)[*length]=0;return 0;
}
static int js_frames_init(void) {
    if(!js||js->version<3)return -1;
    js_frame_state=js_kernel->mem_alloc(sizeof(*js_frame_state));if(!js_frame_state)return -1;
    for(usize i=0;i<sizeof(*js_frame_state);i++)((u8*)js_frame_state)[i]=0;
    struct JsFrame* root=&js_frame_state->frames[0];root->scripts=1;str_copy(root->url,g_url,sizeof(root->url));js_frame_origin(g_url,root->origin,sizeof(root->origin));
    return js_support_read("/SDOS/PROGRAMS/BROWSER/CRYPTO.JS",&js_frame_state->crypto,&js_frame_state->crypto_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/FRAMES.JS",&js_frame_state->binding,&js_frame_state->binding_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/STREAMS.JS",&js_frame_state->streams,&js_frame_state->streams_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/NETWORK.JS",&js_frame_state->network,&js_frame_state->network_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/STORAGE.JS",&js_frame_state->storage,&js_frame_state->storage_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/WORKER.JS",&js_frame_state->worker,&js_frame_state->worker_size)||
        js_support_read("/SDOS/PROGRAMS/BROWSER/WEB.JS",&js_frame_state->web,&js_frame_state->web_size)?-1:0;
}
static int js_frame_bootstrap(struct JsFrame* f) {
    return js_eval_in(f->realm,js_frame_state->crypto,js_frame_state->crypto_size,"CRYPTO.JS")||
        js_eval_in(f->realm,js_frame_state->binding,js_frame_state->binding_size,"FRAMES.JS")||
        js_eval_in(f->realm,js_frame_state->streams,js_frame_state->streams_size,"STREAMS.JS")||
        js_eval_in(f->realm,js_frame_state->network,js_frame_state->network_size,"NETWORK.JS")||
        js_eval_in(f->realm,js_frame_state->storage,js_frame_state->storage_size,"STORAGE.JS")||
        js_eval_in(f->realm,js_frame_state->worker,js_frame_state->worker_size,"WORKER.JS")||
        js_eval_in(f->realm,js_frame_state->web,js_frame_state->web_size,"WEB.JS");
}
static void js_frames_free(void) {
    if(!js_frame_state)return;
    js_blob_free_all();
    while(js_frame_state->read!=js_frame_state->write)js_kernel->mem_free(js_frame_state->messages[js_frame_state->read++%JS_MESSAGE_LIMIT].bytes);
    for(unsigned i=1;i<JS_FRAME_LIMIT;i++)browser_dom_destroy(&js_frame_state->frames[i].document);
    js_kernel->mem_free(js_frame_state->binding);js_kernel->mem_free(js_frame_state->web);js_kernel->mem_free(js_frame_state->crypto);
    js_kernel->mem_free(js_frame_state->streams);js_kernel->mem_free(js_frame_state->network);js_kernel->mem_free(js_frame_state->storage);js_kernel->mem_free(js_frame_state->worker);
    js_kernel->mem_free(js_frame_state);js_frame_state=0;
}
static void js_frames_service(void);
