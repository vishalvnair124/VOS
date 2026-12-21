#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool same_token(Token a,Token b) {
    return a.start&&b.start&&a.len==b.len&&memcmp(a.start,b.start,a.len)==0;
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
    if(class_find_decl(p,f->type))return 8;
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
    for(Class*c=child;c;c=c->base)if(c==base)return true;
    return false;
}

static Function *find_ancestor_method(Program*p,Class*c,Function*f) {
    for(Class*b=c->base;b;b=b->base)
        for(Function*m=p->functions;m;m=m->next)
            if(m->owner==b&&m->access!=ACCESS_PRIVATE&&!m->is_constructor&&!m->is_destructor&&
               same_token(m->name,f->name)&&params_same(m->params,f->params))return m;
    return NULL;
}

void resolve_program(Program*p) {
    uint32_t id=1;
    for(Class*c=p->classes;c;c=c->next){
        c->type_id=id++;
        if(c->base_name.start){
            c->base=class_find_decl(p,c->base_name);
            if(!c->base){fprintf(stderr,"line %zu: unknown base class '%.*s'\n",c->base_name.line,(int)c->base_name.len,c->base_name.start);exit(1);}
        }
    }
    for(Class*c=p->classes;c;c=c->next)layout_class(p,c,0);
    for(Struct*s=p->structs;s;s=s->next)layout_struct(p,s,0);
    for(Class*c=p->classes;c;c=c->next){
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
            if(f->is_override&&!inherited){
                fprintf(stderr,"line %zu: override does not match an inherited method\n",f->name.line);exit(1);
            }
            if(inherited&&f->access<inherited->access){
                fprintf(stderr,"line %zu: override cannot reduce member visibility\n",f->name.line);exit(1);
            }
            if(inherited&&!same_token(f->ret_type,inherited->ret_type)){
                fprintf(stderr,"line %zu: override must keep the inherited return type\n",f->name.line);exit(1);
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
    }
    for(Function*f=p->functions;f;f=f->next)
        if(!f->owner)
            for(Function*g=f->next;g;g=g->next)
                if(!g->owner&&same_token(g->name,f->name)&&params_same(g->params,f->params)){
                    fprintf(stderr,"line %zu: duplicate function overload signature\n",g->name.line);exit(1);
                }
}

