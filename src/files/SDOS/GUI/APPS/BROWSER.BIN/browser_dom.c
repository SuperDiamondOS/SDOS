#include "browser_dom.h"

#define DOM_CHUNK_SIZE 4096U
#define DOM_MAX_ATTRIBUTES 32768U

struct BrowserDomChunk {
    struct BrowserDomChunk* next;
    usize used;
    usize capacity;
    u8 data[1];
};

static char ascii_lower(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + ('a' - 'A'));
    return c;
}

static int char_equal_ci(char a, char b) {
    return ascii_lower(a) == ascii_lower(b);
}

static int string_equal_ci(const char* a, const char* b) {
    usize i = 0U;
    if (!a || !b) return 0;
    while (a[i] && b[i] && char_equal_ci(a[i], b[i])) i++;
    return a[i] == 0 && b[i] == 0;
}

static int starts_ci(const char* text, usize remaining, const char* wanted) {
    usize i = 0U;
    while (wanted[i]) {
        if (i >= remaining || !char_equal_ci(text[i], wanted[i])) return 0;
        i++;
    }
    return 1;
}

static int dom_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

static int name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == ':';
}

static void* dom_alloc(struct BrowserDomDocument* document, usize size) {
    struct BrowserDomChunk* chunk;
    usize aligned = (size + sizeof(usize)-1U) & ~(sizeof(usize)-1U);
    if (!document || !document->api || !document->api->mem_alloc || size == 0U) return 0;
    chunk = document->chunks;
    if (!chunk || chunk->used + aligned > chunk->capacity) {
        usize capacity = aligned > DOM_CHUNK_SIZE ? aligned : DOM_CHUNK_SIZE;
        usize total = sizeof(struct BrowserDomChunk) - 1U + capacity;
        if(total>16U*1024U*1024U-document->allocated)return 0;
        chunk = (struct BrowserDomChunk*)document->api->mem_alloc(total);
        if (!chunk) return 0;
        chunk->next = document->chunks;
        chunk->used = 0U;
        chunk->capacity = capacity;
        document->chunks = chunk;
        document->allocated += total;
    }
    {
        void* result = chunk->data + chunk->used;
        chunk->used += aligned;
        return result;
    }
}

static char* dom_string(struct BrowserDomDocument* document,
                        const char* begin, usize length, int lowercase) {
    char* result = (char*)dom_alloc(document, length + 1U);
    usize i;
    if (!result) return 0;
    for (i = 0U; i < length; i++) {
        result[i] = lowercase ? ascii_lower(begin[i]) : begin[i];
    }
    result[length] = 0;
    return result;
}

static struct BrowserDomNode* new_node(struct BrowserDomDocument* document,
                                       enum BrowserDomNodeType type) {
    struct BrowserDomNode* node;
    if (document->node_count >= BROWSER_DOM_MAX_NODES) {
        document->truncated = 1;
        return 0;
    }
    node = (struct BrowserDomNode*)dom_alloc(document, sizeof(*node));
    if (!node) {
        document->truncated = 1;
        return 0;
    }
    node->type = type;
    node->parent = 0;
    node->first_child = 0;
    node->last_child = 0;
    node->next_sibling = 0;
    node->first_attribute = 0;
    node->name = 0;
    node->text = 0;
    node->text_capacity=0;node->js_id=0;
    node->realm=0;node->shadow_root=node->tree_host=node->assigned_slot=node->assigned_next=0;
    document->node_count++;
    return node;
}

static void append_child(struct BrowserDomNode* parent, struct BrowserDomNode* child) {
    if (!parent || !child) return;
    child->parent = parent;
    if (parent->last_child) parent->last_child->next_sibling = child;
    else parent->first_child = child;
    parent->last_child = child;
}

static int append_text(struct BrowserDomDocument* document,
                       struct BrowserDomNode* parent,
                       const char* begin, usize length) {
    struct BrowserDomNode* node;
    if (length == 0U) return 1;
    node = new_node(document, BROWSER_DOM_TEXT);
    if (!node) return 0;
    node->text = dom_string(document, begin, length, 0);
    if (!node->text) return 0;
    append_child(parent, node);
    return 1;
}

