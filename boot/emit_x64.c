#define _DEFAULT_SOURCE
#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void emit_u8(CodeBuf*c,uint8_t v){if(c->len>=c->cap){fprintf(stderr,"error: code buffer full\n");exit(1);}c->buf[c->len++]=v;}
static void emit_u32(CodeBuf*c,uint32_t v){for(int i=0;i<4;i++)emit_u8(c,(uint8_t)(v>>(i*8))); }
static void emit_i32(CodeBuf*c,int32_t v){emit_u32(c,(uint32_t)v);}
static void emit_u64(CodeBuf*c,uint64_t v){for(int i=0;i<8;i++)emit_u8(c,(uint8_t)(v>>(i*8))); }

#define MAX_SYMS 128
#define MAX_STRINGS 128
#define MAX_INPUT_TEMPS 48
typedef struct {
    const char*name; size_t len; int32_t off,len_off;
    Token type, element_type, key_type;
    bool is_object,is_array,is_owned;
} VSym;
typedef struct { VSym items[MAX_SYMS]; size_t count; int32_t next_off; } SymTable;
static Class *class_find(Program*p,Token name) {
    for(Class*c=p->classes;c;c=c->next)
        if(c->name.len==name.len&&memcmp(c->name.start,name.start,name.len)==0)return c;
    return NULL;
}
static EnumDecl *enum_find(Program*p,Token name) {
    for(EnumDecl*e=p->enums;e;e=e->next)if(same_token(e->name,name))return e;
    return NULL;
}
static EnumValue *enum_value_find(EnumDecl*e,Token name) {
    for(EnumValue*v=e?e->values:NULL;v;v=v->next)if(same_token(v->name,name))return v;
    return NULL;
}
static VSym *sym_find(SymTable*s,Token name) {
    for(size_t i=0;i<s->count;i++)if(s->items[i].len==name.len&&memcmp(s->items[i].name,name.start,name.len)==0)return &s->items[i];
    return NULL;
}
static VSym *sym_add(SymTable*s,Token name) {
    if(s->count>=MAX_SYMS){fprintf(stderr,"error: too many variables\n");exit(1);}
    if(sym_find(s,name)){fprintf(stderr,"line %zu: variable already defined\n",name.line);exit(1);}
    VSym*v=&s->items[s->count++];memset(v,0,sizeof(*v));v->name=name.start;v->len=name.len;
    s->next_off+=8;v->off=s->next_off;return v;
}
static VSym *sym_add_typed(SymTable*s,Token name,Token type,Program*p) {
    VSym*v=sym_add(s,name);v->type=type;
    if(type.start&&class_find(p,type))v->is_object=true;
    return v;
}
static int32_t sym_add_len_slot(SymTable*s,VSym*v) {
    s->next_off+=8;v->len_off=s->next_off;v->is_array=true;return v->len_off;
}

typedef struct { size_t patch_pos; const char*data; size_t len; } StringFix;
typedef struct { StringFix items[MAX_STRINGS];size_t count; } StringPool;
typedef struct { Function*target;size_t patch_pos; } CallFix;
typedef struct { CallFix items[256];size_t count;} CallFixPool;
typedef struct { size_t patch_pos; size_t slot; } StaticFix;
typedef struct { StaticFix items[256];size_t count; } StaticPool;
typedef struct { size_t breaks[256]; size_t break_count; size_t continues[256]; size_t continue_count; } LoopCtx;

static void patch_jump(CodeBuf*c,size_t patch) {
    int32_t disp=(int32_t)(c->len-(patch+5));if(c->buf[patch]==0x0F)disp=(int32_t)(c->len-(patch+6));
    size_t pos=patch+(c->buf[patch]==0x0F?2:1);memcpy(c->buf+pos,&disp,4);
}
static void emit_division_by_zero_check(CodeBuf*c) {
    static const char message[]="Runtime error: division or modulo by zero\n";
    emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC9);
    size_t nonzero=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0xB8);emit_u32(c,1);
    emit_u8(c,0xBF);emit_u32(c,2);
    emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x35);
    size_t message_disp=c->len;emit_i32(c,0);
    emit_u8(c,0xBA);emit_u32(c,(uint32_t)(sizeof(message)-1));
    emit_u8(c,0x0F);emit_u8(c,0x05);
    emit_u8(c,0xB8);emit_u32(c,60);
    emit_u8(c,0xBF);emit_u32(c,1);
    emit_u8(c,0x0F);emit_u8(c,0x05);
    emit_u8(c,0x0F);emit_u8(c,0x0B);
    size_t message_pos=c->len;
    int32_t message_offset=(int32_t)(message_pos-(message_disp+4));
    memcpy(c->buf+message_disp,&message_offset,sizeof(message_offset));
    for(size_t i=0;i<sizeof(message)-1;i++)emit_u8(c,(uint8_t)message[i]);
    patch_jump(c,nonzero);
}
typedef struct {
    CodeBuf*cb;SymTable*st;StringPool*sp;CallFixPool*calls;StaticPool*statics;LoopCtx*loop;
    Arena*arena;Program*program;Function*function;Class*current_class;
    Expr*input_exprs[MAX_INPUT_TEMPS];int32_t input_offsets[MAX_INPUT_TEMPS];size_t input_count;
} EmitCtx;

static Module *current_module(EmitCtx*x) {
    return x->function&&x->function->module?x->function->module:x->program->root_module;
}

static ModuleImport *namespace_import(EmitCtx*x,Token alias) {
    Module*module=current_module(x);
    for(ModuleImport*i=module?module->imports:NULL;i;i=i->next)
        if(!i->is_symbol&&same_token(i->alias,alias))return i;
    return NULL;
}

static bool global_function_visible(EmitCtx*x,Function*f,Token name,Module*only_module) {
    if(f->owner)return false;
    if(only_module)return f->module==only_module&&same_token(f->name,name);
    Module*module=current_module(x);
    if(f->module==module&&same_token(f->name,name))return true;
    for(ModuleImport*i=module?module->imports:NULL;i;i=i->next)
        if(i->is_symbol&&same_token(i->local_name,name)&&i->target==f->module&&
           same_token(i->imported_name,f->name))return true;
    return false;
}

#define SCRATCH_RET 8000
#define SCRATCH_ARRAY_PTR 8008
#define SCRATCH_ARRAY_NEWLEN 8016
#define SCRATCH_ARRAY_OLDLEN 8024
#define SCRATCH_ARRAY_INDEX 8032
#define SCRATCH_ARRAY_NEWBASE 8040
#define SCRATCH_DTOR_PTR 8048
#define SCRATCH_COLL_PTR 8056
#define SCRATCH_COLL_INDEX 8064
#define SCRATCH_COLL_VALUE 8072
#define SCRATCH_COLL_VALUE2 8080
#define SCRATCH_COLL_CAP 8088
#define SCRATCH_COLL_FOUND 8096
#define SCRATCH_MATRIX_PTR 8104
#define SCRATCH_MATRIX_ROWS 8112
#define SCRATCH_MATRIX_COLS 8120
#define SCRATCH_MATRIX_PRODUCT 8128
#define SCRATCH_MATRIX_DATA 8136
#define SCRATCH_MATRIX_OTHER 8144
#define SCRATCH_MATRIX_OUT 8152
#define SCRATCH_MATRIX_I 8160
#define SCRATCH_MATRIX_J 8168
#define SCRATCH_MATRIX_K 8176
#define SCRATCH_MATRIX_VALUE 8184
#define SCRATCH_TABLE_PTR 7904
#define SCRATCH_TABLE_INDEX 7912
#define SCRATCH_TABLE_ROW 7920
#define SCRATCH_TABLE_BASE 7928
#define SCRATCH_TABLE_VALUE0 7936
#define SCRATCH_TABLE_VALUE1 7944
#define SCRATCH_TABLE_VALUE2 7952
#define SCRATCH_TABLE_VALUE3 7960
#define SCRATCH_TABLE_VALUE4 7968
#define SCRATCH_TABLE_VALUE5 7976
#define SCRATCH_TABLE_VALUE6 7984
#define SCRATCH_TABLE_VALUE7 7992
#define SCRATCH_MATRIX_RHS_VALUE 8096
#define MAX_COLLECTION_ITEMS 65536
#define MAX_TABLE_ROWS 4096

static int32_t input_temp_offset(EmitCtx*x,Expr*e) {
    for(size_t i=0;i<x->input_count;i++)if(x->input_exprs[i]==e)return x->input_offsets[i];
    if(x->input_count>=MAX_INPUT_TEMPS){
        fprintf(stderr,"line %zu: too many input expressions in one function\n",e->name.line);exit(1);
    }
    int32_t off=3072+(int32_t)x->input_count*96;
    x->input_exprs[x->input_count]=e;x->input_offsets[x->input_count]=off;x->input_count++;
    return off;
}

static size_t class_size(Class*c) { return c->size; }

static Token expr_type(EmitCtx*,Expr*);
static bool is_integer_type(TokenKind);

static bool is_matrix_type(Token type) {
    return type.start&&tok_eq(type,"matrix");
}

static Token matrix_row_type(void) {
    return (Token){.kind=TOK_IDENT,.start="matrix_row",.len=10};
}

static bool is_matrix_row_type(Token type) {
    return type.start&&tok_eq(type,"matrix_row");
}

static Expr *matrix_root(Expr*e) {
    while(e&&e->kind==EXPR_INDEX)e=e->lhs;
    return e;
}

static Token matrix_element_type(EmitCtx*x,Expr*e) {
    if(e&&e->kind==EXPR_BIN)return matrix_element_type(x,e->lhs);
    if(e&&e->kind==EXPR_CALL&&e->lhs&&is_matrix_type(expr_type(x,e->lhs)))
        return matrix_element_type(x,e->lhs);
    Expr*root=matrix_root(e);
    if(root&&root->kind==EXPR_VAR){
        VSym*v=sym_find(x->st,root->name);
        return v?v->element_type:(Token){0};
    }
    if(root&&root->kind==EXPR_NEW_COLLECTION)return root->type_arg;
    if(root&&root->kind==EXPR_MATRIX_LITERAL)return root->type_arg;
    return (Token){0};
}

static bool matrix_expression(EmitCtx*x,Expr*e) {
    Token type=expr_type(x,e);
    return is_matrix_type(type);
}

static Class *table_class(EmitCtx*x,Expr*e) {
    Class*c=class_find(x->program,expr_type(x,e));
    return c&&c->is_table?c:NULL;
}

static Class *expr_class(EmitCtx*x,Expr*e) {
    return e?class_find(x->program,expr_type(x,e)):NULL;
}

static Field *field_find(Class*c,Token name) {
    for(;c;c=c->base)for(Field*f=c->fields;f;f=f->next)
        if(f->name.len==name.len&&memcmp(f->name.start,name.start,name.len)==0)return f;
    return NULL;
}

static Field *static_field_find(Class*c,Token name) {
    for(;c;c=c->base)for(Field*f=c->fields;f;f=f->next)
        if(f->is_static&&same_token(f->name,name))return f;
    return NULL;
}

static Field *static_field_find_for_expr(EmitCtx*x,Expr*base,Token name) {
    if(base&&base->kind==EXPR_VAR){
        Class*c=class_find(x->program,base->name);
        if(c)return static_field_find(c,name);
    }
    return NULL;
}

static Field *struct_field_find(Struct*s,Token name) {
    if(!s)return NULL;
    for(Field*f=s->fields;f;f=f->next)if(same_token(f->name,name))return f;
    return NULL;
}

static Struct *expr_struct_type(EmitCtx*,Expr*);
static Field *field_find_for_expr(EmitCtx*x,Expr*base,Token name) {
    Field*sf=static_field_find_for_expr(x,base,name);
    if(sf)return sf;
    Class*c=expr_class(x,base);
    if(c)return field_find(c,name);
    return struct_field_find(expr_struct_type(x,base),name);
}

static Struct *expr_struct_type(EmitCtx*x,Expr*e) {
    if(!e)return NULL;
    if(e->kind==EXPR_MEMBER){
        Field*f=field_find_for_expr(x,e->lhs,e->name);
        return f?f->struct_type:NULL;
    }
    if(e->kind==EXPR_INDEX)return expr_struct_type(x,e->lhs);
    if(e->kind==EXPR_VAR){
        VSym*v=sym_find(x->st,e->name);
        return v?struct_find_decl(x->program,x->current_class,v->type):NULL;
    }
    return NULL;
}

static bool can_access(Access access,Class*owner,EmitCtx*x) {
    if(access==ACCESS_PUBLIC)return true;
    if(!owner)return false;
    if(access==ACCESS_PRIVATE)return x->current_class==owner;
    return is_subclass(x->current_class,owner);
}

static void check_field_access(EmitCtx*x,Field*f,Token name) {
    Class*owner=f->owner?f->owner:(f->struct_owner?f->struct_owner->owner:NULL);
    if(!can_access(f->access,owner,x)){
        fprintf(stderr,"line %zu: field '%.*s' is not accessible here\n",name.line,(int)name.len,name.start);exit(1);
    }
}

static Function *resolve_overload(EmitCtx*,Class*,Token,ExprList*,bool,bool,bool,Module*);

static Token builtin_type(TokenKind kind) {
    Token t={.kind=kind};
    switch(kind){
        case TOK_INT_TYPE:t.start="int";t.len=3;break;
        case TOK_DOUBLE:t.start="double";t.len=6;break;
        case TOK_STRING:t.start="string";t.len=6;break;
        case TOK_BOOL:t.start="bool";t.len=4;break;
        case TOK_VOID:t.start="void";t.len=4;break;
        case TOK_U8:t.start="u8";t.len=2;break;
        case TOK_U16:t.start="u16";t.len=3;break;
        case TOK_U32:t.start="u32";t.len=3;break;
        case TOK_U64:t.start="u64";t.len=3;break;
        case TOK_USIZE:t.start="usize";t.len=5;break;
        default:break;
    }
    return t;
}

static bool is_integer_value(EmitCtx*x,Token type) {
    return is_integer_type(type.kind)||type.kind==TOK_INPUT_VALUE||enum_find(x->program,type);
}

static bool integer_literal_value(Expr*e,uint64_t*value,bool*negative) {
    if(e&&e->kind==EXPR_INT){*value=e->val;*negative=false;return true;}
    if(e&&e->kind==EXPR_UNARY&&e->op==TOK_MINUS&&e->lhs&&e->lhs->kind==EXPR_INT){
        *value=e->lhs->val;*negative=true;return true;
    }
    return false;
}

static bool is_integer_literal_expression(Expr*e) {
    uint64_t value;bool negative;
    return integer_literal_value(e,&value,&negative);
}

static bool integer_literal_fits(Expr*e,Token type) {
    uint64_t value=0;bool negative=false;
    if(!integer_literal_value(e,&value,&negative))return false;
    if(type.kind==TOK_INT_TYPE)
        return negative?value<=((uint64_t)INT64_MAX+1):value<=(uint64_t)INT64_MAX;
    if(negative)return false;
    switch(type.kind){
        case TOK_U8:return value<=UINT8_MAX;
        case TOK_U16:return value<=UINT16_MAX;
        case TOK_U32:return value<=UINT32_MAX;
        case TOK_U64:case TOK_USIZE:return true;
        default:return false;
    }
}

static bool integer_operands_match(EmitCtx*x,Token left,Expr*left_expr,
                                   Token right,Expr*right_expr) {
    if(!is_integer_value(x,left)||!is_integer_value(x,right))return false;
    if(left.kind==TOK_INPUT_VALUE||right.kind==TOK_INPUT_VALUE)return true;
    if(same_token(left,right)){
        if(is_integer_type(left.kind)&&is_integer_literal_expression(left_expr))
            return integer_literal_fits(left_expr,right);
        if(is_integer_type(right.kind)&&is_integer_literal_expression(right_expr))
            return integer_literal_fits(right_expr,left);
        return true;
    }
    if(enum_find(x->program,left)&&right.kind==TOK_INT_TYPE&&right_expr&&
       right_expr->kind==EXPR_MEMBER&&right_expr->lhs&&right_expr->lhs->kind==EXPR_VAR&&
       same_token(right_expr->lhs->name,left))return true;
    if(enum_find(x->program,right)&&left.kind==TOK_INT_TYPE&&left_expr&&
       left_expr->kind==EXPR_MEMBER&&left_expr->lhs&&left_expr->lhs->kind==EXPR_VAR&&
       same_token(left_expr->lhs->name,right))return true;
    if(enum_find(x->program,left)&&right.kind==TOK_INT_TYPE&&is_integer_literal_expression(right_expr))return true;
    if(enum_find(x->program,right)&&left.kind==TOK_INT_TYPE&&is_integer_literal_expression(left_expr))return true;
    return integer_literal_fits(left_expr,right)||integer_literal_fits(right_expr,left);
}

static size_t expression_line(EmitCtx*x,Expr*e) {
    if(e&&e->name.line)return e->name.line;
    if(e&&e->lhs&&e->lhs->name.line)return e->lhs->name.line;
    return x->function?x->function->name.line:1;
}

static void invalid_operator_types(EmitCtx*x,Expr*e,Token left,Token right) {
    const char*left_name=left.start?left.start:"unknown";
    const char*right_name=right.start?right.start:"unknown";
    fprintf(stderr,"line %zu: operator does not support operand types '%.*s' and '%.*s'\n",
            expression_line(x,e),(int)(left.start?left.len:7),left_name,
            (int)(right.start?right.len:7),right_name);exit(1);
}

static bool equality_types_match(EmitCtx*x,Token left,Token right) {
    if(!left.start||!right.start)return true;
    if(left.kind==TOK_NULL){
        return right.kind==TOK_NULL||right.kind==TOK_STRING||class_find(x->program,right);
    }
    if(right.kind==TOK_NULL){
        return left.kind==TOK_STRING||class_find(x->program,left);
    }
    if(same_token(left,right))return left.kind!=TOK_DOUBLE;
    if(integer_operands_match(x,left,NULL,right,NULL))return true;
    Class*left_class=class_find(x->program,left);
    Class*right_class=class_find(x->program,right);
    return left_class&&right_class&&
           (is_subclass(left_class,right_class)||is_subclass(right_class,left_class));
}

static Token collection_receiver_type(EmitCtx*x,Expr*e) {
    if(!e)return (Token){0};
    if(e->kind==EXPR_NEW_COLLECTION)return e->name;
    if(e->kind==EXPR_VAR){
        Field*f=x->current_class?field_find(x->current_class,e->name):NULL;
        if(f)return f->type;
        VSym*v=sym_find(x->st,e->name);
        return v?v->type:(Token){0};
    }
    if(e->kind==EXPR_MEMBER){
        Field*f=field_find_for_expr(x,e->lhs,e->name);
        return f?f->type:(Token){0};
    }
    return (Token){0};
}

static Token collection_value_type(EmitCtx*x,Expr*receiver) {
    if(!receiver)return (Token){0};
    if(receiver->kind==EXPR_NEW_COLLECTION){
        if(collection_kind(receiver->name)==COLLECTION_TUPLE&&receiver->args)
            return expr_type(x,receiver->args->expr);
        return (Token){0};
    }
    if(receiver->kind==EXPR_VAR){
        VSym*v=sym_find(x->st,receiver->name);
        if(v)return v->element_type;
    }
    return (Token){0};
}

static Token collection_method_type(EmitCtx*x,Expr*e) {
    CollectionKind kind=collection_kind(collection_receiver_type(x,e->lhs));
    Token name=e->name;
    if(tok_eq(name,"size"))return builtin_type(TOK_INT_TYPE);
    if(tok_eq(name,"empty")||tok_eq(name,"contains")||tok_eq(name,"add")||
       tok_eq(name,"append")||tok_eq(name,"prepend")||tok_eq(name,"push")||
       tok_eq(name,"enqueue")||tok_eq(name,"set")||tok_eq(name,"put")||
       tok_eq(name,"rotate"))return builtin_type(TOK_BOOL);
    if(tok_eq(name,"get")||tok_eq(name,"peek")||tok_eq(name,"pop")||
       tok_eq(name,"dequeue")||tok_eq(name,"first")||tok_eq(name,"last"))
        return collection_value_type(x,e->lhs);
    if(tok_eq(name,"remove")){
        if(kind==COLLECTION_LIST||kind==COLLECTION_LINKED_LIST||
           kind==COLLECTION_CIRCULAR_LINKED_LIST)
            return collection_value_type(x,e->lhs);
        return builtin_type(TOK_BOOL);
    }
    return (Token){0};
}

