/* Single-inheritance object model. Attribute dictionaries are ordinary Env
 * bindings; methods retain their defining class for zero-argument super(). */
static int subclass(Object* child, Object* parent) {
    for (; child; child = child->base) if (child == parent) return 1;
    return 0;
}
static Binding* class_find(Object* klass, const char* name, unsigned length) {
    for (; klass; klass = klass->base) {
        Binding* b = find(klass->closure, name, length);
        if (b) return b;
    }
    return 0;
}
static Value method_bind(Runtime* r, Value function, Value self) {
    Value method = object(r, V_METHOD);
    if (r->failed) return none;
    method.object->items = py_alloc(r, 2 * sizeof(Value));
    if (r->failed) return none;
    method.object->items[0] = function; method.object->items[1] = self;
    return method;
}
static Value class_attr(Runtime* r, Value value, const char* name, unsigned length, int required) {
    Object* klass = value.type == V_CLASS ? value.object : value.object->klass;
    if (py_equal_text(name, length, "__class__", 9) && value.type == V_INSTANCE)
        return (Value){V_CLASS, 0, klass, 0};
    if (value.type == V_CLASS && py_equal_text(name, length, "__name__", 8))
        return string(r, klass->text, klass->length);
    Binding* b = value.type == V_INSTANCE ? find(value.object->closure, name, length) : 0;
    if (b) return b->value;
    b = class_find(klass, name, length);
    if (b) {
        if (b->value.type == V_FUNCTION && value.type != V_CLASS)
            return method_bind(r, b->value, value.type == V_SUPER ? value.object->items[0] : value);
        return b->value;
    }
    /* __getattr__ runs only for names found nowhere else (computed attributes
       such as pyserial's in_waiting). */
    int dunder = length > 4 && name[0] == '_' && name[1] == '_' && name[length - 1] == '_' && name[length - 2] == '_';
    if (value.type == V_INSTANCE && !dunder) {
        b = class_find(klass, "__getattr__", 11);
        if (b && b->value.type == V_FUNCTION) {
            Value key = string(r, name, length);
            if (r->failed) return none;
            return special(r, value, "__getattr__", &key, 1);
        }
    }
    if (required) fail(r, "AttributeError", "object attribute not found");
    return (Value){V_UNBOUND, 0, 0, 0};
}
static Value special(Runtime* r, Value self, const char* name, Value* args, unsigned count) {
    /* Special methods are resolved on the class, not mutable instance fields. */
    Binding* b = class_find(self.object->klass, name, py_length(name));
    if (!b) { fail(r, "TypeError", "required special method is not defined"); return none; }
    Value method = b->value.type == V_FUNCTION ? method_bind(r, b->value, self) : b->value;
    Node* names[PY_ARGS_MAX] = {0};
    if (!enter(r)) return none;
    Value result = invoke(r, method, args, names, count);
    r->depth--; return result;
}
static Value class_invoke(Runtime* r, Value value, Value* args, Node** names, unsigned count) {
    if (!enter(r)) return none;
    Value result = none;
    if (value.type == V_METHOD) {
        if (count >= PY_ARGS_MAX) fail(r, "TypeError", "too many method arguments");
        else {
            Value expanded[PY_ARGS_MAX]; Node* keys[PY_ARGS_MAX] = {0};
            expanded[0] = value.object->items[1];
            for (unsigned i = 0; i < count; i++) { expanded[i+1] = args[i]; keys[i+1] = names ? names[i] : 0; }
            result = invoke(r, value.object->items[0], expanded, keys, count + 1);
        }
    } else {
        result = object(r, V_INSTANCE);
        if (!r->failed) {
            result.object->klass = value.object;
            result.object->closure = py_alloc(r, sizeof(Env));
        }
        if (!r->failed) {
            Value init = class_attr(r, result, "__init__", 8, 0);
            if (init.type != V_UNBOUND) {
                Value returned = invoke(r, init, args, names, count);
                if (!r->failed && returned.type != V_NONE) fail(r, "TypeError", "__init__ must return None");
            } else if (count) fail(r, "TypeError", "class has no initializer accepting arguments");
        }
    }
    r->depth--; return result;
}
static int class_test(Runtime* r, Value value, Value types, int depth, int is_subclass) {
    if (depth > PY_DEPTH_MAX) { fail(r, "RecursionError", "class tuple is nested too deeply"); return 0; }
    if (types.type == V_TUPLE) {
        for (unsigned i = 0; i < types.object->length && !r->failed; i++)
            if (class_test(r, value, types.object->items[i], depth + 1, is_subclass)) return 1;
        return 0;
    }
    if (types.type == V_BUILTIN) {
        int result = pg_isinstance(value, types);
        if (result >= 0 && !is_subclass) return result;
        int id = types.number;
        int kind = id==B_INT?V_INT:id==B_BOOL?V_BOOL:id==B_FLOAT?V_FLOAT:id==B_STR?V_STRING:
            id==B_LIST?V_LIST:id==B_TUPLE?V_TUPLE:id==B_DICT?V_DICT:id==B_BYTES?V_BYTES:id==B_RANGE?V_RANGE:id==B_TYPE?V_CLASS:-1;
        if(kind<0) {fail(r,"TypeError","isinstance requires a type");return 0;}
        if(is_subclass) {
            if(value.type==V_CLASS)return 0;
            if(value.type!=V_BUILTIN){fail(r,"TypeError","issubclass requires a class");return 0;}
            return value.number==id || (value.number==B_BOOL && id==B_INT);
        }
        return value.type==kind || (kind==V_INT && value.type==V_BOOL);
    }
    if (types.type != V_CLASS) { fail(r, "TypeError", "class check requires a class"); return 0; }
    if (is_subclass) {
        if(value.type==V_BUILTIN && types.object==r->object_class) {
            int id=value.number;
            if(id==B_INT || id==B_BOOL || id==B_FLOAT || id==B_STR || id==B_LIST || id==B_TUPLE || id==B_DICT || id==B_BYTES || id==B_RANGE || id==B_TYPE)return 1;
        }
        if (value.type != V_CLASS) { fail(r, "TypeError", "issubclass requires a class"); return 0; }
        return subclass(value.object, types.object);
    }
    if (types.object == r->object_class) return 1;
    return value.type == V_INSTANCE && subclass(value.object->klass, types.object);
}
static Value class_builtin(Runtime* r, int id, Value* args, unsigned count) {
    if (id == B_TYPE) {
        if(!argc_check(r,count,1,1))return none;
        Value v=args[0];if(v.type==V_INSTANCE)return (Value){V_CLASS,0,v.object->klass,0};
        if(v.type>=V_PG_RECT)return pg_type(v);
        int type=v.type==V_INT?B_INT:v.type==V_BOOL?B_BOOL:v.type==V_FLOAT?B_FLOAT:v.type==V_STRING?B_STR:
            v.type==V_LIST?B_LIST:v.type==V_TUPLE?B_TUPLE:v.type==V_DICT?B_DICT:v.type==V_BYTES?B_BYTES:v.type==V_RANGE?B_RANGE:
            v.type==V_CLASS?B_TYPE:0;
        if(type)return (Value){V_BUILTIN,type,0,0};
        fail(r,"NotImplementedError","type() for this runtime object is not implemented");return none;
    }
    if (id == B_SUPER) {
        if (!argc_check(r, count, 0, 2) || count == 1) { fail(r, "TypeError", "super needs zero or two arguments"); return none; }
        Object* owner = count ? args[0].type == V_CLASS ? args[0].object : 0 : r->method_class;
        Value self = count ? args[1] : r->method_self;
        if (!owner || self.type != V_INSTANCE || !subclass(self.object->klass, owner)) {
            fail(r, "TypeError", "super requires a method instance and its class"); return none;
        }
        Value proxy = object(r, V_SUPER);
        if (!r->failed) { proxy.object->klass = owner->base; proxy.object->items = py_alloc(r, sizeof(Value)); }
        if (!r->failed) proxy.object->items[0] = self;
        return proxy;
    }
    if (id == B_ISINSTANCE || id == B_ISSUBCLASS) {
        if (!argc_check(r, count, 2, 2)) return none;
        return boolean(class_test(r, args[0], args[1], 0, id == B_ISSUBCLASS));
    }
    if (id == B_CALLABLE || id == B_REPR) {
        if (!argc_check(r, count, 1, 1)) return none;
        Value v = args[0];
        if (id == B_CALLABLE) return boolean(v.type == V_FUNCTION || v.type == V_METHOD || v.type == V_BUILTIN ||
            v.type == V_NATIVE || v.type == V_CLASS || v.type == V_EXCEPTION_TYPE ||
            (v.type == V_INSTANCE && class_find(v.object->klass, "__call__", 8)));
        Writer w = {r, 0, 0, 64}; Object* ancestors[PY_DEPTH_MAX];
        w.data = py_alloc(r, w.capacity); if (r->failed) return none;
        display(&w, v, 1, ancestors, 0);
        return r->failed ? none : string(r, w.data, w.used);
    }
    if (!argc_check(r, count, id == B_SETATTR ? 3 : 2, id == B_HASATTR ? 2 : 3)) return none;
    const char* name; if (!c_text(r, args[1], &name)) return none;
    Value v = args[0]; unsigned length = py_length(name);
    if (id == B_SETATTR) {
        if (v.type != V_CLASS && v.type != V_INSTANCE && v.type != V_MODULE) fail(r, "TypeError", "object has no writable attributes");
        else if (py_equal_text(name, length, "__class__", 9)) fail(r, "NotImplementedError", "changing __class__ is not supported");
        else set(r, v.object->closure, name, length, args[2]);
        return none;
    }
    Value found = {V_UNBOUND, 0, 0, 0};
    if (v.type == V_CLASS || v.type == V_INSTANCE || v.type == V_SUPER) found = class_attr(r, v, name, length, 0);
    else if (v.type == V_MODULE) { Binding* b = find(v.object->closure, name, length); if (b) found = b->value; }
    if (id == B_HASATTR) return boolean(found.type != V_UNBOUND);
    if (found.type != V_UNBOUND) return found;
    if (count == 3) return args[2];
    fail(r, "AttributeError", "object attribute not found"); return none;
}
static void execute_class(Runtime* r, Env* outer, Node* node) {
    Value base = node->a ? eval(r, outer, node->a) : (Value){V_CLASS, 0, r->object_class, 0};
    if (r->failed) return;
    if (base.type != V_CLASS) { fail(r, "TypeError", "base must be a user class or object"); return; }
    int depth = 0;
    for (Object* p = base.object; p; p = p->base) if (++depth >= PY_DEPTH_MAX) {
        fail(r, "RecursionError", "inheritance depth limit exceeded"); return;
    }
    Value klass = object(r, V_CLASS);
    if (r->failed) return;
    klass.object->closure = py_alloc(r, sizeof(Env));
    Value name = string(r, node->text, node->length);
    if (r->failed) return;
    klass.object->text = name.object->text; klass.object->length = node->length;
    klass.object->base = base.object;
    klass.object->closure->parent = outer->class_owner ? outer->parent : outer;
    klass.object->closure->class_owner = klass.object;
    execute(r, klass.object->closure, node->b);
    if (!r->failed) set(r, outer, node->text, node->length, klass);
}
static void init_classes(Runtime* r) {
    Value base = object(r, V_CLASS);
    if (r->failed) return;
    base.object->text = "object"; base.object->length = 6;
    base.object->closure = py_alloc(r, sizeof(Env));
    if (r->failed) return;
    r->object_class = base.object;
    set(r, r->builtins, "object", 6, base);
    Value init=object(r,V_FUNCTION);
    Node *definition=py_alloc(r,sizeof(Node)), *self=py_alloc(r,sizeof(Node));
    if(r->failed)return;
    self->text="self";self->length=4;definition->a=self;
    init.object->function=definition;init.object->closure=r->builtins;init.object->owner=base.object;
    set(r,base.object->closure,"__init__",8,init);
}
