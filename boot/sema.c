#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool same_token(Token a,Token b) {
    return a.start&&b.start&&a.len==b.len&&memcmp(a.start,b.start,a.len)==0;
}

CollectionKind collection_kind(Token name) {
    if(tok_eq(name,"list"))return COLLECTION_LIST;
    if(tok_eq(name,"tuple"))return COLLECTION_TUPLE;
    if(tok_eq(name,"map"))return COLLECTION_MAP;
    if(tok_eq(name,"set"))return COLLECTION_SET;
    if(tok_eq(name,"stack"))return COLLECTION_STACK;
    if(tok_eq(name,"queue"))return COLLECTION_QUEUE;
    if(tok_eq(name,"circular_queue")||tok_eq(name,"cqueue"))return COLLECTION_CIRCULAR_QUEUE;
    if(tok_eq(name,"vring"))return COLLECTION_VRING;
    if(tok_eq(name,"ring"))return COLLECTION_RING;
    if(tok_eq(name,"linked_list"))return COLLECTION_LINKED_LIST;
    if(tok_eq(name,"circular_linked_list"))return COLLECTION_CIRCULAR_LINKED_LIST;
    return COLLECTION_NONE;
}

static Class *class_find_decl(Program*p,Token name) {
    for(Class*c=p->classes;c;c=c->next)if(same_token(c->name,name))return c;
    return NULL;
}

Struct *struct_find_decl(Program*p,Class*owner,Token name) {
    for(Class*c=owner;c;c=c->base)
        for(Struct*s=c->nested_structs;s;s=s->next)if(same_token(s->name,name))return s;
    for(Struct*s=p->structs;s;s=s->next)if(same_token(s->name,name))return s;
    for(Class*c=p->classes;c;c=c->next)
        for(Struct*s=c->nested_structs;s;s=s->next)if(same_token(s->name,name))return s;
    return NULL;
}

static size_t layout_struct(Program*,Struct*,unsigned);
static size_t field_type_size(Program*p,Class*owner,Field*f,unsigned depth) {
    if(!f->type.start)return 8;
    if(f->type.kind==TOK_VOID){
        fprintf(stderr,"line %zu: fields cannot have type 'void'\n",f->type.line);exit(1);
    }
    if(class_find_decl(p,f->type))return 8;
    for(EnumDecl*e=p->enums;e;e=e->next)if(same_token(e->name,f->type))return 8;
    f->struct_type=struct_find_decl(p,owner,f->type);
    if(f->struct_type)return layout_struct(p,f->struct_type,depth+1);
    if(f->type.kind==TOK_IDENT){
        fprintf(stderr,"line %zu: unknown field type '%.*s'\n",f->type.line,(int)f->type.len,f->type.start);exit(1);
    }
    return 8;
}

static size_t layout_struct(Program*p,Struct*s,unsigned depth) {
    if(s->layout_state==2)return s->size;
    if(s->layout_state==1||depth>64){
        fprintf(stderr,"line %zu: recursive struct value layout is not supported\n",s->name.line);exit(1);
    }
    s->layout_state=1;s->size=0;
    for(Field*f=s->fields;f;f=f->next){
        f->offset=s->size;f->size=field_type_size(p,s->owner,f,depth);
        s->size+=f->size;
    }
    s->layout_state=2;return s->size;
}

static size_t layout_class(Program*p,Class*c,unsigned depth) {
    if(c->layout_state==2)return c->size;
    if(c->layout_state==1||depth>64){
        fprintf(stderr,"line %zu: cyclic class inheritance\n",c->name.line);exit(1);
    }
    c->layout_state=1;
    c->size=c->base?layout_class(p,c->base,depth+1):16;
    for(Field*f=c->fields;f;f=f->next){
        f->offset=c->size;f->size=field_type_size(p,c,f,depth);
        c->size+=f->size;c->field_count++;
    }
    c->layout_state=2;return c->size;
}

bool params_same(Param*a,Param*b) {
    for(;a&&b;a=a->next,b=b->next)
        if((a->type.start||b->type.start)&&!same_token(a->type,b->type))return false;
    return !a&&!b;
}