static int add_attribute(struct BrowserDomDocument* document,
                         struct BrowserDomNode* node,
                         const char* name, usize name_length,
                         const char* value, usize value_length) {
    struct BrowserDomAttribute* attribute;
    struct BrowserDomAttribute* tail;
    if (document->attribute_count >= DOM_MAX_ATTRIBUTES) {
        document->truncated = 1;
        return 0;
    }
    attribute = (struct BrowserDomAttribute*)dom_alloc(document, sizeof(*attribute));
    if (!attribute) return 0;
    attribute->next = 0;
    attribute->name = dom_string(document, name, name_length, 1);
    attribute->value = dom_string(document, value, value_length, 0);
    attribute->capacity=value_length+1;
    if (!attribute->name || !attribute->value) return 0;
    if (!node->first_attribute) node->first_attribute = attribute;
    else {
        tail = node->first_attribute;
        while (tail->next) tail = tail->next;
        tail->next = attribute;
    }
    document->attribute_count++;
    return 1;
}

static usize text_length(const char* s){usize n=0;while(s&&s[n])n++;return n;}
struct BrowserDomNode* browser_dom_create(struct BrowserDomDocument* d,const char* name,int text) {
    struct BrowserDomNode* n=new_node(d,text?BROWSER_DOM_TEXT:BROWSER_DOM_ELEMENT);
    if(n)n->name=dom_string(d,name,text_length(name),1);
    return n;
}
int browser_dom_set_text(struct BrowserDomDocument* d,struct BrowserDomNode* n,const char* value) {
    usize len=text_length(value);if(len>1024U*1024U||!n)return -1;
    if(n->type!=BROWSER_DOM_TEXT&&n->type!=BROWSER_DOM_COMMENT) {
        if(n->first_child&&n->first_child==n->last_child&&n->first_child->type==BROWSER_DOM_TEXT)
            return browser_dom_set_text(d,n->first_child,value);
        struct BrowserDomNode* child=browser_dom_create(d,"#text",1);if(!child)return -1;child->realm=n->realm;
        for(struct BrowserDomNode* old=n->first_child;old;old=old->next_sibling)old->parent=0;
        n->first_child=n->last_child=0;append_child(n,child);n=child;
    }
    if(n->text_capacity<len+1) {
        usize cap=256;while(cap<len+1)cap*=2;
        char* next=dom_alloc(d,cap);if(!next)return -1;n->text=next;n->text_capacity=cap;
    }
    for(usize i=0;i<=len;i++)n->text[i]=value?value[i]:0;return 0;
}
int browser_dom_set_attribute(struct BrowserDomDocument* d,struct BrowserDomNode* n,const char* name,const char* value) {
    if(!n||!name||text_length(name)>128||text_length(value)>65536)return -1;
    struct BrowserDomAttribute** p=&n->first_attribute;
    while(*p&&!string_equal_ci((*p)->name,name))p=&(*p)->next;
    if(!value){if(*p)*p=(*p)->next;return 0;}
    usize len=text_length(value);
    if(!*p)return add_attribute(d,n,name,text_length(name),value,len)?0:-1;
    if((*p)->capacity<len+1) {
        usize cap=256;while(cap<len+1)cap*=2;
        char* next=dom_alloc(d,cap);if(!next)return -1;(*p)->value=next;(*p)->capacity=cap;
    }
    for(usize i=0;i<=len;i++)(*p)->value[i]=value[i];return 0;
}
void browser_dom_remove(struct BrowserDomNode* n) {
    if(!n||!n->parent)return;
    struct BrowserDomNode* parent=n->parent,*prev=0,*it=parent->first_child;
    while(it&&it!=n){prev=it;it=it->next_sibling;}
    if(!it)return;
    if(prev)prev->next_sibling=n->next_sibling;else parent->first_child=n->next_sibling;
    if(parent->last_child==n)parent->last_child=prev;
    n->parent=0;n->next_sibling=0;n->assigned_slot=n->assigned_next=0;
}
int browser_dom_append(struct BrowserDomNode* p,struct BrowserDomNode* n) {
    if(!p||!n||p->realm!=n->realm||n->tree_host)return -1;
    unsigned depth=0;
    for(struct BrowserDomNode* a=p;a;a=a->parent?a->parent:a->tree_host){if(a==n||++depth>BROWSER_DOM_MAX_DEPTH)return -1;}
    browser_dom_remove(n);append_child(p,n);return 0;
}
int browser_dom_insert(struct BrowserDomNode* parent,struct BrowserDomNode* node,struct BrowserDomNode* before) {
    if(!before)return browser_dom_append(parent,node);
    if(!parent||!node||before->parent!=parent||node->realm!=parent->realm||node->tree_host)return -1;
    if(node==before)return 0;
    unsigned depth=0;
    for(struct BrowserDomNode* a=parent;a;a=a->parent?a->parent:a->tree_host)if(a==node||++depth>BROWSER_DOM_MAX_DEPTH)return -1;
    browser_dom_remove(node);
    struct BrowserDomNode** link=&parent->first_child;
    while(*link&&*link!=before)link=&(*link)->next_sibling;
    if(!*link)return -1;
    node->parent=parent;node->next_sibling=before;*link=node;return 0;
}
static int void_element(const char* name) {
    return string_equal_ci(name, "area") || string_equal_ci(name, "base") ||
           string_equal_ci(name, "br") || string_equal_ci(name, "col") ||
           string_equal_ci(name, "embed") || string_equal_ci(name, "hr") ||
           string_equal_ci(name, "img") || string_equal_ci(name, "input") ||
           string_equal_ci(name, "link") || string_equal_ci(name, "meta") ||
           string_equal_ci(name, "param") || string_equal_ci(name, "source") ||
           string_equal_ci(name, "track") || string_equal_ci(name, "wbr");
}

