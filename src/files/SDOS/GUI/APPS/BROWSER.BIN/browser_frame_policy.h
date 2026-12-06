/* Enforce embedding restrictions before creating the child script context. */
static int js_frame_source_matches(const char* begin,const char* end,const char* document_url,const char* ancestor_url) {
    char source[BROWSER_URL_MAX];trim_copy(source,sizeof(source),begin,end);
    if(ci_equal(source,"*"))return ci_starts(ancestor_url,"http://")||ci_starts(ancestor_url,"https://");
    if(ci_equal(source,"'self'"))return resource_same_origin(document_url,ancestor_url);
    if(ci_equal(source,"https:")||ci_equal(source,"https://*"))return ci_starts(ancestor_url,"https://");
    if(ci_equal(source,"http:")||ci_equal(source,"http://*"))return ci_starts(ancestor_url,"http://");
    if(ci_starts(source,"http://")||ci_starts(source,"https://"))return resource_same_origin(source,ancestor_url);
    return 0;
}
static int js_frame_ancestors(const char* begin,const char* end,const char* url,struct JsFrame* parent) {
    for(unsigned depth=0;parent&&depth<JS_FRAME_LIMIT;depth++){
        int allowed=0;
        for(const char* p=begin;p<end;){while(p<end&&html_space(*p))p++;const char* token=p;while(p<end&&!html_space(*p))p++;
            if(p>token&&js_frame_source_matches(token,p,url,parent->url))allowed=1;}
        if(!allowed||parent->opaque)return 0;
        if(!parent->id)return 1;parent=js_frame_by_id(parent->parent);
    }
    return 0;
}
static int js_frame_headers_allowed(const struct HttpResponse* response,const char* url,struct JsFrame* parent) {
    const char* h=response->headers;usize at=0;int xfo=0,csp_ancestors=0;
    if(!h)return !response->headers_length;
    if(response->headers_length>32768)return 0;
    while(at<response->headers_length){
        usize start=at;while(at<response->headers_length&&h[at]!='\r'&&h[at]!='\n')at++;
        usize end=at,colon=start;while(colon<end&&h[colon]!=':')colon++;
        while(at<response->headers_length&&(h[at]=='\r'||h[at]=='\n'))at++;
        if(colon==end)continue;
        if(resource_name(h+start,colon-start,"x-frame-options")){
            char value[80];trim_copy(value,sizeof(value),h+colon+1,h+end);
            if(ci_equal(value,"sameorigin")){if(!xfo)xfo=1;}else xfo=2;
        }
        if(resource_name(h+start,colon-start,"content-security-policy")){
            const char* p=h+colon+1;const char* stop=h+end;
            while(p<stop){while(p<stop&&(html_space(*p)||*p==';'))p++;const char* name=p;
                while(p<stop&&!html_space(*p)&&*p!=';')p++;const char* value=p;while(p<stop&&*p!=';')p++;
                if(resource_name(name,(usize)(value-name),"frame-ancestors")){
                    csp_ancestors=1;if(!js_frame_ancestors(value,p,url,parent))return 0;
                }
            }
        }
    }
    if(csp_ancestors)return 1;
    if(xfo==2)return 0;
    if(xfo==1)return js_frame_ancestors("'self'","'self'"+6,url,parent);
    return 1;
}