static Token expr_type(EmitCtx*x,Expr*e) {
    if(!e)return (Token){0};
    switch(e->kind){
        case EXPR_INT:return builtin_type(TOK_INT_TYPE);
        case EXPR_FLOAT:return builtin_type(TOK_DOUBLE);
        case EXPR_STR:return builtin_type(TOK_STRING);
        case EXPR_BOOL:return builtin_type(TOK_BOOL);
        case EXPR_NULL:return (Token){.kind=TOK_NULL,.start="null",.len=4};
        case EXPR_VAR:{
            if(x->current_class){
                Field*sf=static_field_find(x->current_class,e->name);
                if(sf)return sf->type;
            }
            VSym*v=sym_find(x->st,e->name);return v?v->type:(Token){0};
        }
        case EXPR_NEW_OBJECT:case EXPR_NEW_ARRAY:case EXPR_NEW_COLLECTION:return e->name;
        case EXPR_MATRIX_LITERAL:return (Token){.kind=TOK_IDENT,.start="matrix",.len=6};
        case EXPR_INDEX:{
            CollectionKind kind=collection_kind(collection_receiver_type(x,e->lhs));
            if(kind==COLLECTION_LIST||kind==COLLECTION_TUPLE||
               kind==COLLECTION_LINKED_LIST||kind==COLLECTION_CIRCULAR_LINKED_LIST)
                return collection_value_type(x,e->lhs);
            if(is_matrix_type(expr_type(x,e->lhs)))return matrix_row_type();
            if(is_matrix_row_type(expr_type(x,e->lhs)))return matrix_element_type(x,e->lhs);
            Class*table=table_class(x,e->lhs);
            if(table)return table->name;
            return expr_type(x,e->lhs);
        }
        case EXPR_MEMBER:{
            if(e->lhs&&e->lhs->kind==EXPR_VAR){
                EnumValue*v=enum_value_find(enum_find(x->program,e->lhs->name),e->name);
                if(v)return builtin_type(TOK_INT_TYPE);
            }
            Field*f=field_find_for_expr(x,e->lhs,e->name);
            return f?f->type:(Token){0};
        }
        case EXPR_CALL:{
            if(e->lhs){
                if(e->lhs->kind==EXPR_VAR&&!sym_find(x->st,e->lhs->name)){
                    ModuleImport*module=namespace_import(x,e->lhs->name);
                    if(module){
                        Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false,module->target);
                        return f?f->ret_type:(Token){0};
                    }
                }
                if(collection_kind(collection_receiver_type(x,e->lhs))!=COLLECTION_NONE)
                    return collection_method_type(x,e);
                if(matrix_expression(x,e->lhs)){
                    if(tok_eq(e->name,"size")||tok_eq(e->name,"rows")||tok_eq(e->name,"cols"))
                        return builtin_type(TOK_INT_TYPE);
                    if(tok_eq(e->name,"transpose"))return (Token){.kind=TOK_IDENT,.start="matrix",.len=6};
                    if(tok_eq(e->name,"get"))return matrix_element_type(x,e->lhs);
                    if(tok_eq(e->name,"set"))return builtin_type(TOK_BOOL);
                }
                if(table_class(x,e->lhs)){
                    if(tok_eq(e->name,"size"))return builtin_type(TOK_INT_TYPE);
                    if(tok_eq(e->name,"add"))return builtin_type(TOK_BOOL);
                }
                if(e->lhs->kind==EXPR_VAR&&e->lhs->name.kind==TOK_SUPER){
                    Function*f=resolve_overload(x,x->current_class?x->current_class->base:NULL,e->name,e->args,false,true,false,NULL);
                    return f?f->ret_type:(Token){0};
                }
                if(e->lhs->kind==EXPR_VAR){
                    Class*owner=class_find(x->program,e->lhs->name);
                    if(owner){
                        Function*f=resolve_overload(x,owner,e->name,e->args,false,true,false,NULL);
                        return f?f->ret_type:(Token){0};
                    }
                }
                Class*c=class_find(x->program,expr_type(x,e->lhs));
                Function*f=resolve_overload(x,c,e->name,e->args,false,true,false,NULL);
                return f?f->ret_type:(Token){0};
            }
            if(e->name.kind==TOK_SUPER){
                Class*c=x->current_class?x->current_class->base:NULL;
                Function*f=resolve_overload(x,c,c?c->name:e->name,e->args,false,true,true,NULL);
                return f?f->ret_type:(Token){0};
            }
            Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false,NULL);
            return f?f->ret_type:(Token){0};
        }
        case EXPR_UNARY:{
            Token operand=expr_type(x,e->lhs);
            if(operand.start){
                bool supported=e->op==TOK_BANG?
                    (operand.kind==TOK_BOOL||is_integer_value(x,operand)):
                    is_integer_value(x,operand);
                if(!supported){
                    Token no_right={0};invalid_operator_types(x,e,operand,no_right);
                }
            }
            if(e->op==TOK_BANG)return builtin_type(TOK_BOOL);
            return operand.kind==TOK_INPUT_VALUE?builtin_type(TOK_INT_TYPE):operand;
        }
        case EXPR_ABS:{
            Token operand=expr_type(x,e->lhs);
            if(operand.start&&!is_integer_value(x,operand)){
                Token no_right={0};invalid_operator_types(x,e,operand,no_right);
            }
            return operand.kind==TOK_INPUT_VALUE?builtin_type(TOK_INT_TYPE):operand;
        }
        case EXPR_BIN:{
            if(matrix_expression(x,e->lhs))return expr_type(x,e->lhs);
            Token left=expr_type(x,e->lhs),right=expr_type(x,e->rhs);
            if(e->op==TOK_EQ||e->op==TOK_PLUS_EQ||e->op==TOK_MINUS_EQ||
               e->op==TOK_STAR_EQ||e->op==TOK_SLASH_EQ||e->op==TOK_PERCENT_EQ||
               e->op==TOK_AND_EQ||e->op==TOK_OR_EQ||e->op==TOK_SHL_EQ||e->op==TOK_SHR_EQ){
                fprintf(stderr,"line %zu: assignment expressions are not supported\n",expression_line(x,e));exit(1);
            }
            if(e->op==TOK_EQEQ||e->op==TOK_NE){
                if(!equality_types_match(x,left,right)&&
                   !integer_operands_match(x,left,e->lhs,right,e->rhs))
                    invalid_operator_types(x,e,left,right);
                return builtin_type(TOK_BOOL);
            }
            if(e->op==TOK_LT||e->op==TOK_LE||e->op==TOK_GT||e->op==TOK_GE){
                if(left.start&&right.start&&
                   ((left.kind==TOK_DOUBLE||right.kind==TOK_DOUBLE)||
                    !integer_operands_match(x,left,e->lhs,right,e->rhs)))
                    invalid_operator_types(x,e,left,right);
                return builtin_type(TOK_BOOL);
            }
            if(e->op==TOK_AND_AND||e->op==TOK_OR_OR){
                bool left_condition=left.kind==TOK_BOOL||is_integer_value(x,left);
                bool right_condition=right.kind==TOK_BOOL||is_integer_value(x,right);
                if(left.start&&right.start&&(!left_condition||!right_condition))
                    invalid_operator_types(x,e,left,right);
                return builtin_type(TOK_BOOL);
            }
            if(e->op==TOK_AND||e->op==TOK_BAR||e->op==TOK_XOR||
               e->op==TOK_SHL||e->op==TOK_SHR){
                if(left.start&&right.start&&
                   !integer_operands_match(x,left,e->lhs,right,e->rhs))
                    invalid_operator_types(x,e,left,right);
                if(e->op==TOK_SHL||e->op==TOK_SHR)
                    return is_integer_type(left.kind)?left:builtin_type(TOK_INT_TYPE);
                if(is_integer_type(left.kind)&&integer_literal_fits(e->rhs,left))return left;
                if(is_integer_type(right.kind)&&integer_literal_fits(e->lhs,right))return right;
                return is_integer_type(left.kind)?left:builtin_type(TOK_INT_TYPE);
            }
            if(e->op==TOK_PLUS||e->op==TOK_MINUS||e->op==TOK_STAR||
               e->op==TOK_SLASH||e->op==TOK_PERCENT||e->op==TOK_CARET){
                if(left.start&&right.start&&(left.kind==TOK_DOUBLE||right.kind==TOK_DOUBLE)){
                    fprintf(stderr,"line %zu: scalar double arithmetic is not supported by the bootstrap compiler\n",
                            expression_line(x,e));exit(1);
                }
                if(left.start&&right.start&&
                   !integer_operands_match(x,left,e->lhs,right,e->rhs))
                    invalid_operator_types(x,e,left,right);
            }
            if(left.kind==TOK_DOUBLE||right.kind==TOK_DOUBLE)return builtin_type(TOK_DOUBLE);
            if(is_integer_type(left.kind)&&integer_literal_fits(e->rhs,left))return left;
            if(is_integer_type(right.kind)&&integer_literal_fits(e->lhs,right))return right;
            return is_integer_type(left.kind)?left:builtin_type(TOK_INT_TYPE);
        }
        case EXPR_INPUT:return (Token){.kind=TOK_INPUT_VALUE,.start="input_value",.len=11};
        case EXPR_CAST:return e->name;
    }
    return (Token){0};
}

static size_t expr_list_count(ExprList*args) {
    size_t n=0;for(;args;args=args->next)n++;return n;
}

static Token param_type(EmitCtx*x,Param*p) {
    if(p->type.start)return p->type;
    return p->has_default?expr_type(x,p->def):(Token){0};
}

static bool expr_is_array(EmitCtx*x,Expr*e) {
    if(!e)return false;
    if(e->kind==EXPR_NEW_ARRAY)return true;
    if(e->kind==EXPR_VAR){
        VSym*v=sym_find(x->st,e->name);
        return v&&v->is_array;
    }
    return false;
}

static bool argument_type_matches(EmitCtx*x,Token actual,Token expected,bool*exact,Expr*value) {
    if(!actual.start||expr_is_array(x,value))return false;
    if(!expected.start)return true;
    if(is_integer_type(expected.kind)&&is_integer_literal_expression(value)&&
       !integer_literal_fits(value,expected))return false;
    if(actual.kind==TOK_NULL){
        Class*expected_class=class_find(x->program,expected);
        return expected_class||expected.kind==TOK_STRING;
    }
    if(same_token(actual,expected)){*exact=true;return true;}
    if(is_integer_type(actual.kind)&&is_integer_type(expected.kind))
        return integer_literal_fits(value,expected);
    if(enum_find(x->program,expected)&&actual.kind==TOK_INT_TYPE&&value&&
       value->kind==EXPR_MEMBER&&value->lhs&&value->lhs->kind==EXPR_VAR&&
       same_token(value->lhs->name,expected)&&enum_value_find(enum_find(x->program,expected),value->name)){
        *exact=true;return true;
    }
    Class*actual_class=class_find(x->program,actual);
    Class*expected_class=class_find(x->program,expected);
    return actual_class&&expected_class&&is_subclass(actual_class,expected_class);
}

static void require_value_type(EmitCtx*x,Expr*value,Token expected,Token where,const char*context) {
    Token actual=expr_type(x,value);bool exact=false;
    if(!actual.start)return;
    if(argument_type_matches(x,actual,expected,&exact,value))return;
    const char*actual_name=actual.start?actual.start:"unknown";
    const char*expected_name=expected.start?expected.start:"unknown";
    int actual_len=actual.start?(int)actual.len:7;
    int expected_len=expected.start?(int)expected.len:7;
    fprintf(stderr,"line %zu: type mismatch in %s: expected '%.*s', got '%.*s'\n",
            where.line,context,expected_len,expected_name,
            actual_len,actual_name);
    exit(1);
}

static void require_condition_type(EmitCtx*x,Expr*value,Token where) {
    Token actual=expr_type(x,value);
    if(!actual.start)return;
    if(actual.kind==TOK_BOOL||is_integer_value(x,actual))return;
    fprintf(stderr,"line %zu: condition must be boolean or integer, got '%.*s'\n",
            where.line,(int)actual.len,actual.start);exit(1);
}

static void require_integer_expression(EmitCtx*x,Expr*value,Token where,const char*context) {
    Token actual=expr_type(x,value);
    if(!actual.start)return;
    if(is_integer_value(x,actual))return;
    fprintf(stderr,"line %zu: %s requires an integer value, got '%.*s'\n",
            where.line,context,(int)actual.len,actual.start);exit(1);
}

static bool known_type(EmitCtx*x,Token type) {
    if(type.kind==TOK_INT_TYPE||type.kind==TOK_DOUBLE||type.kind==TOK_STRING||
       type.kind==TOK_BOOL||type.kind==TOK_U8||type.kind==TOK_U16||
       type.kind==TOK_U32||type.kind==TOK_U64||type.kind==TOK_USIZE||
       type.kind==TOK_VOID)return true;
    return class_find(x->program,type)||enum_find(x->program,type)||
           struct_find_decl(x->program,x->current_class,type)||
           collection_kind(type)!=COLLECTION_NONE||is_matrix_type(type);
}

static void require_known_type(EmitCtx*x,Token type,Token where,const char*context,bool allow_void) {
    if(type.kind==TOK_VOID&&!allow_void){
        fprintf(stderr,"line %zu: void is not a valid %s type\n",where.line,context);exit(1);
    }
    if(!known_type(x,type)){
        fprintf(stderr,"line %zu: unknown %s type '%.*s'\n",
                where.line,context,(int)type.len,type.start?type.start:"unknown");exit(1);
    }
}

static bool overload_matches(EmitCtx*x,Function*f,ExprList*args,size_t*exact_count,size_t*defaults) {
    size_t actual_count=expr_list_count(args),param_count=0;
    for(Param*p=f->params;p;p=p->next)param_count++;
    if(actual_count>param_count||param_count>(f->owner?5u:6u))return false;
    ExprList*arg=args;Param*p=f->params;*exact_count=0;*defaults=0;
    for(;p;p=p->next){
        if(arg){
            bool exact=false;
            if(!argument_type_matches(x,expr_type(x,arg->expr),param_type(x,p),&exact,arg->expr))return false;
            if(exact)(*exact_count)++;
            arg=arg->next;
        }else{
            if(!p->has_default)return false;
            (*defaults)++;
        }
    }
    return true;
}

static void append_interface_scope(Class*interface,Class**scopes,size_t*count,unsigned depth) {
    if(depth>64){fprintf(stderr,"error: interface inheritance is too deep\n");exit(1);}
    for(size_t i=0;i<*count;i++)if(scopes[i]==interface)return;
    if(*count>=256){fprintf(stderr,"error: too many inherited interfaces\n");exit(1);}
    scopes[(*count)++]=interface;
    for(ClassBase*base=interface->interface_bases;base;base=base->next)
        append_interface_scope(base->klass,scopes,count,depth+1);
}

static Function *resolve_overload(EmitCtx*x,Class*owner,Token name,ExprList*args,
                                  bool global_only,bool include_ancestors,bool constructor,
                                  Module*global_module) {
    Function*best=NULL;size_t best_exact=0,best_defaults=SIZE_MAX,best_depth=SIZE_MAX;
    bool ambiguous=false;
    Class*scopes[256];size_t depths[256],scope_count=0;
    if(global_only){scopes[scope_count]=NULL;depths[scope_count++]=0;}
    else if(owner&&owner->is_interface){
        append_interface_scope(owner,scopes,&scope_count,0);
        for(size_t i=0;i<scope_count;i++)depths[i]=i;
        if(!include_ancestors)scope_count=scope_count?1:0;
    }else{
        for(Class*scope=owner;scope;scope=include_ancestors?scope->base:NULL){
            if(scope_count>=256){fprintf(stderr,"error: inheritance chain too deep\n");exit(1);}
            scopes[scope_count]=scope;depths[scope_count]=scope_count;scope_count++;
            if(!include_ancestors)break;
        }
    }
    for(size_t si=0;si<scope_count;si++){
        Class*scope=scopes[si];size_t depth=depths[si];
        for(Function*f=x->program->functions;f;f=f->next){
            if(global_only){
                if(!global_function_visible(x,f,name,global_module))continue;
            }else{
                if(f->owner!=scope||!same_token(f->name,name))continue;
            }
            if(f->is_constructor!=constructor||f->is_destructor)continue;
            size_t exact=0,defaults=0;
            if(!overload_matches(x,f,args,&exact,&defaults))continue;
            if(!best||exact>best_exact||
               (exact==best_exact&&defaults<best_defaults)||
               (exact==best_exact&&defaults==best_defaults&&depth<best_depth)){
                best=f;best_exact=exact;best_defaults=defaults;best_depth=depth;ambiguous=false;
            }else if(exact==best_exact&&defaults==best_defaults&&depth==best_depth){
                if(!(same_token(f->ret_type,best->ret_type)&&params_same(f->params,best->params)))
                    ambiguous=true;
            }
        }
    }
    if(ambiguous){
        fprintf(stderr,"line %zu: ambiguous overload for '%.*s'\n",name.line,(int)name.len,name.start);exit(1);
    }
    return best;
}

static void emit_call_fixup(EmitCtx*x,Function*target) {
    if(x->calls->count>=256){fprintf(stderr,"error: too many calls\n");exit(1);}
    emit_u8(x->cb,0xE8);CallFix*f=&x->calls->items[x->calls->count++];
    f->target=target;f->patch_pos=x->cb->len;emit_u32(x->cb,0);
}

static void emit_mmap(CodeBuf*c,uint64_t size) {
    emit_u8(c,0xB8);emit_u32(c,9);                   /* sys_mmap */
    emit_u8(c,0x31);emit_u8(c,0xFF);               /* addr = NULL */
    emit_u8(c,0x48);emit_u8(c,0xBE);emit_u64(c,size);
    emit_u8(c,0xBA);emit_u32(c,3);                 /* PROT_READ | PROT_WRITE */
    emit_u8(c,0x41);emit_u8(c,0xBA);emit_u32(c,0x22); /* MAP_PRIVATE | MAP_ANONYMOUS */
    emit_u8(c,0x49);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,UINT32_MAX);
    emit_u8(c,0x45);emit_u8(c,0x31);emit_u8(c,0xC9); /* offset = 0 */
    emit_u8(c,0x0F);emit_u8(c,0x05);
}

static void emit_epilogue(CodeBuf*c) {
    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xEC);emit_u8(c,0x5D);emit_u8(c,0xC3);
}
static void emit_expr(EmitCtx*,Expr*);
static void emit_store_rax_rbp(CodeBuf*,int32_t);
static void emit_load_rax_rbp(CodeBuf*,int32_t);

static void emit_load_string(EmitCtx*x,Token t) {
    if(x->sp->count>=MAX_STRINGS){fprintf(stderr,"error: too many string literals\n");exit(1);}
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x8D);emit_u8(x->cb,0x35);
    StringFix*f=&x->sp->items[x->sp->count++];f->patch_pos=x->cb->len;f->data=t.start;f->len=t.len;emit_i32(x->cb,0);
}

static void emit_parse_decimal(CodeBuf*c,bool bounded) {
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xC0);
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xC9);
    emit_u8(c,0x45);emit_u8(c,0x31);emit_u8(c,0xD2);
    size_t empty_a=SIZE_MAX,empty_b=SIZE_MAX;
    if(bounded){
        emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
        empty_a=c->len;emit_u8(c,0x0F);emit_u8(c,0x83);emit_i32(c,0);
    }else{
        emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xF6);
        empty_a=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
        emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
        emit_u8(c,0x45);emit_u8(c,0x84);emit_u8(c,0xC0);
        empty_b=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    }

    emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'-');
    size_t not_minus=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x41);emit_u8(c,0xBA);emit_u32(c,1);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    size_t skip_plus=c->len;emit_u8(c,0xE9);emit_i32(c,0);
    patch_jump(c,not_minus);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'+');
    size_t not_plus=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    size_t loop=c->len;patch_jump(c,skip_plus);patch_jump(c,not_plus);

    size_t stop;
    if(bounded){
        emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
        stop=c->len;emit_u8(c,0x0F);emit_u8(c,0x83);emit_i32(c,0);
        emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
    }else{
        emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
        emit_u8(c,0x45);emit_u8(c,0x84);emit_u8(c,0xC0);
        stop=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    }
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'0');
    size_t low=c->len;emit_u8(c,0x0F);emit_u8(c,0x82);emit_i32(c,0);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'9');
    size_t high=c->len;emit_u8(c,0x0F);emit_u8(c,0x87);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0x6B);emit_u8(c,0xC0);emit_u8(c,10);
    emit_u8(c,0x49);emit_u8(c,0x83);emit_u8(c,0xE8);emit_u8(c,'0');
    emit_u8(c,0x4C);emit_u8(c,0x01);emit_u8(c,0xC0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(loop-(back+4)));
    size_t sign=c->len;
    patch_jump(c,stop);
    patch_jump(c,low);patch_jump(c,high);
    emit_u8(c,0x4D);emit_u8(c,0x85);emit_u8(c,0xD2);
    size_t positive=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xD8);
    patch_jump(c,positive);
    if(empty_a!=SIZE_MAX)patch_jump(c,empty_a);
    if(empty_b!=SIZE_MAX)patch_jump(c,empty_b);
    (void)sign;
}