static usize find_ci(const char* html, usize length, usize start, const char* wanted) {
    usize i;
    for (i = start; i < length; i++) {
        if (starts_ci(html + i, length - i, wanted)) return i;
    }
    return length;
}

int browser_dom_parse(struct BrowserDomDocument* document,
                      const struct KernelApi* api,
                      const char* html, usize length) {
    struct BrowserDomNode* stack[BROWSER_DOM_MAX_DEPTH];
    usize depth = 0U;
    usize i = 0U;
    if (!document || !api || !api->mem_alloc || !api->mem_free || !html) return -1;
    document->api = api;
    document->chunks = 0;
    document->root = 0;
    document->node_count = 0U;
    document->attribute_count = 0U;
    document->truncated = 0;
    document->allocated = 0;
    document->root = new_node(document, BROWSER_DOM_DOCUMENT);
    if (!document->root) {
        browser_dom_destroy(document);
        return -1;
    }
    stack[depth++] = document->root;

    while (i < length && !document->truncated) {
        if (html[i] != '<') {
            usize start = i;
            while (i < length && html[i] != '<') i++;
            if (!append_text(document, stack[depth - 1U], html + start, i - start)) break;
            continue;
        }
        if (starts_ci(html + i, length - i, "<!--")) {
            usize end = find_ci(html, length, i + 4U, "-->");
            i = end < length ? end + 3U : length;
            continue;
        }
        if (i + 1U < length && (html[i + 1U] == '!' || html[i + 1U] == '?')) {
            while (i < length && html[i] != '>') i++;
            if (i < length) i++;
            continue;
        }
        if (i + 1U < length && html[i + 1U] == '/') {
            usize p = i + 2U;
            usize name_start;
            usize name_length;
            usize level;
            while (p < length && dom_space(html[p])) p++;
            name_start = p;
            while (p < length && name_char(html[p])) p++;
            name_length = p - name_start;
            for (level = depth; level > 1U; level--) {
                struct BrowserDomNode* open = stack[level - 1U];
                usize n = 0U;
                while (n < name_length && open->name[n] &&
                       char_equal_ci(open->name[n], html[name_start + n])) n++;
                if (n == name_length && open->name[n] == 0) {
                    depth = level - 1U;
                    break;
                }
            }
            while (p < length && html[p] != '>') p++;
            i = p < length ? p + 1U : length;
            continue;
        }
        {
            usize p = i + 1U;
            usize name_start;
            usize name_length;
            int self_closing = 0;
            struct BrowserDomNode* node;
            while (p < length && dom_space(html[p])) p++;
            name_start = p;
            while (p < length && name_char(html[p])) p++;
            name_length = p - name_start;
            if (name_length == 0U) {
                if (!append_text(document, stack[depth - 1U], html + i, 1U)) break;
                i++;
                continue;
            }
            node = new_node(document, BROWSER_DOM_ELEMENT);
            if (!node) break;
            node->name = dom_string(document, html + name_start, name_length, 1);
            if (!node->name) break;
            append_child(stack[depth - 1U], node);
            while (p < length && html[p] != '>') {
                usize attr_start;
                usize attr_length;
                usize value_start;
                usize value_length = 0U;
                while (p < length && dom_space(html[p])) p++;
                if (p >= length || html[p] == '>') break;
                if (html[p] == '/') {
                    self_closing = 1;
                    p++;
                    continue;
                }
                attr_start = p;
                while (p < length && name_char(html[p])) p++;
                attr_length = p - attr_start;
                if (attr_length == 0U) {
                    p++;
                    continue;
                }
                while (p < length && dom_space(html[p])) p++;
                value_start = p;
                if (p < length && html[p] == '=') {
                    char quote = 0;
                    p++;
                    while (p < length && dom_space(html[p])) p++;
                    if (p < length && (html[p] == '\'' || html[p] == '"')) quote = html[p++];
                    value_start = p;
                    if (quote) {
                        while (p < length && html[p] != quote) p++;
                        value_length = p - value_start;
                        if (p < length) p++;
                    } else {
                        while (p < length && !dom_space(html[p]) && html[p] != '>') p++;
                        value_length = p - value_start;
                    }
                }
                if (!add_attribute(document, node, html + attr_start, attr_length,
                                   html + value_start, value_length)) break;
            }
            if (document->truncated) break;
            i = p < length ? p + 1U : length;
            if (browser_dom_is(node, "script") || browser_dom_is(node, "style")) {
                char closing[16];
                usize n = 0U;
                usize close;
                closing[n++] = '<';
                closing[n++] = '/';
                for (p = 0U; node->name[p] && n + 2U < sizeof(closing); p++) closing[n++] = node->name[p];
                closing[n] = 0;
                close = find_ci(html, length, i, closing);
                if (close > i && !append_text(document, node, html + i, close - i)) break;
                if (close < length) {
                    while (close < length && html[close] != '>') close++;
                    i = close < length ? close + 1U : length;
                } else i = length;
            } else if (!self_closing && !void_element(node->name)) {
                if (depth < BROWSER_DOM_MAX_DEPTH) stack[depth++] = node;
                else document->truncated = 1;
            }
        }
    }
    if (document->truncated) return 1;
    return 0;
}