bool is_subclass(Class*child,Class*base) {
    if(!child||!base)return false;
    if(child==base)return true;
    for(Class*c=child;c;c=c->base){
        if(c==base)return true;
        for(ClassBase*i=c->interfaces;i;i=i->next)
            if(is_subclass(i->klass,base))return true;
        for(ClassBase*i=c->interface_bases;i;i=i->next)
            if(is_subclass(i->klass,base))return true;
    }
    return false;
}

static Function *find_ancestor_method(Program*p,Class*c,Function*f) {
    for(Class*b=c->base;b;b=b->base)
        for(Function*m=p->functions;m;m=m->next)
            if(m->owner==b&&m->access!=ACCESS_PRIVATE&&!m->is_constructor&&!m->is_destructor&&
               same_token(m->name,f->name)&&params_same(m->params,f->params))return m;
    return NULL;
}

static Function *find_interface_method_in_tree(Program*p,Class*interface,Function*f,unsigned depth) {
    if(depth>64){fprintf(stderr,"line %zu: interface inheritance is too deep\n",interface->name.line);exit(1);}
    for(Function*m=p->functions;m;m=m->next)
        if(m->owner==interface&&m->is_abstract&&same_token(m->name,f->name)&&
           params_same(m->params,f->params))return m;
    for(ClassBase*i=interface->interface_bases;i;i=i->next){
        Function*m=find_interface_method_in_tree(p,i->klass,f,depth+1);
        if(m)return m;
    }
    return NULL;
}

static Function *find_interface_method(Program*p,Class*c,Function*f) {
    for(Class*owner=c;owner;owner=owner->base)
        for(ClassBase*i=owner->interfaces;i;i=i->next){
            Function*m=find_interface_method_in_tree(p,i->klass,f,0);
            if(m)return m;
        }
    return NULL;
}

static void validate_inheritance_graph(Class*c,unsigned depth) {
    if(depth>64){fprintf(stderr,"line %zu: inheritance chain is too deep\n",c->name.line);exit(1);}
    if(c->inheritance_state==2)return;
    if(c->inheritance_state==1){
        fprintf(stderr,"line %zu: cyclic class or interface inheritance\n",c->name.line);exit(1);
    }
    c->inheritance_state=1;
    if(c->base)validate_inheritance_graph(c->base,depth+1);
    for(ClassBase*i=c->interfaces;i;i=i->next)validate_inheritance_graph(i->klass,depth+1);
    for(ClassBase*i=c->interface_bases;i;i=i->next)validate_inheritance_graph(i->klass,depth+1);
    c->inheritance_state=2;
}

static Function *class_implementation(Program*p,Class*c,Function*method) {
    for(Class*owner=c;owner;owner=owner->base)
        for(Function*f=p->functions;f;f=f->next)
            if(f->owner==owner&&!f->is_constructor&&!f->is_destructor&&!f->is_abstract&&
               same_token(f->name,method->name)&&params_same(f->params,method->params))return f;
    return NULL;
}

static void check_interface_contract(Program*p,Class*concrete,Class*interface,unsigned depth) {
    if(depth>64){fprintf(stderr,"line %zu: interface inheritance is too deep\n",interface->name.line);exit(1);}
    for(Function*m=p->functions;m;m=m->next){
        if(m->owner!=interface||!m->is_abstract)continue;
        Function*impl=class_implementation(p,concrete,m);
        if(!impl||impl->access!=ACCESS_PUBLIC||impl->is_static){
            fprintf(stderr,"line %zu: class '%.*s' must provide public method '%.*s' for interface '%.*s'\n",
                    concrete->name.line,(int)concrete->name.len,concrete->name.start,
                    (int)m->name.len,m->name.start,(int)interface->name.len,interface->name.start);exit(1);
        }
        if(!same_token(impl->ret_type,m->ret_type)){
            fprintf(stderr,"line %zu: method '%.*s' return type does not match interface '%.*s'\n",
                    impl->name.line,(int)impl->name.len,impl->name.start,
                    (int)interface->name.len,interface->name.start);exit(1);
        }
    }
    for(ClassBase*i=interface->interface_bases;i;i=i->next)
        check_interface_contract(p,concrete,i->klass,depth+1);
}