static void emit_classify_input(CodeBuf*c) {
    emit_u8(c,0x45);emit_u8(c,0x31);emit_u8(c,0xDB);
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xC9);
    emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
    size_t empty=c->len;emit_u8(c,0x0F);emit_u8(c,0x83);emit_i32(c,0);
    emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'-');
    size_t check_plus=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    size_t skip_plus=c->len;emit_u8(c,0xE9);emit_i32(c,0);
    patch_jump(c,check_plus);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'+');
    size_t not_plus=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    patch_jump(c,skip_plus);patch_jump(c,not_plus);
    emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
    size_t no_digits=c->len;emit_u8(c,0x0F);emit_u8(c,0x83);emit_i32(c,0);
    size_t loop=c->len;
    emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
    size_t end_digits=c->len;emit_u8(c,0x0F);emit_u8(c,0x83);emit_i32(c,0);
    emit_u8(c,0x4C);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0x04);emit_u8(c,0x0E);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'0');
    size_t below=c->len;emit_u8(c,0x0F);emit_u8(c,0x82);emit_i32(c,0);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'9');
    size_t above=c->len;emit_u8(c,0x0F);emit_u8(c,0x87);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(loop-(back+4)));
    patch_jump(c,below);patch_jump(c,above);
    emit_u8(c,0x41);emit_u8(c,0x80);emit_u8(c,0xF8);emit_u8(c,'\n');
    size_t invalid_char=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    emit_u8(c,0x4C);emit_u8(c,0x39);emit_u8(c,0xC9);
    size_t trailing_data=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    patch_jump(c,end_digits);
    emit_u8(c,0x41);emit_u8(c,0xBB);emit_u32(c,1);
    patch_jump(c,empty);patch_jump(c,no_digits);patch_jump(c,invalid_char);patch_jump(c,trailing_data);
}

static void emit_print_bytes(EmitCtx*x,const char*data,size_t len) {
    if(!len)return;
    Token text={.kind=TOK_STR,.start=data,.len=len};
    emit_load_string(x,text);
    emit_u8(x->cb,0xBF);emit_u32(x->cb,1);
    emit_u8(x->cb,0xBA);emit_u32(x->cb,(uint32_t)len);
    emit_u8(x->cb,0xB8);emit_u32(x->cb,1);
    emit_u8(x->cb,0x0F);emit_u8(x->cb,0x05);
}

static void emit_print_cstring_rax(CodeBuf*c) {
    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC6);
    emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xF6);
    size_t null_string=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xD2);
    size_t scan=c->len;
    emit_u8(c,0x80);emit_u8(c,0x3C);emit_u8(c,0x16);emit_u8(c,0);
    size_t end=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC2);
    emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(scan-(back+4)));
    patch_jump(c,end);
    emit_u8(c,0xBF);emit_u32(c,1);
    emit_u8(c,0xB8);emit_u32(c,1);
    emit_u8(c,0x0F);emit_u8(c,0x05);
    patch_jump(c,null_string);
}

static void emit_print_cstring(EmitCtx*x,Expr*e) {
    emit_expr(x,e);emit_print_cstring_rax(x->cb);
}

static void emit_print_integer(EmitCtx*x,bool is_signed) {
    CodeBuf*c=x->cb;
    emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0xB5);emit_i32(c,-8160);
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xC9);
    emit_u8(c,0x45);emit_u8(c,0x31);emit_u8(c,0xD2);
    if(is_signed){
        emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
        size_t nonnegative=c->len;emit_u8(c,0x0F);emit_u8(c,0x89);emit_i32(c,0);
        emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xD8);
        emit_u8(c,0x41);emit_u8(c,0xBA);emit_u32(c,1);
        patch_jump(c,nonnegative);
    }
    size_t loop=c->len;
    emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xD2);
    emit_u8(c,0x41);emit_u8(c,0xB8);emit_u32(c,10);
    emit_u8(c,0x49);emit_u8(c,0xF7);emit_u8(c,0xF0);
    emit_u8(c,0x80);emit_u8(c,0xC2);emit_u8(c,'0');
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xCE);
    emit_u8(c,0x88);emit_u8(c,0x16);
    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
    emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
    size_t loop_done=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
    emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(loop-(back+4)));
    patch_jump(c,loop_done);
    if(is_signed){
        emit_u8(c,0x4D);emit_u8(c,0x85);emit_u8(c,0xD2);
        size_t no_sign=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
        emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xCE);
        emit_u8(c,0xC6);emit_u8(c,0x06);emit_u8(c,'-');
        emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xC1);
        patch_jump(c,no_sign);
    }
    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xCA);
    emit_u8(c,0xBF);emit_u32(c,1);
    emit_u8(c,0xB8);emit_u32(c,1);
    emit_u8(c,0x0F);emit_u8(c,0x05);
}

static void emit_print_value(EmitCtx*x,Expr*e) {
    if(e->kind==EXPR_CAST&&e->name.kind==TOK_STRING){
        emit_print_value(x,e->lhs);return;
    }
    Token type=expr_type(x,e);
    if(type.kind==TOK_INPUT_VALUE){
        CodeBuf*c=x->cb;
        emit_expr(x,e);emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC3);
        emit_u8(c,0x49);emit_u8(c,0x83);emit_u8(c,0x3B);emit_u8(c,0);
        size_t text_value=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
        emit_u8(c,0x49);emit_u8(c,0x8B);emit_u8(c,0x43);emit_u8(c,0x08);
        emit_print_integer(x,true);
        size_t done=c->len;emit_u8(c,0xE9);emit_i32(c,0);
        patch_jump(c,text_value);
        emit_u8(c,0x49);emit_u8(c,0x8B);emit_u8(c,0x43);emit_u8(c,0x08);
        emit_print_cstring_rax(c);
        patch_jump(c,done);return;
    }
    if(type.kind==TOK_STRING){
        if(e->kind==EXPR_STR){emit_print_bytes(x,e->name.start,e->name.len);return;}
        emit_print_cstring(x,e);return;
    }
    if(type.kind==TOK_BOOL){
        emit_expr(x,e);emit_u8(x->cb,0x48);emit_u8(x->cb,0x85);emit_u8(x->cb,0xC0);
        size_t is_false=x->cb->len;emit_u8(x->cb,0x0F);emit_u8(x->cb,0x84);emit_i32(x->cb,0);
        emit_print_bytes(x,"true",4);
        size_t done=x->cb->len;emit_u8(x->cb,0xE9);emit_i32(x->cb,0);
        patch_jump(x->cb,is_false);emit_print_bytes(x,"false",5);patch_jump(x->cb,done);return;
    }
    if(type.kind==TOK_DOUBLE){
        fprintf(stderr,"line %zu: printing doubles is not supported yet; convert to int or use it in a cast\n",e->name.line);
        exit(1);
    }
    if(type.kind==TOK_INT_TYPE||type.kind==TOK_U8||type.kind==TOK_U16||
       type.kind==TOK_U32||type.kind==TOK_U64||type.kind==TOK_USIZE){
        emit_expr(x,e);emit_print_integer(x,type.kind==TOK_INT_TYPE);return;
    }
    fprintf(stderr,"line %zu: print interpolation supports string, bool, and integer values\n",e->name.line);
    exit(1);
}

static bool expression_has_assignment(Expr*e) {
    if(!e)return false;
    if(e->kind==EXPR_BIN&&
       (e->op==TOK_EQ||e->op==TOK_PLUS_EQ||e->op==TOK_MINUS_EQ||e->op==TOK_STAR_EQ||
        e->op==TOK_SLASH_EQ||e->op==TOK_PERCENT_EQ||e->op==TOK_AND_EQ||e->op==TOK_OR_EQ||
        e->op==TOK_SHL_EQ||e->op==TOK_SHR_EQ))return true;
    if(expression_has_assignment(e->lhs)||expression_has_assignment(e->rhs)||
       expression_has_assignment(e->arg1)||expression_has_assignment(e->arg2))return true;
    for(ExprList*a=e->args;a;a=a->next)if(expression_has_assignment(a->expr))return true;
    return false;
}

static void emit_print_template(EmitCtx*x,Token text) {
    size_t pos=0,chunk=0;
    while(pos+1<text.len){
        if(text.start[pos]!='$'||text.start[pos+1]!='{'){pos++;continue;}
        emit_print_bytes(x,text.start+chunk,pos-chunk);
        size_t name=pos+2,end=name;
        while(end<text.len&&text.start[end]!='}')end++;
        if(end==text.len||end==name){
            fprintf(stderr,"line %zu: invalid string interpolation\n",x->function->name.line);exit(1);
        }
        size_t expr_len=end-name;
        char*expr_src=(char*)arena_alloc(x->arena,expr_len+1);
        memcpy(expr_src,text.start+name,expr_len);expr_src[expr_len]='\0';
        Lexer parser={.arena=x->arena,.src=expr_src,.line=x->function->name.line};
        lex_next(&parser);
        Expr*value=parse_expr(x->arena,&parser);
        if(parser.cur.kind!=TOK_EOF||expression_has_assignment(value)){
            fprintf(stderr,"line %zu: interpolation requires a value expression\n",x->function->name.line);exit(1);
        }
        emit_print_value(x,value);
        pos=end+1;chunk=pos;
    }
    emit_print_bytes(x,text.start+chunk,text.len-chunk);
}

static void emit_print_expr(EmitCtx*x,Expr*e) {
    if(e&&e->kind==EXPR_STR)emit_print_template(x,e->name);
    else emit_print_value(x,e);
}

static bool is_integer_type(TokenKind kind) {
    return kind==TOK_INT_TYPE||kind==TOK_U8||kind==TOK_U16||kind==TOK_U32||
           kind==TOK_U64||kind==TOK_USIZE;
}

static void emit_numeric_expr(EmitCtx*x,Expr*e) {
    if(expr_type(x,e).kind!=TOK_INPUT_VALUE){
        emit_expr(x,e);return;
    }
    CodeBuf*c=x->cb;
    emit_expr(x,e);
    emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC3);
    emit_u8(c,0x49);emit_u8(c,0x83);emit_u8(c,0x3B);emit_u8(c,0);
    size_t parse_text=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
    emit_u8(c,0x49);emit_u8(c,0x8B);emit_u8(c,0x43);emit_u8(c,0x08);
    size_t done=c->len;emit_u8(c,0xE9);emit_i32(c,0);
    patch_jump(c,parse_text);
    emit_u8(c,0x49);emit_u8(c,0x8B);emit_u8(c,0x73);emit_u8(c,0x08);
    emit_parse_decimal(c,false);
    patch_jump(c,done);
}

static void emit_cast_expr(EmitCtx*x,Expr*e) {
    Token source=expr_type(x,e->lhs);
    TokenKind target=e->name.kind;
    bool source_integer=is_integer_type(source.kind)||source.kind==TOK_BOOL;
    if(target==TOK_STRING){
        if(source.kind!=TOK_STRING){
            fprintf(stderr,"line %zu: string(value) is only a print conversion; use ${value} in a string literal elsewhere\n",e->name.line);
            exit(1);
        }
        emit_expr(x,e->lhs);return;
    }
    if(target==TOK_BOOL){
        if(source.kind==TOK_DOUBLE){
            emit_expr(x,e->lhs);
            emit_u8(x->cb,0x66);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x6E);emit_u8(x->cb,0xC0);
            emit_u8(x->cb,0x66);emit_u8(x->cb,0x0F);emit_u8(x->cb,0xEF);emit_u8(x->cb,0xC9);
            emit_u8(x->cb,0x66);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x2E);emit_u8(x->cb,0xC1);
            emit_u8(x->cb,0x0F);emit_u8(x->cb,0x95);emit_u8(x->cb,0xC0);
            emit_u8(x->cb,0x0F);emit_u8(x->cb,0x9A);emit_u8(x->cb,0xC2);
            emit_u8(x->cb,0x08);emit_u8(x->cb,0xD0);
            emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0xB6);emit_u8(x->cb,0xC0);return;
        }
        if(!source_integer){
            fprintf(stderr,"line %zu: bool(value) requires a numeric or boolean value\n",e->name.line);exit(1);
        }
        emit_expr(x,e->lhs);
        emit_u8(x->cb,0x48);emit_u8(x->cb,0x85);emit_u8(x->cb,0xC0);
        emit_u8(x->cb,0x0F);emit_u8(x->cb,0x95);emit_u8(x->cb,0xC0);
        emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0xB6);emit_u8(x->cb,0xC0);return;
    }
    if(target==TOK_DOUBLE){
        if(source.kind==TOK_DOUBLE){emit_expr(x,e->lhs);return;}
        if(!source_integer){
            fprintf(stderr,"line %zu: double(value) requires a numeric or boolean value\n",e->name.line);exit(1);
        }
        emit_expr(x,e->lhs);
        if(source.kind==TOK_U64||source.kind==TOK_USIZE){
            emit_u8(x->cb,0x48);emit_u8(x->cb,0x85);emit_u8(x->cb,0xC0);
            size_t nonnegative=x->cb->len;emit_u8(x->cb,0x0F);emit_u8(x->cb,0x89);emit_i32(x->cb,0);
            emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0xBA);emit_u8(x->cb,0xF8);emit_u8(x->cb,63);
            emit_u8(x->cb,0xF2);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x2A);emit_u8(x->cb,0xC0);
            emit_u8(x->cb,0x48);emit_u8(x->cb,0xBA);emit_u64(x->cb,UINT64_C(0x43E0000000000000));
            emit_u8(x->cb,0x66);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x6E);emit_u8(x->cb,0xCA);
            emit_u8(x->cb,0xF2);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x58);emit_u8(x->cb,0xC1);
            size_t done=x->cb->len;emit_u8(x->cb,0xE9);emit_i32(x->cb,0);
            patch_jump(x->cb,nonnegative);
            emit_u8(x->cb,0xF2);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x2A);emit_u8(x->cb,0xC0);
            patch_jump(x->cb,done);
        }else{
            emit_u8(x->cb,0xF2);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x2A);emit_u8(x->cb,0xC0);
        }
        emit_u8(x->cb,0x66);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x7E);emit_u8(x->cb,0xC0);return;
    }
    if(is_integer_type(target)){
        if(source.kind==TOK_INPUT_VALUE){
            emit_numeric_expr(x,e->lhs);
        }else if(source.kind==TOK_STRING){
            emit_expr(x,e->lhs);emit_u8(x->cb,0x48);emit_u8(x->cb,0x89);emit_u8(x->cb,0xC6);
            emit_parse_decimal(x->cb,false);
        }else if(source.kind==TOK_DOUBLE){
            emit_expr(x,e->lhs);
            emit_u8(x->cb,0x66);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x6E);emit_u8(x->cb,0xC0);
            emit_u8(x->cb,0xF2);emit_u8(x->cb,0x48);emit_u8(x->cb,0x0F);emit_u8(x->cb,0x2C);emit_u8(x->cb,0xC0);
        }else if(source_integer)emit_expr(x,e->lhs);
        else{
            fprintf(stderr,"line %zu: integer conversion requires an integer, double, boolean, or decimal string\n",e->name.line);exit(1);
        }
        if(target==TOK_U8){emit_u8(x->cb,0x25);emit_u32(x->cb,0xFF);}
        else if(target==TOK_U16){emit_u8(x->cb,0x25);emit_u32(x->cb,0xFFFF);}
        else if(target==TOK_U32){emit_u8(x->cb,0x89);emit_u8(x->cb,0xC0);}
        return;
    }
    fprintf(stderr,"line %zu: unsupported type conversion\n",e->name.line);exit(1);
}

static void emit_arg_register_pop(CodeBuf*cb,size_t index) {
    static const uint8_t pops[]={0x5F,0x5E,0x5A,0x59};
    if(index<4)emit_u8(cb,pops[index]);
    else{emit_u8(cb,0x41);emit_u8(cb,index==4?0x58:0x59);}
}

static void emit_call_arguments(EmitCtx*x,Function*f,ExprList*actuals,
                                Expr*receiver,bool has_receiver,bool receiver_in_rax) {
    CodeBuf*cb=x->cb;size_t count=0;
    for(Param*p=f->params;p;p=p->next)count++;
    if(count>((f->owner&&!f->is_static)?5u:6u)){fprintf(stderr,"line %zu: function has too many parameters for the native ABI\n",f->name.line);exit(1);}
    if(has_receiver){
        if(!receiver_in_rax)emit_expr(x,receiver);
        emit_u8(cb,0x50);
    }
    Expr*values[6]={0};ExprList*a=actuals;Param*p=f->params;size_t i=0;
    for(;p;p=p->next,i++){
        values[i]=a?a->expr:p->def;
        if(!values[i]){fprintf(stderr,"line %zu: missing argument for parameter '%.*s'\n",f->name.line,(int)p->name.len,p->name.start);exit(1);}
        if(a)a=a->next;
    }
    if(a){fprintf(stderr,"line %zu: too many function arguments\n",f->name.line);exit(1);}
    for(i=0;i<count;i++){emit_expr(x,values[i]);emit_u8(cb,0x50);}
    for(i=count;i>0;i--)emit_arg_register_pop(cb,i-1+(has_receiver?1:0));
    if(has_receiver)emit_arg_register_pop(cb,0);
}

static bool class_has_constructor(Program*p,Class*c) {
    for(Function*f=p->functions;f;f=f->next)if(f->owner==c&&f->is_constructor)return true;
    return false;
}

static bool class_has_destructor(Program*p,Class*c) {
    for(Class*runtime=p->classes;runtime;runtime=runtime->next){
        if(runtime->is_interface)continue;
        if(!is_subclass(runtime,c))continue;
        for(Class*k=runtime;k;k=k->base){
            if(k->destructor)return true;
            if(k==c)break;
        }
    }
    return false;
}

static void emit_ctor_call(EmitCtx*x,Class*c,ExprList*args) {
    Function*ctor=resolve_overload(x,c,c->name,args,false,false,true,NULL);
    if(ctor){
        if(!can_access(ctor->access,ctor->owner,x)){
            fprintf(stderr,"line %zu: constructor for '%.*s' is not accessible here\n",ctor->name.line,(int)c->name.len,c->name.start);exit(1);
        }
        emit_u8(x->cb,0x50);emit_call_arguments(x,ctor,args,NULL,true,true);
        emit_call_fixup(x,ctor);emit_u8(x->cb,0x58);return;
    }
    if(expr_list_count(args)){
        fprintf(stderr,"line %zu: no matching constructor overload for '%.*s'\n",c->name.line,(int)c->name.len,c->name.start);exit(1);
    }
    if(class_has_constructor(x->program,c)){
        fprintf(stderr,"line %zu: no default constructor overload for '%.*s'\n",c->name.line,(int)c->name.len,c->name.start);exit(1);
    }
    if(c->base)emit_ctor_call(x,c->base,NULL);
}

static void emit_new_table(EmitCtx*x,Class*c) {
    CodeBuf*cb=x->cb;
    uint64_t row_bytes=(uint64_t)MAX_TABLE_ROWS*class_size(c);
    emit_mmap(cb,row_bytes);emit_store_rax_rbp(cb,SCRATCH_TABLE_BASE);
    emit_mmap(cb,class_size(c)+24);emit_store_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x00);emit_u32(cb,c->type_id);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x40);emit_u8(cb,8);
    emit_u32(cb,(uint32_t)(class_size(c)+24));
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x80);emit_u32(cb,(uint32_t)class_size(c));emit_u32(cb,0);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x80);emit_u32(cb,(uint32_t)(class_size(c)+8));emit_u32(cb,MAX_TABLE_ROWS);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_TABLE_BASE);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x90);emit_u32(cb,(uint32_t)(class_size(c)+16));
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
}

static void emit_object_header(CodeBuf*cb,Class*c) {
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x00);emit_u32(cb,c->type_id);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x40);emit_u8(cb,0x08);emit_u32(cb,(uint32_t)class_size(c));
}

static void emit_new_object(EmitCtx*x,Expr*e) {
    Class*c=class_find(x->program,e->name);
    if(!c){fprintf(stderr,"line %zu: unknown class\n",e->name.line);exit(1);}
    if(c->is_interface){fprintf(stderr,"line %zu: cannot instantiate an interface\n",e->name.line);exit(1);}
    if(c->is_table){
        if(expr_list_count(e->args)){fprintf(stderr,"line %zu: table constructor takes no arguments\n",e->name.line);exit(1);}
        emit_new_table(x,c);return;
    }
    emit_mmap(x->cb,class_size(c));
    emit_object_header(x->cb,c);
    emit_ctor_call(x,c,e->args);
}

static void emit_resize_array(EmitCtx*,Expr*);
static void emit_destroy_pointer(EmitCtx*,Class*);
static void emit_load_rax_rbp(CodeBuf*,int32_t);
static void emit_mmap_rsi(CodeBuf*);

static size_t collection_stride(CollectionKind kind) {
    return kind==COLLECTION_MAP?16:8;
}

static bool collection_is_ring(CollectionKind kind) {
    return kind==COLLECTION_QUEUE||kind==COLLECTION_CIRCULAR_QUEUE||
           kind==COLLECTION_VRING||kind==COLLECTION_RING||
           kind==COLLECTION_CIRCULAR_LINKED_LIST;
}

static bool collection_is_indexable(CollectionKind kind) {
    return kind==COLLECTION_LIST||kind==COLLECTION_TUPLE||
           kind==COLLECTION_LINKED_LIST||kind==COLLECTION_CIRCULAR_LINKED_LIST;
}

static size_t expr_args_count(ExprList*args) {
    size_t count=0;for(;args;args=args->next)count++;return count;
}

static void emit_exit_failure(CodeBuf*cb) {
    emit_u8(cb,0xB8);emit_u32(cb,60);
    emit_u8(cb,0xBF);emit_u32(cb,1);
    emit_u8(cb,0x0F);emit_u8(cb,0x05);
    emit_u8(cb,0x0F);emit_u8(cb,0x0B);
}