void browser_dom_destroy(struct BrowserDomDocument* document) {
    struct BrowserDomChunk* chunk;
    if (!document) return;
    chunk = document->chunks;
    while (chunk) {
        struct BrowserDomChunk* next = chunk->next;
        if (document->api && document->api->mem_free) document->api->mem_free(chunk);
        chunk = next;
    }
    document->api = 0;
    document->chunks = 0;
    document->root = 0;
    document->node_count = 0U;
    document->attribute_count = 0U;
    document->truncated = 0;
}

const char* browser_dom_attr(const struct BrowserDomNode* node, const char* name) {
    struct BrowserDomAttribute* attribute;
    if (!node || !name) return 0;
    attribute = node->first_attribute;
    while (attribute) {
        if (string_equal_ci(attribute->name, name)) return attribute->value;
        attribute = attribute->next;
    }
    return 0;
}

int browser_dom_is(const struct BrowserDomNode* node, const char* name) {
    return node && node->type == BROWSER_DOM_ELEMENT && string_equal_ci(node->name, name);
}

static void append_node_text(const struct BrowserDomNode* node,
                             char* out, usize cap, usize* used) {
    const struct BrowserDomNode* child;
    usize i;
    if (!node || !out || !used || *used + 1U >= cap) return;
    if (node->type == BROWSER_DOM_TEXT && node->text) {
        for (i = 0U; node->text[i] && *used + 1U < cap; i++) out[(*used)++] = node->text[i];
        out[*used] = 0;
        return;
    }
    child = node->first_child;
    while (child && *used + 1U < cap) {
        append_node_text(child, out, cap, used);
        child = child->next_sibling;
    }
}

