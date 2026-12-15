/* Bounded selector matching. Unsupported pseudo-elements/states do not match
   the real element: treating ::before as its parent changes entire pages. */
static int selector_matches(const struct BrowserDomNode*,const char*);
static const struct BrowserDomNode* previous_element(const struct BrowserDomNode* node) {
    const struct BrowserDomNode* previous=0;
    if(node->parent)for(const struct BrowserDomNode* c=node->parent->first_child;c&&c!=node;c=c->next_sibling)
        if(c->type==BROWSER_DOM_ELEMENT)previous=c;
    return previous;
}
static int selector_compound(const struct BrowserDomNode* node,const char* s) {
    if(*s=='*')s++;
    else if(*s!='.'&&*s!='#'&&*s!='['&&*s!=':') {
        const char* start=s;
        while(*s&&*s!='.'&&*s!='#'&&*s!='['&&*s!=':')s++;
        if(!selector_span_equal(start,s,node->name))return 0;
    }
    while(*s) {
        char kind=*s++;
        if(kind=='.'||kind=='#') {
            const char* start=s;
            while(*s&&*s!='.'&&*s!='#'&&*s!='['&&*s!=':')s++;
            char name[80];trim_copy(name,sizeof(name),start,s);
            if(kind=='.'?!class_has(browser_dom_attr(node,"class"),name):!selector_span_equal(start,s,browser_dom_attr(node,"id")))return 0;
        } else if(kind=='[') {
            const char* start=s;while(*s&&*s!='='&&*s!=']')s++;
            char name[64];trim_copy(name,sizeof(name),start,s);
            const char* value=browser_dom_attr(node,name);if(!value)return 0;
            if(*s=='=') {
                s++;char quote=(*s=='\''||*s=='"')?*s++:0;start=s;
                while(*s&&(quote?*s!=quote:*s!=']'))s++;
                if(!selector_span_equal(start,s,value))return 0;
                if(quote&&*s)s++;
            }
            if(*s++!=']')return 0;
        } else if(kind==':') {
            const char* start=s;while(*s&&*s!='('&&*s!=':'&&*s!='.'&&*s!='#')s++;
            char name[64];trim_copy(name,sizeof(name),start,s);
            if(ci_equal(name,"root")) {if(!node->parent||node->parent->type!=BROWSER_DOM_DOCUMENT)return 0;}
            else if(ci_equal(name,"first-child")) {if(previous_element(node))return 0;}
            /* WEB.JS reflects these control states to attributes. */
            else if(ci_equal(name,"checked")) {if(!browser_dom_attr(node,"checked")&&!browser_dom_attr(node,"selected"))return 0;}
            else if(ci_equal(name,"disabled")) {if(!browser_dom_attr(node,"disabled"))return 0;}
            else if(ci_equal(name,"enabled")) {if(browser_dom_attr(node,"disabled"))return 0;}
            else if(ci_equal(name,"last-child")) {for(const struct BrowserDomNode* c=node->next_sibling;c;c=c->next_sibling)if(c->type==BROWSER_DOM_ELEMENT)return 0;}
            else if(ci_equal(name,"not")&&*s=='(') {
                start=++s;while(*s&&*s!=')')s++;
                char inner[80];trim_copy(inner,sizeof(inner),start,s);
                if(*s++!=')'||selector_matches(node,inner))return 0;
            } else return 0;
        } else return 0;
    }
    return 1;
}
static int selector_matches(const struct BrowserDomNode* node,const char* selector) {
    if(!node||node->type!=BROWSER_DOM_ELEMENT||!selector||!*selector)return 0;
    char text[BROWSER_CSS_SELECTOR_MAX];trim_copy(text,sizeof(text),selector,selector+str_len(selector));
    int split=-1,depth=0;char quote=0;
    for(int i=0;text[i];i++) {
        char c=text[i];
        if(quote){if(c==quote)quote=0;continue;}
        if(c=='\''||c=='"'){quote=c;continue;}
        if(c=='['||c=='(')depth++;
        else if(c==']'||c==')')depth--;
        else if(!depth&&(html_space(c)||c=='>'||c=='+'||c=='~'))split=i;
    }
    if(split<0)return selector_compound(node,text);
    char* tail=text+split+1;while(html_space(*tail))tail++;
    if(!*tail||!selector_compound(node,tail))return 0;
    int end=split;while(end>=0&&html_space(text[end]))end--;
    char relation=' ';
    if(end>=0&&(text[end]=='>'||text[end]=='+'||text[end]=='~'))relation=text[end--];
    while(end>=0&&html_space(text[end]))end--;
    text[end+1]=0;if(!text[0])return 0;
    if(relation=='>')return selector_matches(node->parent,text);
    if(relation=='+'||relation=='~') {
        for(const struct BrowserDomNode* p=previous_element(node);p;p=previous_element(p)) {
            if(selector_matches(p,text))return 1;
            if(relation=='+')break;
        }
    }else for(const struct BrowserDomNode* p=node->parent;p;p=p->parent)if(selector_matches(p,text))return 1;
    return 0;
}