static size_t emit_jcc(CodeBuf*cb,uint8_t condition) {
    size_t pos=cb->len;
    emit_u8(cb,0x0F);emit_u8(cb,condition);
    emit_i32(cb,0);return pos;
}

static size_t emit_jmp(CodeBuf*cb) {
    size_t pos=cb->len;
    emit_u8(cb,0xE9);emit_i32(cb,0);return pos;
}

static void emit_collection_field_load(EmitCtx*x,uint8_t offset) {
    emit_load_rax_rbp(x->cb,SCRATCH_COLL_PTR);
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x8B);emit_u8(x->cb,0x40);emit_u8(x->cb,offset);
}

static void emit_collection_field_store(EmitCtx*x,uint8_t offset) {
    CodeBuf*cb=x->cb;
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_COLL_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x42);emit_u8(cb,offset);
}

static void emit_collection_field_immediate(EmitCtx*x,uint8_t offset,uint32_t value) {
    CodeBuf*cb=x->cb;
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_COLL_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x42);emit_u8(cb,offset);emit_u32(cb,value);
}

static void emit_matrix_allocate(EmitCtx*x) {
    CodeBuf*cb=x->cb;
    size_t failures[5],failure_count=0;
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_ROWS);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    failures[failure_count++]=emit_jcc(cb,0x8E);
    emit_u8(cb,0x48);emit_u8(cb,0x3D);emit_u32(cb,MAX_COLLECTION_ITEMS);
    failures[failure_count++]=emit_jcc(cb,0x87);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_COLS);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    failures[failure_count++]=emit_jcc(cb,0x8E);
    emit_u8(cb,0x48);emit_u8(cb,0x3D);emit_u32(cb,MAX_COLLECTION_ITEMS);
    failures[failure_count++]=emit_jcc(cb,0x87);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_ROWS);
    emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_COLS);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
    emit_u8(cb,0x48);emit_u8(cb,0x3D);emit_u32(cb,MAX_COLLECTION_ITEMS);
    failures[failure_count++]=emit_jcc(cb,0x87);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);

    emit_mmap(cb,24);emit_store_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    emit_mmap(cb,(uint64_t)MAX_COLLECTION_ITEMS*8);emit_store_rax_rbp(cb,SCRATCH_MATRIX_DATA);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_MATRIX_ROWS);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x10);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_MATRIX_COLS);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x50);emit_u8(cb,8);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_MATRIX_DATA);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x50);emit_u8(cb,16);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    size_t done=emit_jmp(cb);
    for(size_t i=0;i<failure_count;i++)patch_jump(cb,failures[i]);
    emit_exit_failure(cb);patch_jump(cb,done);
}

static void emit_matrix_new(EmitCtx*x,Expr*e) {
    if(!e->type_arg.start){
        fprintf(stderr,"line %zu: matrix requires an element type such as matrix<int>\n",e->name.line);exit(1);
    }
    if(e->args&&e->args->expr&&e->args->expr->kind==EXPR_MATRIX_LITERAL){
        if(e->args->next){
            fprintf(stderr,"line %zu: matrix literal constructor accepts one literal\n",e->name.line);exit(1);
        }
        Expr*literal=e->args->expr;
        literal->type_arg=e->type_arg;
        emit_u8(x->cb,0x48);emit_u8(x->cb,0xC7);emit_u8(x->cb,0x85);
        emit_i32(x->cb,-SCRATCH_MATRIX_ROWS);emit_u32(x->cb,(uint32_t)literal->rows);
        emit_u8(x->cb,0x48);emit_u8(x->cb,0xC7);emit_u8(x->cb,0x85);
        emit_i32(x->cb,-SCRATCH_MATRIX_COLS);emit_u32(x->cb,(uint32_t)literal->cols);
        emit_matrix_allocate(x);
        for(ExprList*cell=literal->args;cell;cell=cell->next){
            Token actual=expr_type(x,cell->expr);
            if(actual.start&&!same_token(actual,e->type_arg)){
                fprintf(stderr,"line %zu: matrix literal element type does not match matrix<%.*s>\n",
                        e->name.line,(int)e->type_arg.len,e->type_arg.start);exit(1);
            }
        }
        size_t i=0;
        for(ExprList*cell=literal->args;cell;cell=cell->next,i++){
            emit_expr(x,cell->expr);emit_u8(x->cb,0x50);
            emit_load_rax_rbp(x->cb,SCRATCH_MATRIX_DATA);
            emit_u8(x->cb,0x48);emit_u8(x->cb,0x89);emit_u8(x->cb,0xC1);emit_u8(x->cb,0x58);
            emit_u8(x->cb,0x48);emit_u8(x->cb,0x89);emit_u8(x->cb,0x81);
            emit_i32(x->cb,(int32_t)(i*8));
        }
        emit_load_rax_rbp(x->cb,SCRATCH_MATRIX_OUT);return;
    }
    if(expr_list_count(e->args)!=2){
        fprintf(stderr,"line %zu: matrix constructor expects row and column counts\n",e->name.line);exit(1);
    }
    emit_expr(x,e->args->expr);emit_store_rax_rbp(x->cb,SCRATCH_MATRIX_ROWS);
    emit_expr(x,e->args->next->expr);emit_store_rax_rbp(x->cb,SCRATCH_MATRIX_COLS);
    emit_matrix_allocate(x);
}

static void emit_matrix_index_address(EmitCtx*x,Expr*e) {
    if(!e||e->kind!=EXPR_INDEX||!e->lhs||e->lhs->kind!=EXPR_INDEX){
        fprintf(stderr,"line %zu: matrix access requires two indices\n",e?e->name.line:0);exit(1);
    }
    Expr*row=e->lhs;
    Expr*root=row->lhs;
    Token type=expr_type(x,root);
    if(!is_matrix_type(type)){
        fprintf(stderr,"line %zu: invalid matrix row access\n",e->name.line);exit(1);
    }
    emit_expr(x,row->rhs);emit_store_rax_rbp(x->cb,SCRATCH_MATRIX_I);
    emit_expr(x,e->rhs);emit_store_rax_rbp(x->cb,SCRATCH_MATRIX_J);
    emit_expr(x,root);emit_store_rax_rbp(x->cb,SCRATCH_MATRIX_PTR);
    CodeBuf*cb=x->cb;size_t failures[4],count=0;
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);failures[count++]=emit_jcc(cb,0x88);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x10);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xD0);failures[count++]=emit_jcc(cb,0x83);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_J);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);failures[count++]=emit_jcc(cb,0x88);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x40);emit_u8(cb,8);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_J);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xD0);failures[count++]=emit_jcc(cb,0x83);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
    emit_u8(cb,0x48);emit_u8(cb,0x03);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);
    emit_u8(cb,0x48);emit_u8(cb,0xC1);emit_u8(cb,0xE0);emit_u8(cb,3);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,16);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xCA);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xD0);
    size_t done=emit_jmp(cb);
    for(size_t i=0;i<count;i++)patch_jump(cb,failures[i]);
    emit_exit_failure(cb);patch_jump(cb,done);
}

static void emit_table_index_address(EmitCtx*x,Expr*base,Expr*index,Class*c) {
    CodeBuf*cb=x->cb;
    emit_expr(x,index);emit_store_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    emit_expr(x,base);emit_store_rax_rbp(cb,SCRATCH_TABLE_PTR);
    size_t failures[2];
    emit_load_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    failures[0]=emit_jcc(cb,0x88);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x90);emit_u32(cb,(uint32_t)class_size(c));
    emit_load_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xD0);
    failures[1]=emit_jcc(cb,0x83);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x90);emit_u32(cb,(uint32_t)(class_size(c)+16));
    emit_load_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    if(class_size(c)<=INT32_MAX){
        emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(c));
    }else{fprintf(stderr,"error: table row is too large\n");exit(1);}
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xD0);
    size_t done=emit_jmp(cb);
    patch_jump(cb,failures[0]);patch_jump(cb,failures[1]);
    emit_exit_failure(cb);patch_jump(cb,done);
}

static void emit_matrix_load_linear(EmitCtx*x,int32_t matrix_off,int32_t index_off) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,matrix_off);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x50);emit_u8(cb,16);
    emit_load_rax_rbp(cb,index_off);
    emit_u8(cb,0x48);emit_u8(cb,0xC1);emit_u8(cb,0xE0);emit_u8(cb,3);
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xD0);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
}

static void emit_matrix_store_linear(EmitCtx*x,int32_t matrix_off,int32_t index_off,int32_t value_off) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,matrix_off);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x50);emit_u8(cb,16);
    emit_load_rax_rbp(cb,index_off);
    emit_u8(cb,0x48);emit_u8(cb,0xC1);emit_u8(cb,0xE0);emit_u8(cb,3);
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xD0);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);
    emit_load_rax_rbp(cb,value_off);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x01);
}

static void emit_matrix_compute_index(EmitCtx*x,int32_t matrix_off,int32_t row_off,
                                      int32_t col_off,int32_t index_off) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,row_off);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,matrix_off);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
    emit_u8(cb,0x48);emit_u8(cb,0x03);emit_u8(cb,0x85);emit_i32(cb,-col_off);
    emit_store_rax_rbp(cb,index_off);
}

static void emit_matrix_binary(EmitCtx*x,Expr*e) {
    if(e->op!=TOK_PLUS&&e->op!=TOK_MINUS&&e->op!=TOK_STAR){
        fprintf(stderr,"line %zu: matrices support only +, -, and * operators\n",e->name.line);exit(1);
    }
    Token left_type=matrix_element_type(x,e->lhs),right_type=matrix_element_type(x,e->rhs);
    if(!left_type.start||!same_token(left_type,right_type)){
        fprintf(stderr,"line %zu: matrix operations require matching element types\n",e->name.line);exit(1);
    }
    bool floating=left_type.kind==TOK_DOUBLE;
    bool integer=left_type.kind==TOK_INT_TYPE||left_type.kind==TOK_U8||
                 left_type.kind==TOK_U16||left_type.kind==TOK_U32||
                 left_type.kind==TOK_U64||left_type.kind==TOK_USIZE;
    if(!floating&&!integer){
        fprintf(stderr,"line %zu: matrix algebra requires a numeric element type\n",e->name.line);exit(1);
    }
    CodeBuf*cb=x->cb;
    emit_expr(x,e->lhs);emit_store_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_expr(x,e->rhs);emit_store_rax_rbp(cb,SCRATCH_MATRIX_OTHER);
    size_t shape_failures[2],shape_count=0;
    if(e->op==TOK_STAR){
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_OTHER);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x10);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xD1);
        shape_failures[shape_count++]=emit_jcc(cb,0x85);
    }else{
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x10);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_OTHER);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x08);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xCA);
        shape_failures[shape_count++]=emit_jcc(cb,0x85);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x50);emit_u8(cb,8);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_OTHER);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xCA);
        shape_failures[shape_count++]=emit_jcc(cb,0x85);
    }
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_ROWS);
    emit_load_rax_rbp(cb,e->op==TOK_STAR?SCRATCH_MATRIX_OTHER:SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x40);emit_u8(cb,8);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_COLS);
    emit_matrix_allocate(x);

    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);emit_u32(cb,0);
    if(e->op==TOK_STAR){
        size_t outer=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_ROWS);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t outer_done=emit_jcc(cb,0x83);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);emit_u32(cb,0);
        size_t middle=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_J);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_COLS);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t middle_done=emit_jcc(cb,0x83);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_K);emit_u32(cb,0);
        size_t inner=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_K);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
        emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t inner_done=emit_jcc(cb,0x83);
        emit_matrix_compute_index(x,SCRATCH_MATRIX_PTR,SCRATCH_MATRIX_I,SCRATCH_MATRIX_K,SCRATCH_MATRIX_PRODUCT);
        emit_matrix_load_linear(x,SCRATCH_MATRIX_PTR,SCRATCH_MATRIX_PRODUCT);
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
        emit_matrix_compute_index(x,SCRATCH_MATRIX_OTHER,SCRATCH_MATRIX_K,SCRATCH_MATRIX_J,SCRATCH_MATRIX_PRODUCT);
        emit_matrix_load_linear(x,SCRATCH_MATRIX_OTHER,SCRATCH_MATRIX_PRODUCT);
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);
        emit_matrix_compute_index(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_I,SCRATCH_MATRIX_J,SCRATCH_MATRIX_PRODUCT);
        if(floating){
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x6E);emit_u8(cb,0xC0);
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x6E);emit_u8(cb,0xC8);
            emit_u8(cb,0xF2);emit_u8(cb,0x0F);emit_u8(cb,0x59);emit_u8(cb,0xC1);
            emit_matrix_load_linear(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_PRODUCT);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x6E);emit_u8(cb,0xD0);
            emit_u8(cb,0xF2);emit_u8(cb,0x0F);emit_u8(cb,0x58);emit_u8(cb,0xC2);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x7E);emit_u8(cb,0xC0);
        }else{
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_VALUE);emit_u8(cb,0x50);
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
            emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
            emit_u8(cb,0x50);emit_matrix_load_linear(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_PRODUCT);
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
            emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);
        }
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
        emit_matrix_store_linear(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_PRODUCT,SCRATCH_MATRIX_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_K);
        emit_u8(cb,0xE9);size_t inner_back=cb->len;emit_i32(cb,(int32_t)(inner-(inner_back+4)));
        patch_jump(cb,inner_done);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);
        emit_u8(cb,0xE9);size_t middle_back=cb->len;emit_i32(cb,(int32_t)(middle-(middle_back+4)));
        patch_jump(cb,middle_done);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);
        emit_u8(cb,0xE9);size_t outer_back=cb->len;emit_i32(cb,(int32_t)(outer-(outer_back+4)));
        patch_jump(cb,outer_done);
    }else{
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_K);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);emit_u32(cb,0);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_K);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t loop_done=emit_jcc(cb,0x83);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
        emit_matrix_load_linear(x,SCRATCH_MATRIX_PTR,SCRATCH_MATRIX_PRODUCT);
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
        emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
        emit_matrix_load_linear(x,SCRATCH_MATRIX_OTHER,SCRATCH_MATRIX_PRODUCT);
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);
        if(floating){
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x6E);emit_u8(cb,0xC0);
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x6E);emit_u8(cb,0xC8);
            emit_u8(cb,0xF2);emit_u8(cb,0x0F);emit_u8(cb,e->op==TOK_PLUS?0x58:0x5C);emit_u8(cb,0xC1);
            emit_u8(cb,0x66);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0x7E);emit_u8(cb,0xC0);
        }else{
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_VALUE);emit_u8(cb,0x50);
            emit_load_rax_rbp(cb,SCRATCH_MATRIX_RHS_VALUE);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
            emit_u8(cb,0x48);emit_u8(cb,e->op==TOK_PLUS?0x01:0x29);emit_u8(cb,0xC8);
        }
        emit_store_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
        emit_matrix_store_linear(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_I,SCRATCH_MATRIX_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);
        emit_u8(cb,0xE9);size_t back=cb->len;emit_i32(cb,(int32_t)(loop-(back+4)));
        patch_jump(cb,loop_done);
    }
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
    size_t done=emit_jmp(cb);
    for(size_t i=0;i<shape_count;i++)patch_jump(cb,shape_failures[i]);
    emit_exit_failure(cb);patch_jump(cb,done);
}

static void emit_matrix_transpose(EmitCtx*x,Expr*receiver) {
    CodeBuf*cb=x->cb;
    emit_expr(x,receiver);emit_store_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x40);emit_u8(cb,8);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_ROWS);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_COLS);
    emit_matrix_allocate(x);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);emit_u32(cb,0);
    size_t outer=cb->len;
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,0);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t outer_done=emit_jcc(cb,0x83);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);emit_u32(cb,0);
    size_t inner=cb->len;
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_J);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t inner_done=emit_jcc(cb,0x83);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_I);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_PTR);emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
    emit_u8(cb,0x48);emit_u8(cb,0x03);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
    emit_matrix_load_linear(x,SCRATCH_MATRIX_PTR,SCRATCH_MATRIX_PRODUCT);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_VALUE);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_J);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
    emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
    emit_u8(cb,0x48);emit_u8(cb,0x03);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);
    emit_store_rax_rbp(cb,SCRATCH_MATRIX_PRODUCT);
    emit_matrix_store_linear(x,SCRATCH_MATRIX_OUT,SCRATCH_MATRIX_PRODUCT,SCRATCH_MATRIX_VALUE);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_J);
    emit_u8(cb,0xE9);size_t inner_back=cb->len;emit_i32(cb,(int32_t)(inner-(inner_back+4)));
    patch_jump(cb,inner_done);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_MATRIX_I);
    emit_u8(cb,0xE9);size_t outer_back=cb->len;emit_i32(cb,(int32_t)(outer-(outer_back+4)));
    patch_jump(cb,outer_done);
    emit_load_rax_rbp(cb,SCRATCH_MATRIX_OUT);
}

static void emit_matrix_method_call(EmitCtx*x,Expr*e) {
    CodeBuf*cb=x->cb;size_t argc=expr_list_count(e->args);
    if(tok_eq(e->name,"transpose")){
        if(argc){fprintf(stderr,"line %zu: transpose expects no arguments\n",e->name.line);exit(1);}
        emit_matrix_transpose(x,e->lhs);return;
    }
    if(tok_eq(e->name,"rows")||tok_eq(e->name,"cols")||tok_eq(e->name,"size")){
        if(argc){fprintf(stderr,"line %zu: matrix dimension query expects no arguments\n",e->name.line);exit(1);}
        emit_expr(x,e->lhs);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x80);emit_u32(cb,tok_eq(e->name,"cols")?8:0);
        if(tok_eq(e->name,"size")){
            emit_u8(cb,0x50);emit_expr(x,e->lhs);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x48);emit_u8(cb,8);
            emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);
        }
        return;
    }
    if(tok_eq(e->name,"get")||tok_eq(e->name,"set")){
        size_t expected=tok_eq(e->name,"get")?2:3;
        if(argc!=expected){fprintf(stderr,"line %zu: matrix %.*s expects %zu arguments\n",
                e->name.line,(int)e->name.len,e->name.start,expected);exit(1);}
        Expr row={.kind=EXPR_INDEX,.lhs=e->lhs,.rhs=e->args->expr};
        Expr cell={.kind=EXPR_INDEX,.lhs=&row,.rhs=e->args->next->expr,.name=e->name};
        emit_matrix_index_address(x,&cell);
        if(expected==2){emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);return;}
        Token want=matrix_element_type(x,e->lhs),actual=expr_type(x,e->args->next->next->expr);
        if(actual.start&&!same_token(want,actual)){
            fprintf(stderr,"line %zu: matrix value type does not match matrix<%.*s>\n",
                    e->name.line,(int)want.len,want.start);exit(1);
        }
        emit_u8(cb,0x50);emit_expr(x,e->args->next->next->expr);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x08);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,1);return;
    }
    fprintf(stderr,"line %zu: unsupported matrix operation '%.*s'\n",e->name.line,(int)e->name.len,e->name.start);exit(1);
}

static void emit_collection_slot_address(EmitCtx*x,CollectionKind kind,int32_t index_off) {
    CodeBuf*cb=x->cb;size_t stride=collection_stride(kind);
    emit_u8(cb,0x4C);emit_u8(cb,0x8B);emit_u8(cb,0x9D);emit_i32(cb,-SCRATCH_COLL_PTR);
    emit_u8(cb,0x49);emit_u8(cb,0x8B);emit_u8(cb,0x53);emit_u8(cb,24);
    emit_load_rax_rbp(cb,index_off);
    if(collection_is_ring(kind)){
        emit_u8(cb,0x49);emit_u8(cb,0x8B);emit_u8(cb,0x4B);emit_u8(cb,16);
        emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);
        emit_u8(cb,0x4D);emit_u8(cb,0x8B);emit_u8(cb,0x43);emit_u8(cb,8);
        emit_u8(cb,0x4C);emit_u8(cb,0x39);emit_u8(cb,0xC0);
        size_t wrapped=emit_jcc(cb,0x82);
        emit_u8(cb,0x4C);emit_u8(cb,0x29);emit_u8(cb,0xC0);
        patch_jump(cb,wrapped);
    }
    emit_u8(cb,0x48);emit_u8(cb,0xC1);emit_u8(cb,0xE0);emit_u8(cb,(uint8_t)(stride==16?4:3));
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC2);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xD0);
}

static void emit_collection_index_guard(EmitCtx*x,int32_t index_off) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,index_off);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    size_t negative=emit_jcc(cb,0x8C);
    emit_u8(cb,0x50);emit_collection_field_load(x,0);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t outside=emit_jcc(cb,0x83);
    size_t good=emit_jmp(cb);
    patch_jump(cb,negative);
    emit_exit_failure(cb);
    patch_jump(cb,outside);
    emit_exit_failure(cb);
    patch_jump(cb,good);
}

static void emit_collection_index_address(EmitCtx*x,Expr*base,Expr*index,CollectionKind kind) {
    CodeBuf*cb=x->cb;
    emit_expr(x,index);emit_u8(cb,0x50);
    emit_expr(x,base);emit_u8(cb,0x50);
    emit_u8(cb,0x58);emit_store_rax_rbp(cb,SCRATCH_COLL_PTR);
    emit_u8(cb,0x58);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
    emit_collection_index_guard(x,SCRATCH_COLL_INDEX);
    emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
}