usize browser_dom_text(const struct BrowserDomNode* node, char* out, usize cap) {
    usize used = 0U;
    if (!out || cap == 0U) return 0U;
    out[0] = 0;
    append_node_text(node, out, cap, &used);
    return used;
}

const struct BrowserDomNode* browser_dom_scope(const struct BrowserDomNode* n) {
    for(unsigned depth=0;n&&n->parent&&depth<BROWSER_DOM_MAX_DEPTH;depth++)n=n->parent;
    return n;
}
int browser_dom_connected(const struct BrowserDomNode* n) {
    for(unsigned depth=0;n&&depth<BROWSER_DOM_MAX_DEPTH;depth++) {
        if(n->parent)n=n->parent;
        else if(n->tree_host)n=n->tree_host;
        else return n->type==BROWSER_DOM_DOCUMENT;
    }
    return 0;
}
int browser_dom_attach_shadow(struct BrowserDomNode* host,struct BrowserDomNode* root) {
    if(!host||!root||host==root||host->shadow_root||root->parent||root->tree_host||host->realm!=root->realm)return -1;
    root->type=BROWSER_DOM_FRAGMENT;root->tree_host=host;host->shadow_root=root;return 0;
}
static int slot_name_equal(const char* a,const char* b) {
    if(!a)a="";if(!b)b="";while(*a&&*a==*b){a++;b++;}return *a==*b;
}
static const struct BrowserDomNode* first_slot(const struct BrowserDomNode* n,const char* name,unsigned depth) {
    if(!n||depth>BROWSER_DOM_MAX_DEPTH)return 0;
    if(browser_dom_is(n,"slot")&&slot_name_equal(browser_dom_attr(n,"name"),name))return n;
    for(const struct BrowserDomNode* c=n->first_child;c;c=c->next_sibling){const struct BrowserDomNode* found=first_slot(c,name,depth+1);if(found)return found;}
    return 0;
}
const struct BrowserDomNode* browser_dom_render_first(const struct BrowserDomNode* node) {
    if(!node)return 0;
    if(node->shadow_root){for(struct BrowserDomNode* c=node->first_child;c;c=c->next_sibling)c->assigned_slot=c->assigned_next=0;return node->shadow_root->first_child;}
    if(browser_dom_is(node,"slot")) {
        const struct BrowserDomNode* root=browser_dom_scope(node);
        const struct BrowserDomNode* host=root?root->tree_host:0;
        const char* name=browser_dom_attr(node,"name");
        if(host&&host->shadow_root==root&&first_slot(root,name,0)==node) {
            struct BrowserDomNode *first=0,*last=0;
            for(struct BrowserDomNode* c=host->first_child;c;c=c->next_sibling) {
                if((c->type==BROWSER_DOM_ELEMENT||c->type==BROWSER_DOM_TEXT)&&slot_name_equal(browser_dom_attr(c,"slot"),name)) {
                    c->assigned_slot=(struct BrowserDomNode*)node;c->assigned_next=0;
                    if(last)last->assigned_next=c;else first=c;last=c;
                }
            }
            if(first)return first;
        }
    }
    return node->first_child;
}
const struct BrowserDomNode* browser_dom_render_next(const struct BrowserDomNode* node) {
    return node?(node->assigned_slot?node->assigned_next:node->next_sibling):0;
}