void resolve_program(Program*p) {
    uint32_t id=1;
    for(Class*c=p->classes;c;c=c->next){
        c->type_id=id++;
        if(c->base_name.start){
            c->base=class_find_decl(p,c->base_name);
            if(!c->base){fprintf(stderr,"line %zu: unknown base class '%.*s'\n",c->base_name.line,(int)c->base_name.len,c->base_name.start);exit(1);}
            if(c->is_interface||c->base->is_interface){
                fprintf(stderr,"line %zu: classes extend classes; interfaces extend interfaces\n",c->base_name.line);exit(1);
            }
        }
        for(ClassBase*i=c->interfaces;i;i=i->next){
            i->klass=class_find_decl(p,i->name);
            if(!i->klass){fprintf(stderr,"line %zu: unknown interface '%.*s'\n",i->name.line,(int)i->name.len,i->name.start);exit(1);}
            if(!i->klass->is_interface){fprintf(stderr,"line %zu: '%.*s' is not an interface\n",i->name.line,(int)i->name.len,i->name.start);exit(1);}
        }
        for(ClassBase*i=c->interface_bases;i;i=i->next){
            i->klass=class_find_decl(p,i->name);
            if(!i->klass){fprintf(stderr,"line %zu: unknown interface '%.*s'\n",i->name.line,(int)i->name.len,i->name.start);exit(1);}
            if(!i->klass->is_interface){fprintf(stderr,"line %zu: interface can extend only another interface\n",i->name.line);exit(1);}
        }
    }
    for(Class*c=p->classes;c;c=c->next)validate_inheritance_graph(c,0);
    for(Class*c=p->classes;c;c=c->next)layout_class(p,c,0);
    for(Struct*s=p->structs;s;s=s->next)layout_struct(p,s,0);
    for(Class*c=p->classes;c;c=c->next){
        if(c->is_interface){
            for(Function*f=p->functions;f;f=f->next){
                if(f->owner!=c)continue;
                for(Function*g=f->next;g;g=g->next)
                    if(g->owner==c&&same_token(g->name,f->name)&&params_same(g->params,f->params)){
                        fprintf(stderr,"line %zu: duplicate interface method signature\n",g->name.line);exit(1);
                    }
            }
            continue;
        }
        for(Function*f=p->functions;f;f=f->next){
            if(f->owner!=c)continue;
            if(f->is_constructor){
                for(Function*g=f->next;g;g=g->next)
                    if(g->owner==c&&g->is_constructor&&params_same(g->params,f->params)){
                        fprintf(stderr,"line %zu: duplicate constructor overload signature\n",g->name.line);exit(1);
                    }
                continue;
            }
            if(f->is_destructor)continue;
            Function*inherited=find_ancestor_method(p,c,f);
            Function*interface_method=find_interface_method(p,c,f);
            if(f->is_override&&!inherited&&!interface_method){
                fprintf(stderr,"line %zu: override does not match an inherited method\n",f->name.line);exit(1);
            }
            if(inherited&&f->access<inherited->access){
                fprintf(stderr,"line %zu: override cannot reduce member visibility\n",f->name.line);exit(1);
            }
            if(inherited&&!same_token(f->ret_type,inherited->ret_type)){
                fprintf(stderr,"line %zu: override must keep the inherited return type\n",f->name.line);exit(1);
            }
            if(interface_method&&!same_token(f->ret_type,interface_method->ret_type)){
                fprintf(stderr,"line %zu: method return type does not match the interface declaration\n",f->name.line);exit(1);
            }
            if(inherited&&!f->is_override){
                fprintf(stderr,"line %zu: overriding method must use 'override'\n",f->name.line);exit(1);
            }
            for(Function*g=f->next;g;g=g->next){
                if(g->owner==c&&!g->is_constructor&&!g->is_destructor&&
                   same_token(g->name,f->name)&&params_same(g->params,f->params)){
                    fprintf(stderr,"line %zu: duplicate method overload signature\n",g->name.line);exit(1);
                }
            }
        }
        for(Class*owner=c;owner;owner=owner->base)
            for(ClassBase*i=owner->interfaces;i;i=i->next)
                check_interface_contract(p,c,i->klass,0);
    }
    for(Function*f=p->functions;f;f=f->next)
        if(!f->owner)
            for(Function*g=f->next;g;g=g->next)
                if(!g->owner&&same_token(g->name,f->name)&&params_same(g->params,f->params)){
                    fprintf(stderr,"line %zu: duplicate function overload signature\n",g->name.line);exit(1);
                }
}