static void emit_collection_new(EmitCtx*x,Expr*e) {
    CodeBuf*cb=x->cb;
    CollectionKind kind=collection_kind(e->name);
    size_t argc=expr_args_count(e->args),stride=collection_stride(kind);
    bool bounded=kind==COLLECTION_CIRCULAR_QUEUE||kind==COLLECTION_VRING||kind==COLLECTION_RING;
    if(kind==COLLECTION_TUPLE){
        if(argc>MAX_COLLECTION_ITEMS){fprintf(stderr,"line %zu: tuple exceeds the collection size limit\n",e->name.line);exit(1);}
        for(ExprList*a=e->args;a;a=a->next){emit_expr(x,a->expr);emit_u8(cb,0x50);}
        size_t bytes=argc?argc*stride:8;
        emit_mmap(cb,bytes);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_mmap(cb,32);emit_store_rax_rbp(cb,SCRATCH_COLL_PTR);
        emit_collection_field_immediate(x,0,(uint32_t)argc);
        emit_collection_field_immediate(x,8,(uint32_t)argc);
        emit_collection_field_immediate(x,16,0);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);emit_collection_field_store(x,24);
        for(size_t i=argc;i>0;i--){
            emit_u8(cb,0x58);
            emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE);
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);
            if(i>1){emit_u8(cb,0x48);emit_u8(cb,0x05);emit_u32(cb,(uint32_t)((i-1)*stride));}
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x01);
        }
        emit_load_rax_rbp(cb,SCRATCH_COLL_PTR);
        return;
    }
    if(bounded){
        if(argc!=1){fprintf(stderr,"line %zu: %.*s requires one positive capacity argument\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
        emit_expr(x,e->args->expr);emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t zero=emit_jcc(cb,0x84);
        emit_u8(cb,0x48);emit_u8(cb,0x3D);emit_u32(cb,MAX_COLLECTION_ITEMS);
        size_t too_large=emit_jcc(cb,0x87);
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);
        emit_u8(cb,0x48);emit_u8(cb,0xC1);emit_u8(cb,0xE0);emit_u8(cb,(uint8_t)(stride==16?4:3));
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC6);emit_mmap_rsi(cb);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t mapped=emit_jcc(cb,0x89);
        emit_exit_failure(cb);patch_jump(cb,mapped);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        size_t allocation_done=emit_jmp(cb);
        patch_jump(cb,zero);emit_exit_failure(cb);
        patch_jump(cb,too_large);emit_exit_failure(cb);
        patch_jump(cb,allocation_done);
    }else{
        if(argc){fprintf(stderr,"line %zu: %.*s takes no constructor arguments\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
        emit_mmap(cb,(uint64_t)MAX_COLLECTION_ITEMS*stride);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0xB8);emit_u64(cb,MAX_COLLECTION_ITEMS);
        emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
    }
    emit_mmap(cb,32);emit_store_rax_rbp(cb,SCRATCH_COLL_PTR);
    emit_collection_field_immediate(x,0,0);
    emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_collection_field_store(x,8);
    emit_collection_field_immediate(x,16,0);
    emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);emit_collection_field_store(x,24);
    emit_load_rax_rbp(cb,SCRATCH_COLL_PTR);
}

static void emit_collection_set_bool(CodeBuf*cb,uint32_t value) {
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,value);
}

static void emit_collection_find(EmitCtx*x,CollectionKind kind,bool map_key) {
    CodeBuf*cb=x->cb;
    emit_collection_field_immediate(x,0x7f,0); /* replaced below: initialize scratch index */
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_FOUND);emit_u32(cb,0);
    size_t loop=cb->len;
    emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
    emit_collection_field_load(x,0);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t end=emit_jcc(cb,0x8D);
    emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
    if(map_key){
        /* Map keys occupy the first word of each pair. */
    }
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t match=emit_jcc(cb,0x84);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
    size_t again=emit_jmp(cb);patch_jump(cb,again);patch_jump(cb,end);
    size_t not_found=emit_jmp(cb);
    patch_jump(cb,match);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_FOUND);emit_u32(cb,1);
    size_t finish=emit_jmp(cb);
    patch_jump(cb,not_found);patch_jump(cb,finish);
}

static void emit_collection_shift_remove(EmitCtx*x,CollectionKind kind,bool two_words) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
    emit_u8(cb,0x58);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
    size_t loop=cb->len;
    emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_u8(cb,0x50);
    emit_collection_field_load(x,0);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t done=emit_jcc(cb,0x8D);
    emit_collection_slot_address(x,kind,SCRATCH_COLL_CAP);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC2);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x02);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE);
    if(two_words){
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x42);emit_u8(cb,8);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
    }
    emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC2);
    emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
    if(two_words){
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x42);emit_u8(cb,8);
    }
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_CAP);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
    size_t again=emit_jmp(cb);patch_jump(cb,again);patch_jump(cb,done);
    emit_collection_field_load(x,0);
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
    emit_collection_field_store(x,0);
}

static void emit_collection_argument_setup(EmitCtx*x,Expr*e,size_t argc) {
    CodeBuf*cb=x->cb;
    emit_expr(x,e->lhs);emit_u8(cb,0x50);
    for(ExprList*a=e->args;a;a=a->next){emit_expr(x,a->expr);emit_u8(cb,0x50);}
    for(size_t i=argc;i>0;i--){
        emit_u8(cb,0x58);
        emit_store_rax_rbp(cb,i==1?SCRATCH_COLL_VALUE:
                           i==2?SCRATCH_COLL_VALUE2:SCRATCH_COLL_VALUE2);
    }
    emit_u8(cb,0x58);emit_store_rax_rbp(cb,SCRATCH_COLL_PTR);
}

static void emit_collection_append(EmitCtx*x,CollectionKind kind,bool prepend,bool bounded) {
    CodeBuf*cb=x->cb;
    if(prepend&&kind!=COLLECTION_CIRCULAR_LINKED_LIST){
        emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x85);emit_jcc(cb,0x84);
        /* Replaced by a signed-safe conditional branch below. */
        cb->len-=6;
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t done=emit_jcc(cb,0x84);
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_CAP);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x08);
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        size_t again=emit_jmp(cb);patch_jump(cb,again);patch_jump(cb,done);
    }
    if(prepend&&kind==COLLECTION_CIRCULAR_LINKED_LIST){
        emit_collection_field_load(x,16);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t nonzero=emit_jcc(cb,0x85);
        emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        size_t ready=emit_jmp(cb);
        patch_jump(cb,nonzero);
        emit_collection_field_load(x,16);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        patch_jump(cb,ready);emit_collection_field_store(x,16);
    }
    if(bounded){
        emit_collection_field_load(x,0);emit_u8(cb,0x50);
        emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t has_space=emit_jcc(cb,0x82);
        emit_collection_set_bool(cb,0);
        size_t full=emit_jmp(cb);patch_jump(cb,has_space);
        if(prepend)emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
        else emit_collection_field_load(x,0);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC2);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
        emit_collection_field_store(x,0);emit_collection_set_bool(cb,1);
        patch_jump(cb,full);
        return;
    }
    if(!prepend)emit_collection_field_load(x,0);
    emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
    emit_collection_field_load(x,0);emit_u8(cb,0x50);
    emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t has_space=emit_jcc(cb,0x82);
    emit_exit_failure(cb);patch_jump(cb,has_space);
    if(prepend&&kind==COLLECTION_CIRCULAR_LINKED_LIST){
        emit_collection_field_load(x,16);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
    }else if(prepend){
        emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t done=emit_jcc(cb,0x84);
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x08);
        emit_load_rax_rbp(cb,SCRATCH_COLL_CAP);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        size_t again=emit_jmp(cb);patch_jump(cb,again);patch_jump(cb,done);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
    }
    emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC2);
    emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
    emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
    emit_collection_field_store(x,0);
    emit_collection_set_bool(cb,1);
}
static Function *find_method_signature(Program*p,Class*c,Function*signature) {
    for(Function*f=p->functions;f;f=f->next)
        if(f->owner==c&&!f->is_constructor&&!f->is_destructor&&
           same_token(f->name,signature->name)&&params_same(f->params,signature->params))return f;
    return NULL;
}

static Function *effective_method(Program*p,Class*c,Class*stop,Function*signature) {
    for(Class*scope=c;scope;scope=scope->base){
        Function*f=find_method_signature(p,scope,signature);
        if(f)return f;
        if(scope==stop)break;
    }
    return NULL;
}

static void emit_dynamic_method_call(EmitCtx*x,Function*m,Class*static_class) {
    CodeBuf*cb=x->cb;
    size_t branch_count=0;
    size_t end_jumps[128];
    for(Class*c=x->program->classes;c;c=c->next){
        if(c->is_interface)continue;
        if(c==static_class||!is_subclass(c,static_class))continue;
        Function*override=effective_method(x->program,c,static_class,m);
        if(!override||override==m)continue;
        if(branch_count>=128){fprintf(stderr,"error: too many method overrides\n");exit(1);}
        emit_u8(cb,0x81);emit_u8(cb,0x3F);emit_u32(cb,c->type_id);
        size_t next=cb->len;
        emit_u8(cb,0x0F);emit_u8(cb,0x85);emit_i32(cb,0);
        emit_call_fixup(x,override);
        end_jumps[branch_count++]=cb->len;
        emit_u8(cb,0xE9);emit_i32(cb,0);
        patch_jump(cb,next);
    }
    if(m->is_abstract){emit_u8(cb,0x0F);emit_u8(cb,0x0B);}
    else emit_call_fixup(x,m);
    for(size_t i=0;i<branch_count;i++)patch_jump(cb,end_jumps[i]);
}

static void emit_collection_method_call(EmitCtx*x,Expr*e,CollectionKind kind) {
    CodeBuf*cb=x->cb;
    size_t argc=expr_args_count(e->args);

    emit_expr(x,e->lhs);
    emit_store_rax_rbp(cb,SCRATCH_COLL_PTR);

    if(argc>=1){emit_expr(x,e->args->expr);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE);}
    if(argc>=2){emit_expr(x,e->args->next->expr);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);}

    if(tok_eq(e->name,"size")){
        emit_collection_field_load(x,0);return;
    }
    if(tok_eq(e->name,"empty")){
        emit_collection_field_load(x,0);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        emit_u8(cb,0x0F);emit_u8(cb,0x94);emit_u8(cb,0xC0);
        emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xB6);emit_u8(cb,0xC0);return;
    }
    if(tok_eq(e->name,"get")||tok_eq(e->name,"peek")||
       tok_eq(e->name,"first")||tok_eq(e->name,"last")){
        if(kind==COLLECTION_MAP && argc==1){
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_FOUND);emit_u32(cb,0);
            size_t loop=cb->len;
            emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
            emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
            emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
            size_t end=emit_jcc(cb,0x8D);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE2);
            emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
            size_t match=emit_jcc(cb,0x84);
            emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
            size_t back=cb->len;emit_u8(cb,0xE9);emit_i32(cb,(int32_t)(loop-(back+4)));
            patch_jump(cb,end);emit_u8(cb,0x31);emit_u8(cb,0xC0);
            size_t notfound=emit_jmp(cb);patch_jump(cb,match);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x40);emit_u8(cb,8);
            patch_jump(cb,notfound);return;
        }else if(argc==1){
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
            emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
            emit_collection_index_guard(x,SCRATCH_COLL_INDEX);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        }else if(tok_eq(e->name,"peek") &&
                 (kind==COLLECTION_STACK||kind==COLLECTION_QUEUE||
                  kind==COLLECTION_CIRCULAR_QUEUE||kind==COLLECTION_VRING||
                  kind==COLLECTION_RING)){
            if(kind==COLLECTION_STACK){
                emit_collection_field_load(x,0);
                emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
                size_t empty=emit_jcc(cb,0x84);
                emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
                emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
                emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
                emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
                size_t done=emit_jmp(cb);patch_jump(cb,empty);
                emit_u8(cb,0x31);emit_u8(cb,0xC0);patch_jump(cb,done);return;
            }
            emit_collection_field_load(x,0);
            emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
            size_t empty=emit_jcc(cb,0x84);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
            size_t done=emit_jmp(cb);patch_jump(cb,empty);
            emit_u8(cb,0x31);emit_u8(cb,0xC0);patch_jump(cb,done);return;
        }else if(tok_eq(e->name,"first")||tok_eq(e->name,"last")){
            emit_collection_field_load(x,0);
            emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
            size_t empty=emit_jcc(cb,0x84);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,0);
            if(tok_eq(e->name,"last")){
                emit_collection_field_load(x,0);
                emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
            }
            emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
            size_t done=emit_jmp(cb);patch_jump(cb,empty);
            emit_u8(cb,0x31);emit_u8(cb,0xC0);patch_jump(cb,done);return;
        }else{
            fprintf(stderr,"line %zu: invalid collection getter\n",e->name.line);exit(1);
        }
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);return;
    }

    if(tok_eq(e->name,"set")||tok_eq(e->name,"resize")){
        if(argc!=2 && tok_eq(e->name,"set")){
            fprintf(stderr,"line %zu: set expects an index and value\n",e->name.line);exit(1);
        }
        if(tok_eq(e->name,"set")){
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
            emit_collection_index_guard(x,SCRATCH_COLL_INDEX);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
            emit_collection_set_bool(cb,1);return;
        }
    }

    if(tok_eq(e->name,"resize")){
        if(argc!=1){fprintf(stderr,"line %zu: resize expects one size argument\n",e->name.line);exit(1);}
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t negative=emit_jcc(cb,0x8C);
        emit_collection_field_load(x,8);
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);
        emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t too_large=emit_jcc(cb,0x87);
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_collection_field_store(x,0);
        emit_collection_set_bool(cb,1);
        size_t done=emit_jmp(cb);
        patch_jump(cb,negative);emit_exit_failure(cb);
        patch_jump(cb,too_large);emit_exit_failure(cb);
        patch_jump(cb,done);return;
    }

    if(tok_eq(e->name,"put")){
        if(kind!=COLLECTION_MAP||argc!=2){fprintf(stderr,"line %zu: put expects a key and value on a map\n",e->name.line);exit(1);}
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_FOUND);
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t end=emit_jcc(cb,0x8D);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_FOUND);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t match=emit_jcc(cb,0x84);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
        size_t back=cb->len;emit_u8(cb,0xE9);emit_i32(cb,(int32_t)(loop-(back+4)));
        patch_jump(cb,match);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x40);emit_u8(cb,8);
        emit_collection_set_bool(cb,1);size_t put_done=emit_jmp(cb);
        patch_jump(cb,end);
        emit_collection_field_load(x,0);emit_u8(cb,0x50);
        emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t full=emit_jcc(cb,0x83);
        emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_FOUND);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x40);emit_u8(cb,8);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);emit_collection_field_store(x,0);
        emit_collection_set_bool(cb,1);size_t append_done=emit_jmp(cb);
        patch_jump(cb,full);emit_collection_set_bool(cb,0);
        patch_jump(cb,append_done);patch_jump(cb,put_done);return;
    }

    if(tok_eq(e->name,"remove")){
        if(argc!=1){fprintf(stderr,"line %zu: remove expects one argument\n",e->name.line);exit(1);}
        if(kind==COLLECTION_MAP||kind==COLLECTION_SET){
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_FOUND);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            size_t loop=cb->len;
            emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
            emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
            emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
            size_t end=emit_jcc(cb,0x8D);
            emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_FOUND);
            emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
            size_t match=emit_jcc(cb,0x84);
            emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
            size_t back=cb->len;emit_u8(cb,0xE9);emit_i32(cb,(int32_t)(loop-(back+4)));
            patch_jump(cb,end);emit_collection_set_bool(cb,0);size_t miss_done=emit_jmp(cb);
            patch_jump(cb,match);
            emit_collection_shift_remove(x,kind,kind==COLLECTION_MAP);
            emit_collection_set_bool(cb,1);patch_jump(cb,miss_done);return;
        }
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_collection_index_guard(x,SCRATCH_COLL_INDEX);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
        emit_collection_shift_remove(x,kind,false);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);return;
    }

    if(tok_eq(e->name,"add")&&kind==COLLECTION_SET){
        if(argc!=1){fprintf(stderr,"line %zu: set add expects one value\n",e->name.line);exit(1);}
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t end=emit_jcc(cb,0x8D);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t match=emit_jcc(cb,0x84);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
        size_t back=cb->len;emit_u8(cb,0xE9);emit_i32(cb,(int32_t)(loop-(back+4)));
        patch_jump(cb,end);
        emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_collection_field_load(x,0);emit_u8(cb,0x50);
        emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t full=emit_jcc(cb,0x83);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);emit_collection_field_store(x,0);
        emit_collection_set_bool(cb,1);size_t add_done=emit_jmp(cb);
        patch_jump(cb,full);emit_collection_set_bool(cb,0);
        patch_jump(cb,match);emit_collection_set_bool(cb,0);
        patch_jump(cb,add_done);return;
    }

    if(tok_eq(e->name,"add")||tok_eq(e->name,"append")||
       tok_eq(e->name,"prepend")||tok_eq(e->name,"push")||tok_eq(e->name,"enqueue")){
        if(argc!=1){fprintf(stderr,"line %zu: collection operation expects one value\n",e->name.line);exit(1);}
        bool bounded=(kind==COLLECTION_CIRCULAR_QUEUE||kind==COLLECTION_VRING||kind==COLLECTION_RING);
        emit_collection_field_load(x,0);emit_u8(cb,0x50);
        emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t has_space=emit_jcc(cb,0x82);
        size_t bounded_done=SIZE_MAX;
        if(bounded){
            emit_collection_set_bool(cb,0);
            bounded_done=emit_jmp(cb);
            patch_jump(cb,has_space);
            emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        }
        else{emit_exit_failure(cb);patch_jump(cb,has_space);emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);}

        if(tok_eq(e->name,"prepend")){
            if(kind==COLLECTION_CIRCULAR_LINKED_LIST){
                emit_collection_field_load(x,16);emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
                size_t zero=emit_jcc(cb,0x84);
                emit_collection_field_load(x,16);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
                size_t ready=emit_jmp(cb);patch_jump(cb,zero);
                emit_u8(cb,0x31);emit_u8(cb,0xC0);patch_jump(cb,ready);
                emit_collection_field_store(x,16);
                emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            }else{
                emit_collection_field_load(x,0);
                emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
                emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
                size_t loop=cb->len;
                emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
                emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
                size_t done_shift=emit_jcc(cb,0x78);
                emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
                emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
                emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE2);
                emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
                emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
                emit_store_rax_rbp(cb,SCRATCH_COLL_CAP);
                emit_collection_slot_address(x,kind,SCRATCH_COLL_CAP);
                emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC3);
                emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE2);
                emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x03);
                emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
                emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
                emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
                emit_u8(cb,0xE9);size_t back=cb->len;emit_i32(cb,(int32_t)(loop-(back+4)));
                patch_jump(cb,done_shift);
                emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            }
        }else if(kind==COLLECTION_QUEUE||kind==COLLECTION_CIRCULAR_QUEUE||
                 kind==COLLECTION_VRING||kind==COLLECTION_RING){
            emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        }else if(kind==COLLECTION_CIRCULAR_LINKED_LIST){
            emit_collection_field_load(x,0);emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        }

        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x02);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
        emit_collection_field_store(x,0);
        emit_collection_set_bool(cb,1);
        if(bounded_done!=SIZE_MAX)patch_jump(cb,bounded_done);
        return;
    }

    if(tok_eq(e->name,"pop")||tok_eq(e->name,"dequeue")){
        emit_collection_field_load(x,0);
        emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
        size_t empty=emit_jcc(cb,0x84);
        if(tok_eq(e->name,"pop")){
            emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        }else{
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,0);
        }
        emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC8);
        emit_collection_field_store(x,0);
        if(tok_eq(e->name,"dequeue")){
            emit_collection_field_load(x,16);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
            emit_store_rax_rbp(cb,SCRATCH_COLL_INDEX);
            emit_collection_field_load(x,8);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);
            emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);
            emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
            size_t no_wrap=emit_jcc(cb,0x82);
            emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
            patch_jump(cb,no_wrap);
            emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_collection_field_store(x,16);
        }
        emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
        size_t done=emit_jmp(cb);patch_jump(cb,empty);
        emit_u8(cb,0x31);emit_u8(cb,0xC0);patch_jump(cb,done);return;
    }

    if(tok_eq(e->name,"contains")){
        if(argc!=1){fprintf(stderr,"line %zu: contains expects one value\n",e->name.line);exit(1);}
        emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);emit_u32(cb,0);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_COLL_INDEX);emit_u8(cb,0x50);
        emit_collection_field_load(x,0);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t end=emit_jcc(cb,0x8D);
        emit_collection_slot_address(x,kind,SCRATCH_COLL_INDEX);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x00);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x8D);emit_i32(cb,-SCRATCH_COLL_VALUE);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t match=emit_jcc(cb,0x84);
        emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_COLL_INDEX);
        size_t back=cb->len;emit_u8(cb,0xE9);emit_i32(cb,(int32_t)(loop-(back+4)));
        patch_jump(cb,end);emit_u8(cb,0x31);emit_u8(cb,0xC0);
        size_t done_false=emit_jmp(cb);patch_jump(cb,match);
        emit_collection_set_bool(cb,1);patch_jump(cb,done_false);return;
    }

    fprintf(stderr,"line %zu: unsupported collection method '%.*s'\n",
            e->name.line,(int)e->name.len,e->name.start);
    exit(1);
}

