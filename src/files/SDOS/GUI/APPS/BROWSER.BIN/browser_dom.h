#ifndef SDOS_BROWSER_DOM_H
#define SDOS_BROWSER_DOM_H

#include "user_api.h"

#define BROWSER_DOM_MAX_DEPTH 64U
#define BROWSER_DOM_MAX_NODES 8192U

enum BrowserDomNodeType {
    BROWSER_DOM_DOCUMENT = 0,
    BROWSER_DOM_ELEMENT = 1,
    BROWSER_DOM_TEXT = 2,
    BROWSER_DOM_FRAGMENT = 3,
    BROWSER_DOM_COMMENT = 4
};

struct BrowserDomAttribute {
    struct BrowserDomAttribute* next;
    char* name;
    char* value;
    usize capacity;
};

struct BrowserDomNode {
    enum BrowserDomNodeType type;
    struct BrowserDomNode* parent;
    struct BrowserDomNode* first_child;
    struct BrowserDomNode* last_child;
    struct BrowserDomNode* next_sibling;
    struct BrowserDomAttribute* first_attribute;
    char* name;
    char* text;
    usize text_capacity;
    unsigned js_id;
    int realm;
    struct BrowserDomNode* shadow_root;
    struct BrowserDomNode* tree_host;
    struct BrowserDomNode* assigned_slot;
    struct BrowserDomNode* assigned_next;
};

struct BrowserDomChunk;

struct BrowserDomDocument {
    const struct KernelApi* api;
    struct BrowserDomChunk* chunks;
    struct BrowserDomNode* root;
    usize node_count;
    usize attribute_count;
    int truncated;
    usize allocated;
};

int browser_dom_parse(struct BrowserDomDocument* document,
                      const struct KernelApi* api,
                      const char* html, usize length);
void browser_dom_destroy(struct BrowserDomDocument* document);
const char* browser_dom_attr(const struct BrowserDomNode* node, const char* name);
int browser_dom_is(const struct BrowserDomNode* node, const char* name);
usize browser_dom_text(const struct BrowserDomNode* node, char* out, usize cap);
struct BrowserDomNode* browser_dom_create(struct BrowserDomDocument*,const char*,int);
int browser_dom_set_text(struct BrowserDomDocument*,struct BrowserDomNode*,const char*);
int browser_dom_set_attribute(struct BrowserDomDocument*,struct BrowserDomNode*,const char*,const char*);
int browser_dom_append(struct BrowserDomNode*,struct BrowserDomNode*);
int browser_dom_insert(struct BrowserDomNode*,struct BrowserDomNode*,struct BrowserDomNode*);
void browser_dom_remove(struct BrowserDomNode*);
const struct BrowserDomNode* browser_dom_scope(const struct BrowserDomNode*);
int browser_dom_connected(const struct BrowserDomNode*);
int browser_dom_attach_shadow(struct BrowserDomNode*,struct BrowserDomNode*);
const struct BrowserDomNode* browser_dom_render_first(const struct BrowserDomNode*);
const struct BrowserDomNode* browser_dom_render_next(const struct BrowserDomNode*);

#endif