static void emit_table_method_call(EmitCtx*x,Expr*e,Class*table) {
    CodeBuf*cb=x->cb;
    size_t argc=expr_list_count(e->args);
    if(tok_eq(e->name,"size")){
        if(argc){fprintf(stderr,"line %zu: table size expects no arguments\n",e->name.line);exit(1);}
        emit_expr(x,e->lhs);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x80);
        emit_u32(cb,(uint32_t)class_size(table));return;
    }
    if(!tok_eq(e->name,"add")){
        fprintf(stderr,"line %zu: unsupported table operation '%.*s'\n",e->name.line,(int)e->name.len,e->name.start);exit(1);
    }
    if(argc!=table->field_count||argc>8){
        fprintf(stderr,"line %zu: table add expects %zu column values (maximum 8)\n",
                e->name.line,table->field_count);exit(1);
    }
    static const int32_t value_offsets[]={SCRATCH_TABLE_VALUE0,SCRATCH_TABLE_VALUE1,
        SCRATCH_TABLE_VALUE2,SCRATCH_TABLE_VALUE3,SCRATCH_TABLE_VALUE4,
        SCRATCH_TABLE_VALUE5,SCRATCH_TABLE_VALUE6,SCRATCH_TABLE_VALUE7};
    ExprList*a=e->args;size_t field_index=0;
    for(Field*f=table->fields;f;f=f->next,field_index++,a=a->next){
        bool exact=false;
        if(!argument_type_matches(x,expr_type(x,a->expr),f->type,&exact,a->expr)){
            fprintf(stderr,"line %zu: table value type does not match column '%.*s'\n",
                    e->name.line,(int)f->name.len,f->name.start);exit(1);
        }
        emit_expr(x,a->expr);emit_store_rax_rbp(cb,value_offsets[field_index]);
    }
    emit_expr(x,e->lhs);emit_store_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x80);emit_u32(cb,(uint32_t)class_size(table));
    emit_u8(cb,0x48);emit_u8(cb,0x3D);emit_u32(cb,MAX_TABLE_ROWS);
    size_t full=emit_jcc(cb,0x83);
    emit_store_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x80);emit_u32(cb,(uint32_t)(class_size(table)+16));
    emit_store_rax_rbp(cb,SCRATCH_TABLE_BASE);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(table));
    emit_u8(cb,0x48);emit_u8(cb,0x03);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_TABLE_BASE);
    emit_store_rax_rbp(cb,SCRATCH_TABLE_ROW);

    emit_load_rax_rbp(cb,SCRATCH_TABLE_ROW);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x00);emit_u32(cb,table->type_id);
    emit_load_rax_rbp(cb,SCRATCH_TABLE_ROW);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x40);emit_u8(cb,8);
    emit_u32(cb,(uint32_t)class_size(table));
    field_index=0;
    for(Field*f=table->fields;f;f=f->next,field_index++){
        emit_load_rax_rbp(cb,value_offsets[field_index]);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_TABLE_ROW);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);
        emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x81);emit_i32(cb,(int32_t)f->offset);
    }
    emit_load_rax_rbp(cb,SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x80);emit_u32(cb,(uint32_t)class_size(table));
    emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x95);emit_i32(cb,-SCRATCH_TABLE_PTR);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x82);emit_u32(cb,(uint32_t)class_size(table));
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,1);
    size_t done=emit_jmp(cb);patch_jump(cb,full);emit_exit_failure(cb);patch_jump(cb,done);
}

static void emit_method_call(EmitCtx*x,Expr*e) {
    CollectionKind collection_kind_now=collection_kind(collection_receiver_type(x,e->lhs));
    if(collection_kind_now!=COLLECTION_NONE){
        emit_collection_method_call(x,e,collection_kind_now);return;
    }
    if(matrix_expression(x,e->lhs)){emit_matrix_method_call(x,e);return;}
    Class*table=table_class(x,e->lhs);
    if(table){emit_table_method_call(x,e,table);return;}
    if(e->lhs&&e->lhs->kind==EXPR_VAR){
        if(!sym_find(x->st,e->lhs->name)){
            ModuleImport*module=namespace_import(x,e->lhs->name);
            if(module){
                Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false,module->target);
                if(!f){
                    fprintf(stderr,"line %zu: module '%.*s' has no matching function '%.*s'\n",
                            e->name.line,(int)module->alias.len,module->alias.start,
                            (int)e->name.len,e->name.start);exit(1);
                }
                emit_call_arguments(x,f,e->args,NULL,false,false);emit_call_fixup(x,f);return;
            }
        }
        Class*static_owner=class_find(x->program,e->lhs->name);
        if(static_owner){
            Function*m=resolve_overload(x,static_owner,e->name,e->args,false,true,false,NULL);
            if(!m){fprintf(stderr,"line %zu: unknown static method or no matching overload\n",e->name.line);exit(1);}
            if(!m->is_static){fprintf(stderr,"line %zu: instance method '%.*s' cannot be called through class name\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
            if(!can_access(m->access,m->owner,x)){fprintf(stderr,"line %zu: method '%.*s' is not accessible here\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
            emit_call_arguments(x,m,e->args,NULL,false,false);emit_call_fixup(x,m);return;
        }
    }
    bool super_call=e->lhs&&e->lhs->kind==EXPR_VAR&&e->lhs->name.kind==TOK_SUPER;
    Class*c=super_call?(x->current_class?x->current_class->base:NULL):
                        class_find(x->program,expr_type(x,e->lhs));
    if(e->name.len==6&&memcmp(e->name.start,"resize",6)==0){
        VSym*array=e->lhs&&e->lhs->kind==EXPR_VAR?sym_find(x->st,e->lhs->name):NULL;
        if(!array||!array->is_array){
            fprintf(stderr,"line %zu: resize applies only to object arrays\n",e->name.line);exit(1);
        }
        if(expr_list_count(e->args)!=1){fprintf(stderr,"line %zu: resize expects one size argument\n",e->name.line);exit(1);}
        emit_resize_array(x,e);return;
    }
    Function*m=resolve_overload(x,c,e->name,e->args,false,true,false,NULL);
    if(!m){fprintf(stderr,"line %zu: unknown method or no matching overload\n",e->name.line);exit(1);}
    if(m->is_static){fprintf(stderr,"line %zu: static method '%.*s' cannot be called through an object\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
    if(!can_access(m->access,m->owner,x)){
        fprintf(stderr,"line %zu: method '%.*s' is not accessible here\n",e->name.line,(int)e->name.len,e->name.start);exit(1);
    }
    Expr this_expr={.kind=EXPR_VAR,.name={.kind=TOK_THIS,.start="this",.len=4,.line=e->name.line}};
    Expr*receiver=super_call?&this_expr:e->lhs;
    emit_call_arguments(x,m,e->args,receiver,true,false);
    if(super_call||m->access==ACCESS_PRIVATE)emit_call_fixup(x,m);
    else emit_dynamic_method_call(x,m,c);
}

static void emit_index_address(EmitCtx*x,Expr*e) {
    if(is_matrix_row_type(expr_type(x,e->lhs))){
        emit_matrix_index_address(x,e);return;
    }
    Class*table=table_class(x,e->lhs);
    if(table){
        emit_table_index_address(x,e->lhs,e->rhs,table);return;
    }
    CollectionKind collection_kind_now=collection_kind(collection_receiver_type(x,e->lhs));
    if(collection_kind_now!=COLLECTION_NONE){
        emit_collection_index_address(x,e->lhs,e->rhs,collection_kind_now);
        return;
    }
    Class*c=expr_class(x,e->lhs);
    if(!c){fprintf(stderr,"line %zu: indexing requires a class array\n",e->name.line);exit(1);}
    emit_expr(x,e->rhs);emit_u8(x->cb,0x50);
    emit_expr(x,e->lhs);
    emit_u8(x->cb,0x59); /* index -> rcx */
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x69);emit_u8(x->cb,0xC9);emit_u32(x->cb,(uint32_t)class_size(c));
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x01);emit_u8(x->cb,0xC8);
}

static void emit_static_load(EmitCtx*x,Field*f) {
    if(x->statics->count>=256){fprintf(stderr,"error: too many static fields\n");exit(1);}
    size_t patch=x->cb->len;
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x8B);emit_u8(x->cb,0x05);emit_i32(x->cb,0);
    x->statics->items[x->statics->count++]=(StaticFix){patch,f->static_slot};
}

static void emit_static_store(EmitCtx*x,Field*f) {
    if(x->statics->count>=256){fprintf(stderr,"error: too many static fields\n");exit(1);}
    size_t patch=x->cb->len;
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x89);emit_u8(x->cb,0x05);emit_i32(x->cb,0);
    x->statics->items[x->statics->count++]=(StaticFix){patch,f->static_slot};
}

static void emit_expr(EmitCtx*x,Expr*e) {
    if(!e){emit_u8(x->cb,0x31);emit_u8(x->cb,0xC0);return;}
    CodeBuf*c=x->cb;
    switch(e->kind){
        case EXPR_INT:emit_u8(c,0x48);emit_u8(c,0xB8);emit_u64(c,e->val);break;
        case EXPR_FLOAT:{uint64_t bits=0;memcpy(&bits,&e->fval,sizeof(double));emit_u8(c,0x48);emit_u8(c,0xB8);emit_u64(c,bits);break;}
        case EXPR_BOOL:emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,(uint32_t)e->val);break;
        case EXPR_NULL:emit_u8(c,0x31);emit_u8(c,0xC0);break;
        case EXPR_STR:
            emit_load_string(x,e->name);
            emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xF0);
            break;
        case EXPR_VAR:{
            if(x->current_class){
                Field*sf=static_field_find(x->current_class,e->name);
                if(sf){emit_static_load(x,sf);break;}
            }
            VSym*s=sym_find(x->st,e->name);if(!s){fprintf(stderr,"line %zu: undefined variable\n",e->name.line);exit(1);}
            emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x85);emit_i32(c,-s->off);break;
        }
        case EXPR_MEMBER:{
            if(e->lhs&&e->lhs->kind==EXPR_VAR){
                EnumDecl*enum_decl=enum_find(x->program,e->lhs->name);
                if(enum_decl){
                    EnumValue*v=enum_value_find(enum_decl,e->name);
                    if(!v){
                        fprintf(stderr,"line %zu: enum '%.*s' has no member '%.*s'\n",
                                e->name.line,(int)enum_decl->name.len,enum_decl->name.start,
                                (int)e->name.len,e->name.start);exit(1);
                    }
                    emit_u8(c,0x48);emit_u8(c,0xB8);emit_u64(c,v->value);break;
                }
            }
            Field*f=field_find_for_expr(x,e->lhs,e->name);
            if(!f){fprintf(stderr,"line %zu: unknown field\n",e->name.line);exit(1);}
            check_field_access(x,f,e->name);
            if(f->is_static){
                if(!(e->lhs&&e->lhs->kind==EXPR_VAR&&class_find(x->program,e->lhs->name))){
                    fprintf(stderr,"line %zu: static field '%.*s' must be accessed through its class\n",e->name.line,(int)e->name.len,e->name.start);exit(1);
                }
                emit_static_load(x,f);break;
            }
            emit_expr(x,e->lhs);
            if(f->struct_type){
                emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x80);emit_i32(c,(int32_t)f->offset);
            }else{
                emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x80);emit_i32(c,(int32_t)f->offset);
            }
            break;
        }
        case EXPR_INDEX:
            {
                if(is_matrix_row_type(expr_type(x,e->lhs))){
                    emit_matrix_index_address(x,e);
                    emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x00);
                    break;
                }
                Class*table=table_class(x,e->lhs);
                if(table){
                    emit_table_index_address(x,e->lhs,e->rhs,table);break;
                }
                CollectionKind collection_kind_now=collection_kind(collection_receiver_type(x,e->lhs));
                if(collection_kind_now!=COLLECTION_NONE){
                    emit_collection_index_address(x,e->lhs,e->rhs,collection_kind_now);
                    emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x00);
                }else{
                    emit_index_address(x,e);
                }
            }break;
        case EXPR_NEW_OBJECT:
            emit_new_object(x,e);break;
        case EXPR_NEW_ARRAY:
            fprintf(stderr,"line %zu: object arrays can only be initialized in a variable declaration\n",e->name.line);exit(1);
        case EXPR_NEW_COLLECTION:
            if(is_matrix_type(e->name))emit_matrix_new(x,e);
            else emit_collection_new(x,e);
            break;
        case EXPR_MATRIX_LITERAL:
            fprintf(stderr,"line %zu: matrix literal requires an explicit matrix<type> declaration\n",e->name.line);exit(1);
        case EXPR_UNARY:
            emit_numeric_expr(x,e->lhs);
            if(e->op==TOK_MINUS){emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xD8);}
            else if(e->op==TOK_BANG){emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);emit_u8(c,0x0F);emit_u8(c,0x94);emit_u8(c,0xC0);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0xC0);}
            else if(e->op==TOK_TILDE){emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xD0);}
            else if(e->op==TOK_INC||e->op==TOK_DEC){
                /* postfix increment/decrement: update only if lhs is variable */
                if(e->lhs->kind==EXPR_VAR){
                    VSym*s=sym_find(x->st,e->lhs->name);emit_u8(c,0x48);emit_u8(c,0xFF);
                    emit_u8(c,(uint8_t)(e->op==TOK_INC?0x85:0x8D));emit_i32(c,-s->off);
                }
            }break;
        case EXPR_ABS:
            emit_numeric_expr(x,e->lhs);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
            size_t skip=c->len;emit_u8(c,0x0F);emit_u8(c,0x89);emit_i32(c,0);
            emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xD8);patch_jump(c,skip);break;
        case EXPR_INPUT:{
            if(e->lhs)emit_print_expr(x,e->lhs);
            int32_t buffer_off=input_temp_offset(x,e),box_off=buffer_off+80;
            emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0xB5);emit_i32(c,-buffer_off);
            emit_u8(c,0x31);emit_u8(c,0xC0);
            emit_u8(c,0x31);emit_u8(c,0xFF);
            emit_u8(c,0xBA);emit_u32(c,64);
            emit_u8(c,0x0F);emit_u8(c,0x05);
            emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
            size_t no_input=c->len;emit_u8(c,0x0F);emit_u8(c,0x8E);emit_i32(c,0);
            emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC1);
            emit_u8(c,0xC6);emit_u8(c,0x04);emit_u8(c,0x06);emit_u8(c,0);
            emit_classify_input(c);
            emit_u8(c,0x45);emit_u8(c,0x85);emit_u8(c,0xDB);
            size_t as_string=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
            emit_parse_decimal(c,true);
            emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0x85);emit_i32(c,-box_off);emit_u32(c,0);
            emit_store_rax_rbp(c,box_off-8);
            size_t numeric_done=c->len;emit_u8(c,0xE9);emit_i32(c,0);
            patch_jump(c,as_string);
            emit_u8(c,0x4D);emit_u8(c,0x85);emit_u8(c,0xC9);
            size_t no_trim_a=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
            emit_u8(c,0x49);emit_u8(c,0xFF);emit_u8(c,0xC9);
            emit_u8(c,0x4A);emit_u8(c,0x80);emit_u8(c,0x3C);emit_u8(c,0x0E);emit_u8(c,'\n');
            size_t no_trim_b=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
            emit_u8(c,0x4A);emit_u8(c,0xC6);emit_u8(c,0x04);emit_u8(c,0x0E);emit_u8(c,0);
            emit_u8(c,0x4D);emit_u8(c,0x85);emit_u8(c,0xC9);
            size_t no_trim_c=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
            emit_u8(c,0x49);emit_u8(c,0xFF);emit_u8(c,0xC9);
            emit_u8(c,0x4A);emit_u8(c,0x80);emit_u8(c,0x3C);emit_u8(c,0x0E);emit_u8(c,'\r');
            size_t no_trim_d=c->len;emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,0);
            emit_u8(c,0x4A);emit_u8(c,0xC6);emit_u8(c,0x04);emit_u8(c,0x0E);emit_u8(c,0);
            patch_jump(c,no_trim_a);patch_jump(c,no_trim_b);
            patch_jump(c,no_trim_c);patch_jump(c,no_trim_d);
            emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x85);emit_i32(c,-buffer_off);
            emit_store_rax_rbp(c,box_off-8);
            emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0x85);emit_i32(c,-box_off);emit_u32(c,1);
            size_t string_done=c->len;emit_u8(c,0xE9);emit_i32(c,0);
            patch_jump(c,no_input);
            emit_u8(c,0xC6);emit_u8(c,0x06);emit_u8(c,0);
            emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x85);emit_i32(c,-buffer_off);
            emit_store_rax_rbp(c,box_off-8);
            emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0x85);emit_i32(c,-box_off);emit_u32(c,1);
            patch_jump(c,numeric_done);patch_jump(c,string_done);
            emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x85);emit_i32(c,-box_off);
            break;
        }
        case EXPR_CAST:emit_cast_expr(x,e);break;
        case EXPR_CALL:
            if(e->lhs){emit_method_call(x,e);break;}
            if(tok_eq(e->name,"print")){
                if(expr_list_count(e->args)!=1){fprintf(stderr,"line %zu: print expects one argument\n",e->name.line);exit(1);}
                emit_print_expr(x,e->arg1);break;
            }
            if(e->name.kind==TOK_SUPER){
                fprintf(stderr,"line %zu: super constructor calls are only valid as the first statement of a constructor\n",e->name.line);exit(1);
            }
            {
                Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false,NULL);
                if(!f){fprintf(stderr,"line %zu: no matching function overload for '%.*s'\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
                emit_call_arguments(x,f,e->args,NULL,false,false);emit_call_fixup(x,f);
            }break;
        case EXPR_BIN:{
            if(matrix_expression(x,e->lhs)){
                emit_matrix_binary(x,e);break;
            }
            if(e->op==TOK_AND_AND||e->op==TOK_OR_OR){
                emit_numeric_expr(x,e->lhs);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                size_t short_circuit=c->len;
                emit_u8(c,0x0F);emit_u8(c,e->op==TOK_AND_AND?0x84:0x85);emit_i32(c,0);
                emit_numeric_expr(x,e->rhs);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                emit_u8(c,0x0F);emit_u8(c,0x95);emit_u8(c,0xC0);
                emit_u8(c,0x48);emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0xC0);
                size_t done=c->len;emit_u8(c,0xE9);emit_i32(c,0);
                patch_jump(c,short_circuit);
                if(e->op==TOK_AND_AND){
                    emit_u8(c,0x31);emit_u8(c,0xC0);
                }else{
                    emit_u8(c,0xB8);emit_u32(c,1);
                }
                patch_jump(c,done);
                break;
            }
            emit_numeric_expr(x,e->lhs);emit_u8(c,0x50);
            emit_numeric_expr(x,e->rhs);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC1);emit_u8(c,0x58);
            if(e->op==TOK_PLUS){emit_u8(c,0x48);emit_u8(c,0x01);emit_u8(c,0xC8);}
            else if(e->op==TOK_MINUS){emit_u8(c,0x48);emit_u8(c,0x29);emit_u8(c,0xC8);}
            else if(e->op==TOK_STAR){emit_u8(c,0x48);emit_u8(c,0x0F);emit_u8(c,0xAF);emit_u8(c,0xC1);}
            else if(e->op==TOK_SLASH||e->op==TOK_PERCENT){emit_division_by_zero_check(c);emit_u8(c,0x48);emit_u8(c,0x99);emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xF9);if(e->op==TOK_PERCENT){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xD0);}}
            else if(e->op==TOK_AND){emit_u8(c,0x48);emit_u8(c,0x21);emit_u8(c,0xC8);}
            else if(e->op==TOK_BAR){emit_u8(c,0x48);emit_u8(c,0x09);emit_u8(c,0xC8);}
            else if(e->op==TOK_XOR){emit_u8(c,0x48);emit_u8(c,0x31);emit_u8(c,0xC8);}
            else if(e->op==TOK_SHL){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xCA);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xD1);emit_u8(c,0x48);emit_u8(c,0xD3);emit_u8(c,0xE0);}
            else if(e->op==TOK_SHR){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xCA);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xD1);emit_u8(c,0x48);emit_u8(c,0xD3);emit_u8(c,0xF8);}
            else if(e->op==TOK_CARET){
                /* rax=lhs, rcx=rhs, x86 inline repeated multiply */
                emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC0); /* r8 = lhs */
                emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xCA); /* rdx = rhs */
                emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,1); /* rax=1 */
                size_t loop_pos=c->len;
                emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xD2);
                size_t end=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
                emit_u8(c,0x49);emit_u8(c,0x0F);emit_u8(c,0xAF);emit_u8(c,0xC0); /* imul rax,r8 */
                emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0xCA);
                emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(loop_pos-(back+4)));
                patch_jump(c,end);
            }
            else if(e->op==TOK_EQEQ||e->op==TOK_NE||e->op==TOK_LT||e->op==TOK_LE||e->op==TOK_GT||e->op==TOK_GE){
                emit_u8(c,0x48);emit_u8(c,0x39);emit_u8(c,0xC8);
                uint8_t set=e->op==TOK_EQEQ?0x94:e->op==TOK_NE?0x95:e->op==TOK_LT?0x9C:e->op==TOK_LE?0x9E:e->op==TOK_GT?0x9F:0x9D;
                emit_u8(c,0x0F);emit_u8(c,set);emit_u8(c,0xC0);
                emit_u8(c,0x0F);emit_u8(c,0xB6);emit_u8(c,0xC0);
            }
            else if(e->op>=TOK_PLUS_EQ&&e->op<=TOK_SHR_EQ){
                TokenKind base=e->op==TOK_PLUS_EQ?TOK_PLUS:e->op==TOK_MINUS_EQ?TOK_MINUS:e->op==TOK_STAR_EQ?TOK_STAR:e->op==TOK_SLASH_EQ?TOK_SLASH:e->op==TOK_PERCENT_EQ?TOK_PERCENT:e->op==TOK_AND_EQ?TOK_AND:e->op==TOK_OR_EQ?TOK_BAR:TOK_SHL;
                (void)base;
            }
            break;
        }
    }
}

static void emit_store_rax_rbp(CodeBuf*c,int32_t off) {
    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-off);
}
static void emit_load_rax_rbp(CodeBuf*c,int32_t off) {
    emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x85);emit_i32(c,-off);
}
static void emit_mmap_rsi(CodeBuf*c) {
    emit_u8(c,0xB8);emit_u32(c,9);
    emit_u8(c,0x31);emit_u8(c,0xFF);
    emit_u8(c,0xBA);emit_u32(c,3);
    emit_u8(c,0x41);emit_u8(c,0xBA);emit_u32(c,0x22);
    emit_u8(c,0x49);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,UINT32_MAX);
    emit_u8(c,0x45);emit_u8(c,0x31);emit_u8(c,0xC9);
    emit_u8(c,0x0F);emit_u8(c,0x05);
}
static void emit_array_allocation_size(EmitCtx*x,Expr*size_expr,Class*c,int32_t len_off) {
    CodeBuf*cb=x->cb;
    emit_expr(x,size_expr);emit_store_rax_rbp(cb,len_off);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(c));
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    size_t nonzero=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x85);emit_i32(cb,0);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,1);
    patch_jump(cb,nonzero);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC6);
    emit_mmap_rsi(cb);
}
static void emit_array_init_loop(EmitCtx*x,Class*c,VSym*v,int32_t base_off,int32_t limit_off,int32_t start_off) {
    CodeBuf*cb=x->cb;
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_ARRAY_INDEX);emit_u32(cb,0);
    if(start_off){emit_load_rax_rbp(cb,start_off);emit_store_rax_rbp(cb,SCRATCH_ARRAY_INDEX);}
    size_t loop=cb->len;
    emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,limit_off);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t done=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x8D);emit_i32(cb,0);
    emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(c));
    emit_u8(cb,0x50);emit_load_rax_rbp(cb,base_off);emit_u8(cb,0x59);
    emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);
    emit_object_header(cb,c);
    emit_ctor_call(x,c,NULL);
    emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
    emit_store_rax_rbp(cb,SCRATCH_ARRAY_INDEX);
    emit_u8(cb,0xE9);size_t back=cb->len;emit_i32(cb,(int32_t)(loop-(back+4)));
    patch_jump(cb,done);
    (void)v;
}

static void emit_array_init(EmitCtx*x,Expr*e,VSym*v) {
    Class*c=class_find(x->program,e->name);
    if(!c){fprintf(stderr,"line %zu: unknown array element class\n",e->name.line);exit(1);}
    if(c->is_interface){fprintf(stderr,"line %zu: object arrays require a concrete class\n",e->name.line);exit(1);}
    emit_array_allocation_size(x,e->lhs,c,v->len_off);
    emit_store_rax_rbp(x->cb,v->off);
    emit_array_init_loop(x,c,v,v->off,v->len_off,0);
}

static void emit_unmap_array(EmitCtx*,int32_t,int32_t,Class*);

static void emit_resize_array(EmitCtx*x,Expr*e) {
    VSym*v=sym_find(x->st,e->lhs->name);Class*c=v?class_find(x->program,v->type):NULL;
    if(!v||!c){fprintf(stderr,"line %zu: resize receiver is not a class array\n",e->name.line);exit(1);}
    CodeBuf*cb=x->cb;size_t object_size=class_size(c);
    emit_expr(x,e->arg1);emit_store_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);
    emit_load_rax_rbp(cb,v->len_off);emit_store_rax_rbp(cb,SCRATCH_ARRAY_OLDLEN);
    emit_load_rax_rbp(cb,v->off);emit_store_rax_rbp(cb,SCRATCH_ARRAY_PTR);

    size_t shrink_skip=0;
    if(class_has_destructor(x->program,c)){
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_OLDLEN);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        shrink_skip=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x8D);emit_i32(cb,0);
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);emit_store_rax_rbp(cb,SCRATCH_ARRAY_INDEX);
        size_t loop=cb->len;
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x50);
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_OLDLEN);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
        emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
        size_t done=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x8D);emit_i32(cb,0);
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)object_size);
        emit_u8(cb,0x50);emit_load_rax_rbp(cb,SCRATCH_ARRAY_PTR);emit_u8(cb,0x59);
        emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);emit_u8(cb,0x50);emit_u8(cb,0x5F);
        emit_destroy_pointer(x,c);
        emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);
        emit_store_rax_rbp(cb,SCRATCH_ARRAY_INDEX);
        emit_u8(cb,0xE9);size_t back=cb->len;emit_i32(cb,(int32_t)(loop-(back+4)));
        patch_jump(cb,done);patch_jump(cb,shrink_skip);
    }

    emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)object_size);
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    size_t nonzero=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x85);emit_i32(cb,0);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,1);
    patch_jump(cb,nonzero);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC6);emit_mmap_rsi(cb);
    emit_store_rax_rbp(cb,SCRATCH_ARRAY_NEWBASE);

    emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);emit_u8(cb,0x50);
    emit_load_rax_rbp(cb,SCRATCH_ARRAY_OLDLEN);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);
    emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
    size_t use_new=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x8E);emit_i32(cb,0);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC8);
    size_t count_ready=cb->len;patch_jump(cb,use_new);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)(object_size/8));
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1); /* rcx = qword count */
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0xBD);emit_i32(cb,-SCRATCH_ARRAY_NEWBASE); /* rdi=new base */
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0xB5);emit_i32(cb,-SCRATCH_ARRAY_PTR); /* rsi=old base */
    emit_u8(cb,0xFC);emit_u8(cb,0xF3);emit_u8(cb,0x48);emit_u8(cb,0xA5);
    (void)count_ready;

    emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWBASE);emit_store_rax_rbp(cb,v->off);
    emit_load_rax_rbp(cb,SCRATCH_ARRAY_NEWLEN);emit_store_rax_rbp(cb,v->len_off);
    emit_array_init_loop(x,c,v,SCRATCH_ARRAY_NEWBASE,SCRATCH_ARRAY_NEWLEN,SCRATCH_ARRAY_OLDLEN);
    emit_unmap_array(x,SCRATCH_ARRAY_PTR,SCRATCH_ARRAY_OLDLEN,c);
}

static void emit_destroy_pointer(EmitCtx*x,Class*c) {
    if(!c||!class_has_destructor(x->program,c))return;
    CodeBuf*cb=x->cb;size_t branches[128],count=0;Class*runtime[128];
    emit_store_rax_rbp(cb,SCRATCH_DTOR_PTR);
    for(Class*k=x->program->classes;k;k=k->next){
        if(k->is_interface)continue;
        if(!is_subclass(k,c))continue;
        if(count>=128){fprintf(stderr,"error: too many runtime classes for destructor dispatch\n");exit(1);}
        emit_load_rax_rbp(cb,SCRATCH_DTOR_PTR);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC7);
        emit_u8(cb,0x48);emit_u8(cb,0x81);emit_u8(cb,0x3F);emit_u32(cb,k->type_id);
        branches[count]=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x84);emit_i32(cb,0);
        runtime[count++]=k;
    }
    size_t done=cb->len;emit_u8(cb,0xE9);emit_i32(cb,0);
    for(size_t i=0;i<count;i++){
        patch_jump(cb,branches[i]);
        for(Class*k=runtime[i];k;k=k->base){
            if(k->destructor){
                emit_load_rax_rbp(cb,SCRATCH_DTOR_PTR);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC7);
                emit_call_fixup(x,k->destructor);
            }
        }
        size_t jump=cb->len;emit_u8(cb,0xE9);emit_i32(cb,0);patch_jump(cb,jump);
    }
    patch_jump(cb,done);
}

static void emit_unmap_array(EmitCtx*x,int32_t ptr_off,int32_t len_off,Class*c) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,len_off);
    emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(c));
    emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    size_t nonzero=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x85);emit_i32(cb,0);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0xC0);emit_u32(cb,1);
    patch_jump(cb,nonzero);
    emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC6);
    emit_load_rax_rbp(cb,ptr_off);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC7);
    emit_u8(cb,0xB8);emit_u32(cb,11);emit_u8(cb,0x0F);emit_u8(cb,0x05);
}

static void emit_unmap_object(EmitCtx*x,int32_t ptr_off,Class*c) {
    CodeBuf*cb=x->cb;
    emit_load_rax_rbp(cb,ptr_off);emit_u8(cb,0x48);emit_u8(cb,0x85);emit_u8(cb,0xC0);
    size_t null_object=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x84);emit_i32(cb,0);
    if(c->is_table){
        emit_load_rax_rbp(cb,ptr_off);
        emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0xB8);
        emit_u32(cb,(uint32_t)(class_size(c)+16));
        emit_u8(cb,0x48);emit_u8(cb,0xBE);emit_u64(cb,(uint64_t)MAX_TABLE_ROWS*class_size(c));
        emit_u8(cb,0xB8);emit_u32(cb,11);emit_u8(cb,0x0F);emit_u8(cb,0x05);
    }
    emit_load_rax_rbp(cb,ptr_off);emit_destroy_pointer(x,c);
    emit_load_rax_rbp(cb,ptr_off);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC7);
    emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x77);emit_u8(cb,0x08);
    emit_u8(cb,0xB8);emit_u32(cb,11);emit_u8(cb,0x0F);emit_u8(cb,0x05);
    patch_jump(cb,null_object);
}

static void emit_cleanup_locals(EmitCtx*x,bool preserve_rax) {
    CodeBuf*cb=x->cb;if(preserve_rax)emit_store_rax_rbp(cb,SCRATCH_RET);
    for(size_t si=x->st->count;si>0;si--){
        VSym*v=&x->st->items[si-1];
        if(!v->is_owned)continue;
        if(is_matrix_type(v->type)){
            emit_load_rax_rbp(cb,v->off);
            emit_u8(cb,0x48);emit_u8(cb,0x8B);emit_u8(cb,0x78);emit_u8(cb,16);
            emit_u8(cb,0x48);emit_u8(cb,0xBE);emit_u64(cb,(uint64_t)MAX_COLLECTION_ITEMS*8);
            emit_u8(cb,0xB8);emit_u32(cb,11);emit_u8(cb,0x0F);emit_u8(cb,0x05);
            emit_load_rax_rbp(cb,v->off);emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC7);
            emit_u8(cb,0x48);emit_u8(cb,0xBE);emit_u64(cb,24);
            emit_u8(cb,0xB8);emit_u32(cb,11);emit_u8(cb,0x0F);emit_u8(cb,0x05);
            continue;
        }
        Class*c=v->type.start?class_find(x->program,v->type):NULL;
        if(!c)continue;
        if(v->is_array){
            if(class_has_destructor(x->program,c)){
                emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x85);emit_i32(cb,-SCRATCH_ARRAY_INDEX);emit_u32(cb,0);
                size_t loop=cb->len;
                emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x50);emit_load_rax_rbp(cb,v->len_off);
                emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC1);emit_u8(cb,0x58);emit_u8(cb,0x48);emit_u8(cb,0x39);emit_u8(cb,0xC8);
                size_t done=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x8D);emit_i32(cb,0);
                emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x48);emit_u8(cb,0x69);emit_u8(cb,0xC0);emit_u32(cb,(uint32_t)class_size(c));
                emit_u8(cb,0x50);emit_load_rax_rbp(cb,v->off);emit_u8(cb,0x59);emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);
                emit_destroy_pointer(x,c);
                emit_load_rax_rbp(cb,SCRATCH_ARRAY_INDEX);emit_u8(cb,0x48);emit_u8(cb,0xFF);emit_u8(cb,0xC0);emit_store_rax_rbp(cb,SCRATCH_ARRAY_INDEX);
                emit_u8(cb,0xE9);size_t back=cb->len;emit_i32(cb,(int32_t)(loop-(back+4)));patch_jump(cb,done);
            }
            emit_unmap_array(x,v->off,v->len_off,c);
        }else if(v->is_object)emit_unmap_object(x,v->off,c);
    }
    if(preserve_rax)emit_load_rax_rbp(cb,SCRATCH_RET);
}

static void emit_store_target(EmitCtx*x,Expr*target) {
    CodeBuf*cb=x->cb;
    if(target->kind==EXPR_VAR){
        if(x->current_class){
            Field*sf=static_field_find(x->current_class,target->name);
            if(sf){emit_static_store(x,sf);return;}
        }
        VSym*v=sym_find(x->st,target->name);
        if(!v){fprintf(stderr,"line %zu: undefined variable\n",target->name.line);exit(1);}
        emit_store_rax_rbp(cb,v->off);return;
    }
    if(target->kind==EXPR_MEMBER){
        Field*f=field_find_for_expr(x,target->lhs,target->name);
        if(!f){fprintf(stderr,"line %zu: unknown field\n",target->name.line);exit(1);}
        check_field_access(x,f,target->name);
        if(f->is_static){
            if(!(target->lhs&&target->lhs->kind==EXPR_VAR&&class_find(x->program,target->lhs->name))){
                fprintf(stderr,"line %zu: static field '%.*s' cannot be assigned through an object\n",target->name.line,(int)target->name.len,target->name.start);exit(1);
            }
            emit_static_store(x,f);return;
        }
        if(f->struct_type){
            fprintf(stderr,"line %zu: whole-struct assignment is not supported; assign its fields individually\n",target->name.line);exit(1);
        }
        emit_u8(cb,0x50);emit_expr(x,target->lhs);emit_u8(cb,0x59);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x88);emit_i32(cb,(int32_t)f->offset);return;
    }
    if(target->kind==EXPR_INDEX){
        CollectionKind collection_kind_now=collection_kind(collection_receiver_type(x,target->lhs));
        if(collection_kind_now!=COLLECTION_NONE){
            emit_store_rax_rbp(cb,SCRATCH_COLL_VALUE);
            emit_collection_index_address(x,target->lhs,target->rhs,collection_kind_now);
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xC3);
            emit_load_rax_rbp(cb,SCRATCH_COLL_VALUE);
            emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x03);return;
        }
        emit_u8(cb,0x50);emit_index_address(x,target);emit_u8(cb,0x59);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x08);return;
    }
    fprintf(stderr,"line %zu: invalid assignment target\n",target->name.line);exit(1);
}

static void emit_compound_op(CodeBuf*cb,TokenKind op) {
    if(op==TOK_PLUS_EQ){emit_u8(cb,0x48);emit_u8(cb,0x01);emit_u8(cb,0xC8);}
    else if(op==TOK_MINUS_EQ){emit_u8(cb,0x48);emit_u8(cb,0x29);emit_u8(cb,0xC8);}
    else if(op==TOK_STAR_EQ){emit_u8(cb,0x48);emit_u8(cb,0x0F);emit_u8(cb,0xAF);emit_u8(cb,0xC1);}
    else if(op==TOK_SLASH_EQ||op==TOK_PERCENT_EQ){
        emit_division_by_zero_check(cb);
        emit_u8(cb,0x48);emit_u8(cb,0x99);emit_u8(cb,0x48);emit_u8(cb,0xF7);emit_u8(cb,0xF9);
        if(op==TOK_PERCENT_EQ){emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0xD0);}
    }else if(op==TOK_SHL_EQ){emit_u8(cb,0x48);emit_u8(cb,0xD3);emit_u8(cb,0xE0);}
    else if(op==TOK_SHR_EQ){emit_u8(cb,0x48);emit_u8(cb,0xD3);emit_u8(cb,0xF8);}
    else if(op==TOK_AND_EQ){emit_u8(cb,0x48);emit_u8(cb,0x21);emit_u8(cb,0xC8);}
    else if(op==TOK_OR_EQ){emit_u8(cb,0x48);emit_u8(cb,0x09);emit_u8(cb,0xC8);}
}

static bool is_super_constructor_stmt(Stmt*s) {
    return s&&s->kind==STMT_EXPR&&s->expr&&s->expr->kind==EXPR_CALL&&
           !s->expr->lhs&&s->expr->name.kind==TOK_SUPER;
}

static void emit_super_constructor(EmitCtx*x,ExprList*args) {
    if(!x->function->is_constructor||!x->current_class||!x->current_class->base){
        fprintf(stderr,"line %zu: super(...) is only valid in a subclass constructor\n",x->function->name.line);exit(1);
    }
    Class*base=x->current_class->base;
    Function*ctor=resolve_overload(x,base,base->name,args,false,false,true,NULL);
    if(!ctor){
        if(expr_list_count(args)==0&&!class_has_constructor(x->program,base)){
            emit_ctor_call(x,base,NULL);return;
        }
        fprintf(stderr,"line %zu: no matching parent constructor overload\n",x->function->name.line);exit(1);
    }
    if(!can_access(ctor->access,ctor->owner,x)){
        fprintf(stderr,"line %zu: parent constructor is not accessible here\n",ctor->name.line);exit(1);
    }
    Token this_token={.kind=TOK_THIS,.start="this",.len=4,.line=x->function->name.line};
    VSym*this_sym=sym_find(x->st,this_token);
    if(!this_sym){fprintf(stderr,"error: missing constructor receiver slot\n");exit(1);}
    emit_load_rax_rbp(x->cb,this_sym->off);
    emit_call_arguments(x,ctor,args,NULL,true,true);
    emit_call_fixup(x,ctor);
}

static void emit_stmt(EmitCtx*x,Stmt*s) {
        CodeBuf*c=x->cb;
        if(!s)return;
        switch(s->kind){
            case STMT_BLOCK:
                for(Stmt*q=s->body;q;q=q->next)emit_stmt(x,q);
                break;
            case STMT_VAR:{
                Token type=s->type;
                if(s->expr&&type.start&&expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: input() has an inferred type; use var value = input() or cast it explicitly\n",s->name.line);exit(1);
                }
                if(!type.start&&s->expr&&
                   (s->expr->kind==EXPR_NEW_OBJECT||s->expr->kind==EXPR_NEW_ARRAY))type=s->expr->name;
                if(!type.start&&s->expr&&s->expr->kind==EXPR_NEW_COLLECTION)type=s->expr->name;
                if(!type.start&&s->expr)type=expr_type(x,s->expr);
                if(!type.start&&!s->expr){
                    fprintf(stderr,"line %zu: variable requires a type or initializer\n",s->name.line);exit(1);
                }
                if(type.start&&type.kind!=TOK_INPUT_VALUE)
                    require_known_type(x,type,s->name,"variable",false);
                if(s->expr&&s->expr->kind==EXPR_NEW_ARRAY){
                    if(!class_find(x->program,type)||!same_token(type,s->expr->name)){
                        fprintf(stderr,"line %zu: type mismatch: array element type '%.*s' does not match variable type '%.*s'\n",
                                s->name.line,(int)s->expr->name.len,s->expr->name.start,
                                (int)type.len,type.start);exit(1);
                    }
                }else if(s->expr&&expr_is_array(x,s->expr)){
                    fprintf(stderr,"line %zu: array values cannot be copied into another variable\n",s->name.line);exit(1);
                }else if(s->expr&&type.start&&!is_matrix_type(type)){
                    require_value_type(x,s->expr,type,s->name,"variable initializer");
                }
                VSym*v=sym_add_typed(x->st,s->name,type,x->program);
                if(is_matrix_type(type)){
                    v->element_type=s->type_arg;
                    if(!v->element_type.start&&s->expr&&s->expr->kind==EXPR_NEW_COLLECTION)
                        v->element_type=s->expr->type_arg;
                    if(!v->element_type.start){
                        fprintf(stderr,"line %zu: matrix variables require an element type\n",s->name.line);exit(1);
                    }
                    if(s->expr&&s->expr->kind==EXPR_MATRIX_LITERAL){
                        s->expr->type_arg=v->element_type;
                        ExprList literal_arg={.expr=s->expr};
                        Expr matrix_init={.kind=EXPR_NEW_COLLECTION,.name=type,.type_arg=v->element_type,.args=&literal_arg};
                        emit_matrix_new(x,&matrix_init);
                    }else if(s->expr&&s->expr->kind==EXPR_NEW_COLLECTION&&is_matrix_type(s->expr->name)){
                        if(!same_token(s->expr->type_arg,v->element_type)){
                            fprintf(stderr,"line %zu: matrix initializer type does not match declaration\n",s->name.line);exit(1);
                        }
                        emit_matrix_new(x,s->expr);
                    }else if(s->expr&&matrix_expression(x,s->expr)){
                        Token source_element=matrix_element_type(x,s->expr);
                        if(source_element.start&&!same_token(source_element,v->element_type)){
                            fprintf(stderr,"line %zu: matrix initializer element type does not match declaration\n",s->name.line);exit(1);
                        }
                        v->is_owned=true;emit_expr(x,s->expr);
                    }else{
                        fprintf(stderr,"line %zu: matrix initializer must be a matrix literal or matrix constructor\n",s->name.line);exit(1);
                    }
                    v->is_owned=true;
                    emit_store_rax_rbp(c,v->off);
                    break;
                }
                if(s->expr&&s->expr->kind==EXPR_NEW_COLLECTION){
                    CollectionKind collection_kind_now=collection_kind(s->expr->name);
                    if(collection_kind_now==COLLECTION_LIST||
                       collection_kind_now==COLLECTION_TUPLE||
                       collection_kind_now==COLLECTION_LINKED_LIST||
                       collection_kind_now==COLLECTION_CIRCULAR_LINKED_LIST||
                       collection_kind_now==COLLECTION_STACK||
                       collection_kind_now==COLLECTION_QUEUE||
                       collection_kind_now==COLLECTION_CIRCULAR_QUEUE||
                       collection_kind_now==COLLECTION_VRING||
                       collection_kind_now==COLLECTION_RING){
                        if(s->expr->args)v->element_type=expr_type(x,s->expr->args->expr);
                    }
                    emit_collection_new(x,s->expr);
                    emit_store_rax_rbp(c,v->off);
                }else
                if(s->expr&&s->expr->kind==EXPR_NEW_ARRAY){
                    v->is_array=true;sym_add_len_slot(x->st,v);v->is_owned=true;emit_array_init(x,s->expr,v);
                }else{
                    if(s->expr&&s->expr->kind==EXPR_NEW_OBJECT)v->is_owned=true;
                    emit_expr(x,s->expr);emit_store_rax_rbp(c,v->off);
                }
                break;
            }
            case STMT_ASSIGN:{
                if(s->op!=TOK_EQ&&expr_type(x,s->target).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: input values must be converted with int(value) before numeric operations\n",s->name.line);exit(1);
                }
                if(s->op==TOK_INC||s->op==TOK_DEC){
                    if(!is_integer_type(expr_type(x,s->target).kind)){
                        fprintf(stderr,"line %zu: increment and decrement require an integer target\n",s->name.line);exit(1);
                    }
                    emit_expr(x,s->target);
                    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,(uint8_t)(s->op==TOK_INC?0xC0:0xC8));
                    emit_store_target(x,s->target);break;
                }
                if(s->op==TOK_EQ){
                    if(expr_is_array(x,s->target)||expr_is_array(x,s->expr)){
                        fprintf(stderr,"line %zu: array reassignment is not supported\n",s->name.line);exit(1);
                    }
                    Token target_type=expr_type(x,s->target);
                    if(is_matrix_type(target_type)){
                        Token target_element=matrix_element_type(x,s->target);
                        Token source_element=matrix_element_type(x,s->expr);
                        if(!matrix_expression(x,s->expr)||!target_element.start||
                           !source_element.start||!same_token(target_element,source_element)){
                            fprintf(stderr,"line %zu: matrix assignment requires matching element types\n",s->name.line);exit(1);
                        }
                    }else require_value_type(x,s->expr,target_type,s->name,"assignment");
                    emit_expr(x,s->expr);
                }else{
                    if(!is_integer_type(expr_type(x,s->target).kind)||
                       !is_integer_type(expr_type(x,s->expr).kind)){
                        fprintf(stderr,"line %zu: compound arithmetic requires integer operands\n",s->name.line);exit(1);
                    }
                    bool exact=false;
                    if(!argument_type_matches(x,expr_type(x,s->expr),expr_type(x,s->target),&exact,s->expr)){
                        fprintf(stderr,"line %zu: compound assignment operand type does not match target type\n",s->name.line);exit(1);
                    }
                    emit_expr(x,s->target);emit_u8(c,0x50);emit_expr(x,s->expr);
                    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC1);emit_u8(c,0x58);
                    emit_compound_op(c,s->op);
                }
                emit_store_target(x,s->target);break;
            }
            case STMT_RETURN:
                if(s->expr&&expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before returning it\n",s->name.line);exit(1);
                }
                if(s->expr){
                    if(x->function->ret_type.kind==TOK_VOID){
                        fprintf(stderr,"line %zu: void function cannot return a value\n",s->name.line);exit(1);
                    }
                    require_value_type(x,s->expr,x->function->ret_type,x->function->name,"return value");
                }
                if(s->expr)emit_expr(x,s->expr);else{emit_u8(c,0x31);emit_u8(c,0xC0);}
                emit_cleanup_locals(x,true);
                emit_epilogue(c);break;
            case STMT_PRINT:{
                emit_print_expr(x,s->expr);break;
            }
            case STMT_EXPR:
                if(s->expr&&s->expr->kind==EXPR_CALL&&!s->expr->lhs&&s->expr->name.kind==TOK_SUPER){
                    fprintf(stderr,"line %zu: super(...) must be the first statement of a subclass constructor\n",s->expr->name.line);exit(1);
                }
                emit_expr(x,s->expr);break;
            case STMT_IF:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it as a condition\n",x->function->name.line);exit(1);
                }
                require_condition_type(x,s->expr,x->function->name);
                emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                size_t je=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
                emit_stmt(x,s->body);
                if(s->else_body){size_t jmp=c->len;emit_u8(c,0xE9);emit_i32(c,0);patch_jump(c,je);emit_stmt(x,s->else_body);patch_jump(c,jmp);}
                else patch_jump(c,je);
                break;
            }
            case STMT_WHILE:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it as a condition\n",x->function->name.line);exit(1);
                }
                require_condition_type(x,s->expr,x->function->name);
                size_t start=c->len,oldb=x->loop->break_count,oldc=x->loop->continue_count;
                emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                size_t je=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
                emit_stmt(x,s->body);
                emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(start-(back+4)));
                patch_jump(c,je);
                for(size_t i=oldb;i<x->loop->break_count;i++)patch_jump(c,x->loop->breaks[i]);
                for(size_t i=oldc;i<x->loop->continue_count;i++)patch_jump(c,x->loop->continues[i]);
                break;
            }
            case STMT_DOWHILE:{
                size_t start=c->len;emit_stmt(x,s->body);
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it as a condition\n",x->function->name.line);exit(1);
                }
                require_condition_type(x,s->expr,x->function->name);
                emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,(int32_t)(start-(c->len)));
                break;
            }
            case STMT_FOR_RANGE:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE||expr_type(x,s->expr2).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it in a loop range\n",x->function->name.line);exit(1);
                }
                require_integer_expression(x,s->expr,s->name,"loop range");
                require_integer_expression(x,s->expr2,s->name,"loop range");
                size_t oldb=x->loop->break_count,oldc=x->loop->continue_count;
                VSym*v=sym_add_typed(x->st,s->name,builtin_type(TOK_INT_TYPE),x->program);emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-v->off);
                size_t start=c->len;
                emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x85);emit_i32(c,-v->off);emit_u8(c,0x50);
                emit_expr(x,s->expr2);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC1);emit_u8(c,0x58);
                emit_u8(c,0x48);emit_u8(c,0x39);emit_u8(c,0xC8);emit_u8(c,0x0F);emit_u8(c,0x9C);emit_u8(c,0xC0);
                emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);size_t je=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
                emit_stmt(x,s->body);emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0x85);emit_i32(c,-v->off);
                emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(start-(back+4)));patch_jump(c,je);
                for(size_t i=oldb;i<x->loop->break_count;i++)patch_jump(c,x->loop->breaks[i]);
                for(size_t i=oldc;i<x->loop->continue_count;i++)patch_jump(c,x->loop->continues[i]);
                break;
            }
            case STMT_FOR_C:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE||expr_type(x,s->expr2).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it as a condition\n",x->function->name.line);exit(1);
                }
                size_t oldb=x->loop->break_count,oldc=x->loop->continue_count;
                Token loop_type=s->type.start?s->type:builtin_type(TOK_INT_TYPE);
                if(!is_integer_value(x,loop_type)){
                    fprintf(stderr,"line %zu: for-loop variable must have an integer type\n",s->name.line);exit(1);
                }
                require_known_type(x,loop_type,s->name,"loop variable",false);
                if(s->expr)require_value_type(x,s->expr,loop_type,s->name,"loop initializer");
                emit_expr(x,s->expr);VSym*v=sym_add_typed(x->st,s->name,loop_type,x->program);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-v->off);
                size_t start=c->len;
                require_condition_type(x,s->expr2,s->name);
                emit_expr(x,s->expr2);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                size_t je=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);
                emit_stmt(x,s->body);
                if(s->a&&s->a->name.start){
                    VSym*u=sym_find(x->st,s->a->name);
                    if(s->a->op==TOK_INC){emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,0x85);emit_i32(c,-u->off);}
                }
                emit_u8(c,0xE9);size_t back=c->len;emit_i32(c,(int32_t)(start-(back+4)));patch_jump(c,je);
                for(size_t i=oldb;i<x->loop->break_count;i++)patch_jump(c,x->loop->breaks[i]);
                for(size_t i=oldc;i<x->loop->continue_count;i++)patch_jump(c,x->loop->continues[i]);
                break;
            }
            case STMT_BREAK:
                x->loop->breaks[x->loop->break_count++]=c->len;emit_u8(c,0xE9);emit_i32(c,0);break;
            case STMT_CONTINUE:
                x->loop->continues[x->loop->continue_count++]=c->len;emit_u8(c,0xE9);emit_i32(c,0);break;
            case STMT_SWITCH:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it in a switch\n",x->function->name.line);exit(1);
                }
                Token switch_type=expr_type(x,s->expr);
                if(switch_type.start&&switch_type.kind!=TOK_BOOL&&!is_integer_value(x,switch_type)&&
                   switch_type.kind!=TOK_STRING&&!class_find(x->program,switch_type)){
                    fprintf(stderr,"line %zu: switch value must be an integer, boolean, string, enum, or class\n",
                            x->function->name.line);exit(1);
                }
                size_t oldb=x->loop->break_count;
                emit_expr(x,s->expr);emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC0); /* r8 = switch value */
                size_t matches[128]={0};size_t nm=0;
                for(Stmt*q=s->a;q;q=q->next){
                    if(expr_type(x,q->expr).kind==TOK_INPUT_VALUE){
                        fprintf(stderr,"line %zu: convert dynamic input before using it in a switch\n",x->function->name.line);exit(1);
                    }
                    if(!equality_types_match(x,switch_type,expr_type(x,q->expr))&&
                       !integer_operands_match(x,switch_type,s->expr,expr_type(x,q->expr),q->expr))
                        invalid_operator_types(x,q->expr,switch_type,expr_type(x,q->expr));
                    emit_expr(x,q->expr);
                    emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC1); /* rcx=case */
                    emit_u8(c,0x4C);emit_u8(c,0x89);emit_u8(c,0xC0); /* rax=r8 */
                    emit_u8(c,0x48);emit_u8(c,0x39);emit_u8(c,0xC8);
                    matches[nm]=c->len;emit_u8(c,0x0F);emit_u8(c,0x84);emit_i32(c,0);nm++;
                }
                size_t end_or_default=c->len;emit_u8(c,0xE9);emit_i32(c,0);
                size_t ci=0;
                for(Stmt*q=s->a;q;q=q->next){patch_jump(c,matches[ci++]);for(Stmt*b=q->body;b;b=b->next)emit_stmt(x,b);}
                if(s->b){patch_jump(c,end_or_default);for(Stmt*b=s->b->body;b;b=b->next)emit_stmt(x,b);}
                if(!s->b)patch_jump(c,end_or_default);
                for(size_t i=oldb;i<x->loop->break_count;i++)patch_jump(c,x->loop->breaks[i]);
                break;
            }
            case STMT_TRY:case STMT_THROW:case STMT_IMPORT:case STMT_STUB:break;
        }
    }
typedef struct { Function *function; size_t addr; } FuncAddr;

void compile_program(CodeBuf*c,Program*program,Arena*arena) {
        FuncAddr addrs[128]={0};size_t ac=0;
        StringPool sp={0};CallFixPool calls={0};LoopCtx loop={0};
        StaticPool statics={0};

        SymTable setup_syms={0};
        EmitCtx setup={.cb=c,.st=&setup_syms,.sp=&sp,.calls=&calls,.statics=&statics,.loop=&loop,
                       .arena=arena,.program=program,.function=NULL,.current_class=NULL};
        for(Class*cl=program->classes;cl;cl=cl->next){
            setup.current_class=cl;
            for(Field*f=cl->fields;f;f=f->next){
                if(f->type.start)require_known_type(&setup,f->type,f->name,"field",false);
                if(f->init&&!f->is_static){
                    fprintf(stderr,"line %zu: instance field initializers are not supported; initialize the field in a constructor\n",
                            f->name.line);exit(1);
                }
                if(f->is_static&&f->init&&f->type.start)
                    require_value_type(&setup,f->init,f->type,f->name,"static field initializer");
            }
        }
        setup.current_class=NULL;
        for(Function*f=program->functions;f;f=f->next){
            SymTable signature_syms={0};
            if(f->owner&&!f->is_static){
                Token this_name={.kind=TOK_IDENT,.start="this",.len=4,.line=f->name.line};
                VSym*this_sym=sym_add(&signature_syms,this_name);this_sym->type=f->owner->name;
            }
            for(Param*p=f->params;p;p=p->next){
                VSym*v=sym_add_typed(&signature_syms,p->name,p->type,program);
                v->element_type=p->type_arg;
            }
            EmitCtx signature={.cb=c,.st=&signature_syms,.sp=&sp,.calls=&calls,.statics=&statics,
                               .loop=&loop,.arena=arena,.program=program,.function=f,
                               .current_class=f->owner};
            require_known_type(&signature,f->ret_type,f->name,"return",true);
            for(Param*p=f->params;p;p=p->next){
                if(p->type.start)require_known_type(&signature,p->type,p->name,"parameter",false);
                if(p->type_arg.start)require_known_type(&signature,p->type_arg,p->name,"parameter element",false);
                if(p->has_default)
                    require_value_type(&signature,p->def,param_type(&signature,p),p->name,"default argument");
            }
        }
        size_t static_slot_count=0;
        for(Class*cl=program->classes;cl;cl=cl->next){
            setup.current_class=cl;
            for(Field*f=cl->fields;f;f=f->next){
                if(!f->is_static)continue;
                if(f->static_slot+1>static_slot_count)static_slot_count=f->static_slot+1;
                if(f->init){
                    emit_expr(&setup,f->init);
                    emit_static_store(&setup,f);
                }
            }
        }
        setup.current_class=NULL;

        size_t start_call=c->len;
        emit_u8(c,0xE8);emit_i32(c,0);
        emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC7);
        emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,60);
        emit_u8(c,0x0F);emit_u8(c,0x05);

        for(Function*f=program->functions;f;f=f->next){
            if(f->is_abstract)continue;
            if(ac>=128){fprintf(stderr,"error: too many functions\n");exit(1);}
            addrs[ac].function=f;addrs[ac].addr=c->len;ac++;
            SymTable st={0};
            if(f->owner&&!f->is_static){
                Token this_name={.kind=TOK_IDENT,.start="this",.len=4,.line=f->name.line};
                VSym*this_sym=sym_add(&st,this_name);this_sym->type=f->owner->name;
            }
            for(Param*p=f->params;p;p=p->next){
                VSym*v=sym_add_typed(&st,p->name,p->type,program);
                v->element_type=p->type_arg;
            }
            EmitCtx x={.cb=c,.st=&st,.sp=&sp,.calls=&calls,.statics=&statics,.loop=&loop,.arena=arena,.program=program,.function=f,.current_class=f->owner};
            emit_u8(c,0x55);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xE5);
            emit_u8(c,0x48);emit_u8(c,0x81);emit_u8(c,0xEC);emit_u32(c,8192);
            size_t pi=f->owner&&!f->is_static?1:0;
            if(f->owner&&!f->is_static){VSym*ts=sym_find(&st,(Token){.start="this",.len=4});emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xBD);emit_i32(c,-ts->off);}
            for(Param*p=f->params;p;p=p->next,pi++){
                VSym*v=sym_find(&st,p->name);
                if(pi==0){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xBD);emit_i32(c,-v->off);}
                else if(pi==1){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xB5);emit_i32(c,-v->off);}
                else if(pi==2){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x95);emit_i32(c,-v->off);}
                else if(pi==3){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x8D);emit_i32(c,-v->off);}
                else if(pi==4){emit_u8(c,0x4C);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-v->off);}
                else if(pi==5){emit_u8(c,0x4C);emit_u8(c,0x89);emit_u8(c,0x8D);emit_i32(c,-v->off);}
            }
            Stmt*first=f->body&&f->body->kind==STMT_BLOCK?f->body->body:NULL;
            bool explicit_super=is_super_constructor_stmt(first);
            if(f->is_constructor){
                if(explicit_super)emit_super_constructor(&x,first->expr->args);
                else if(f->owner&&f->owner->base)emit_super_constructor(&x,NULL);
            }else if(explicit_super){
                fprintf(stderr,"line %zu: super(...) is only valid in a constructor\n",first->expr->name.line);exit(1);
            }
            if(f->body&&f->body->kind==STMT_BLOCK){
                for(Stmt*q=explicit_super?first->next:first;q;q=q->next)emit_stmt(&x,q);
            }else emit_stmt(&x,f->body);
            emit_cleanup_locals(&x,false);
            emit_u8(c,0x31);emit_u8(c,0xC0);emit_epilogue(c);
        }
        for(size_t i=0;i<calls.count;i++){
            size_t target=SIZE_MAX;
            for(size_t j=0;j<ac;j++){
                Function*f=addrs[j].function;
                if(f==calls.items[i].target){target=addrs[j].addr;break;}
            }
            if(target==SIZE_MAX){fprintf(stderr,"error: unresolved function or class method\n");exit(1);}
            int32_t rel=(int32_t)(target-(calls.items[i].patch_pos+4));
            memcpy(c->buf+calls.items[i].patch_pos,&rel,4);
        }
        size_t main_addr=SIZE_MAX;
        for(size_t i=0;i<ac;i++){
            Function*f=addrs[i].function;
            if(!f->owner&&f->module==program->root_module&&
               f->name.len==4&&memcmp(f->name.start,"main",4)==0)main_addr=addrs[i].addr;
        }
        if(main_addr==SIZE_MAX){fprintf(stderr,"error: missing int main() function\n");exit(1);}
        int32_t rel=(int32_t)(main_addr-(start_call+5));memcpy(c->buf+start_call+1,&rel,4);
        for(size_t i=0;i<sp.count;i++){
            size_t off=c->len;int32_t disp=(int32_t)(off-(sp.items[i].patch_pos+4));
            memcpy(c->buf+sp.items[i].patch_pos,&disp,4);
            for(size_t j=0;j<sp.items[i].len;j++)emit_u8(c,(uint8_t)sp.items[i].data[j]);
            emit_u8(c,0);
        }
        size_t static_base=c->len;
        for(size_t i=0;i<statics.count;i++){
            StaticFix*f=&statics.items[i];
            int32_t disp=(int32_t)(static_base+f->slot*8-(f->patch_pos+7));
            memcpy(c->buf+f->patch_pos+3,&disp,4);
        }
        for(size_t i=0;i<static_slot_count;i++){
            emit_u64(c,0);
        }
    }

static void put_u16(uint8_t*p,uint16_t v){memcpy(p,&v,2);}
static void put_u32(uint8_t*p,uint32_t v){memcpy(p,&v,4);}
static void put_u64(uint8_t*p,uint64_t v){memcpy(p,&v,8);}
void write_elf64(const char*path,const CodeBuf*c){
        uint8_t h[120]={0};uint64_t total=120+c->len;
        h[0]=0x7f;h[1]='E';h[2]='L';h[3]='F';h[4]=2;h[5]=1;h[6]=1;
        put_u16(h+16,2);put_u16(h+18,0x3e);put_u32(h+20,1);put_u64(h+24,0x400078);put_u64(h+32,64);
        put_u16(h+52,64);put_u16(h+54,56);put_u16(h+56,1);
        put_u32(h+64,1);put_u32(h+68,7);put_u64(h+72,0);put_u64(h+80,0x400000);put_u64(h+88,0x400000);
        put_u64(h+96,total);put_u64(h+104,total);put_u64(h+112,0x1000);
        FILE*f=fopen(path,"wb");if(!f){perror(path);exit(1);}
        if(fwrite(h,1,sizeof(h),f)!=sizeof(h)||fwrite(c->buf,1,c->len,f)!=c->len){fprintf(stderr,"error: write failed\n");fclose(f);exit(1);}
        fclose(f);chmod(path,0755);
    }

