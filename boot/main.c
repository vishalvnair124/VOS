#define _DEFAULT_SOURCE
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>

/* ---------------- 1. mmap-backed bump arena ---------------- */
typedef struct { uint8_t *base; size_t used, cap; } Arena;

static void arena_init(Arena *a, size_t cap) {
    void *mem = mmap(NULL, cap, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) { perror("mmap failed"); exit(1); }
    a->base = (uint8_t *)mem; a->used = 0; a->cap = cap;
}

static void *arena_alloc(Arena *a, size_t size) {
    size = (size + 7) & ~(size_t)7;
    if (a->used + size > a->cap) { fprintf(stderr, "error: arena out of memory\n"); exit(1); }
    void *p = a->base + a->used; a->used += size; return p;
}

static char *read_file(Arena *a, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); exit(1); }
    char *buf = (char *)arena_alloc(a, (size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    buf[got] = '\0'; fclose(f); return buf;
}

/* ---------------- 2. Lexer & Tokens ---------------- */
typedef enum {
    TOK_EOF, TOK_IDENT, TOK_INT, TOK_FLOAT, TOK_STR, TOK_TRUE, TOK_FALSE, TOK_NULL,
    TOK_VAR, TOK_CONST,
    TOK_VOID, TOK_INT_TYPE, TOK_DOUBLE, TOK_STRING, TOK_BOOL, TOK_U8, TOK_U16,
    TOK_U32, TOK_U64, TOK_USIZE,
    TOK_RETURN, TOK_PRINT, TOK_INPUT,
    TOK_IF, TOK_ELSE, TOK_SWITCH, TOK_CASE, TOK_DEFAULT, TOK_WHILE, TOK_DO, TOK_FOR,
    TOK_IN, TOK_BREAK, TOK_CONTINUE,
    TOK_CLASS, TOK_STRUCT, TOK_PUBLIC, TOK_PRIVATE, TOK_PROTECTED, TOK_OVERRIDE, TOK_THIS,
    TOK_TRY, TOK_CATCH, TOK_FINALLY, TOK_THROW, TOK_THROWS,
    TOK_IMPORT, TOK_FROM, TOK_AS, TOK_EXTENDS, TOK_SUPER, TOK_NEW, TOK_FFI,
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACE, TOK_RBRACE, TOK_LBRACK, TOK_RBRACK,
    TOK_SEMI, TOK_COMMA, TOK_COLON, TOK_DOT, TOK_DOTDOT, TOK_BAR, TOK_AT,
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_PERCENT, TOK_CARET,
    TOK_EQ, TOK_PLUS_EQ, TOK_MINUS_EQ, TOK_STAR_EQ, TOK_SLASH_EQ, TOK_PERCENT_EQ,
    TOK_AND_EQ, TOK_OR_EQ, TOK_SHL_EQ, TOK_SHR_EQ,
    TOK_EQEQ, TOK_NE, TOK_LT, TOK_LE, TOK_GT, TOK_GE,
    TOK_AND_AND, TOK_OR_OR, TOK_BANG, TOK_TILDE, TOK_AND, TOK_OR, TOK_XOR,
    TOK_SHL, TOK_SHR, TOK_INC, TOK_DEC, TOK_INPUT_VALUE
} TokenKind;

typedef struct { TokenKind kind; const char *start; size_t len, line; uint64_t val; double fval; } Token;
typedef struct { Arena *arena; const char *src; size_t pos, line; Token cur; } Lexer;

static bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool alnum(char c) { return alpha(c) || digit(c); }
static bool tok_eq(Token t, const char *s) { size_t n = strlen(s); return t.len == n && memcmp(t.start, s, n) == 0; }

static void lex_next(Lexer *l);
static void lex_next(Lexer *l) {
    for (;;) {
        char c = l->src[l->pos];
        if (c == ' ' || c == '\t' || c == '\r') { l->pos++; continue; }
        if (c == '\n') { l->pos++; l->line++; continue; }
        if (c == '/' && l->src[l->pos + 1] == '/') {
            while (l->src[l->pos] && l->src[l->pos] != '\n') l->pos++;
            continue;
        }
        if (c == '/' && l->src[l->pos + 1] == '*') {
            l->pos += 2;
            while (l->src[l->pos] && !(l->src[l->pos] == '*' && l->src[l->pos + 1] == '/')) {
                if (l->src[l->pos] == '\n') l->line++;
                l->pos++;
            }
            if (!l->src[l->pos]) { fprintf(stderr, "line %zu: unterminated comment\n", l->line); exit(1); }
            l->pos += 2; continue;
        }
        break;
    }

    Token t = {0}; t.start = l->src + l->pos; t.line = l->line;
    char c = l->src[l->pos];
    if (!c) { t.kind = TOK_EOF; l->cur = t; return; }

    if (c == '"') {
        l->pos++;
        char *buf = (char *)arena_alloc(l->arena, 4096);
        size_t n = 0;
        while (l->src[l->pos] && l->src[l->pos] != '"') {
            char ch = l->src[l->pos++];
            if (ch == '\\' && l->src[l->pos]) {
                char esc = l->src[l->pos++];
                ch = esc == 'n' ? '\n' : esc == 't' ? '\t' : esc == '\\' ? '\\' : esc == '"' ? '"' : esc;
            }
            if (n < 4095) buf[n++] = ch;
        }
        if (l->src[l->pos] != '"') { fprintf(stderr, "line %zu: unterminated string\n", l->line); exit(1); }
        l->pos++; buf[n] = '\0';
        t.kind = TOK_STR; t.start = buf; t.len = n; l->cur = t; return;
    }

    if (alpha(c)) {
        while (alnum(l->src[l->pos])) l->pos++;
        t.len = (size_t)((l->src + l->pos) - t.start);
        #define KW(s,k) else if (tok_eq(t,s)) t.kind=k
        if (0) {}
        KW("var",TOK_VAR); KW("const",TOK_CONST);
        KW("void",TOK_VOID); KW("int",TOK_INT_TYPE); KW("double",TOK_DOUBLE); KW("string",TOK_STRING);
        KW("bool",TOK_BOOL); KW("u8",TOK_U8); KW("u16",TOK_U16); KW("u32",TOK_U32); KW("u64",TOK_U64); KW("usize",TOK_USIZE);
        KW("return",TOK_RETURN); KW("print",TOK_PRINT); KW("input",TOK_INPUT);
        KW("if",TOK_IF); KW("else",TOK_ELSE); KW("switch",TOK_SWITCH); KW("case",TOK_CASE); KW("default",TOK_DEFAULT);
        KW("while",TOK_WHILE); KW("do",TOK_DO); KW("for",TOK_FOR); KW("in",TOK_IN); KW("break",TOK_BREAK); KW("continue",TOK_CONTINUE);
        KW("class",TOK_CLASS); KW("struct",TOK_STRUCT); KW("public",TOK_PUBLIC); KW("private",TOK_PRIVATE); KW("this",TOK_THIS);
        KW("protected",TOK_PROTECTED); KW("override",TOK_OVERRIDE);
        KW("try",TOK_TRY); KW("catch",TOK_CATCH); KW("finally",TOK_FINALLY); KW("throw",TOK_THROW); KW("throws",TOK_THROWS);
        KW("import",TOK_IMPORT); KW("from",TOK_FROM); KW("as",TOK_AS); KW("extends",TOK_EXTENDS); KW("super",TOK_SUPER); KW("new",TOK_NEW);
        KW("true",TOK_TRUE); KW("false",TOK_FALSE); KW("null",TOK_NULL); KW("xor",TOK_XOR);
        else t.kind = TOK_IDENT;
        #undef KW
        l->cur = t; return;
    }

    if (digit(c)) {
        uint64_t v = 0;
        if (c == '0' && (l->src[l->pos + 1] == 'x' || l->src[l->pos + 1] == 'X')) {
            l->pos += 2;
            while (1) {
                char d=l->src[l->pos]; uint64_t x;
                if (d >= '0' && d <= '9') x=d-'0';
                else if (d >= 'a' && d <= 'f') x=d-'a'+10;
                else if (d >= 'A' && d <= 'F') x=d-'A'+10;
                else break;
                v=v*16+x; l->pos++;
            }
        } else if (c == '0' && (l->src[l->pos + 1] == 'b' || l->src[l->pos + 1] == 'B')) {
            l->pos += 2;
            while (l->src[l->pos]=='0'||l->src[l->pos]=='1') { v=v*2+(uint64_t)(l->src[l->pos++]-'0'); }
        } else {
            while (digit(l->src[l->pos])) v=v*10+(uint64_t)(l->src[l->pos++]-'0');
        }
        t.len=(size_t)((l->src+l->pos)-t.start);
        if (l->src[l->pos]=='.' && l->src[l->pos+1]!='.') {
            l->pos++;
            double frac=0.1, fv=(double)v;
            while(digit(l->src[l->pos])) { fv += (l->src[l->pos]-'0')*frac; frac*=0.1; l->pos++; }
            t.kind=TOK_FLOAT; t.fval=fv;
        } else t.kind=TOK_INT;
        t.val=v; l->cur=t; return;
    }

    l->pos++; t.len=1;
    switch(c) {
        case '(' : t.kind=TOK_LPAREN; break; case ')': t.kind=TOK_RPAREN; break;
        case '{': t.kind=TOK_LBRACE; break; case '}': t.kind=TOK_RBRACE; break;
        case '[': t.kind=TOK_LBRACK; break; case ']': t.kind=TOK_RBRACK; break;
        case ';': t.kind=TOK_SEMI; break; case ',': t.kind=TOK_COMMA; break;
        case ':': t.kind=TOK_COLON; break; case '@': t.kind=TOK_AT; break;
        case '|':
            if(l->src[l->pos]=='|'){l->pos++;t.kind=TOK_OR_OR;t.len=2;}
            else if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_OR_EQ;t.len=2;}
            else t.kind=TOK_BAR;
            break;
        case '~': t.kind=TOK_TILDE; break;
        case '+':
            if(l->src[l->pos]=='+' ){l->pos++;t.kind=TOK_INC;t.len=2;}
            else if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_PLUS_EQ;t.len=2;}
            else t.kind=TOK_PLUS;
            break;
        case '-':
            if(l->src[l->pos]=='-' ){l->pos++;t.kind=TOK_DEC;t.len=2;}
            else if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_MINUS_EQ;t.len=2;}
            else t.kind=TOK_MINUS;
            break;
        case '*':
            if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_STAR_EQ;t.len=2;} else t.kind=TOK_STAR; break;
        case '/':
            if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_SLASH_EQ;t.len=2;} else t.kind=TOK_SLASH; break;
        case '%':
            if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_PERCENT_EQ;t.len=2;} else t.kind=TOK_PERCENT; break;
        case '^': t.kind=TOK_CARET; break;
        case '!':
            if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_NE;t.len=2;} else t.kind=TOK_BANG; break;
        case '=':
            if(l->src[l->pos]=='=' ){l->pos++;t.kind=TOK_EQEQ;t.len=2;} else t.kind=TOK_EQ; break;
        case '&':
            if(l->src[l->pos]=='&'){l->pos++;t.kind=TOK_AND_AND;t.len=2;}
            else if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_AND_EQ;t.len=2;}
            else t.kind=TOK_AND;
            break;
        case '.':
            if(l->src[l->pos]=='.'){l->pos++;t.kind=TOK_DOTDOT;t.len=2;} else t.kind=TOK_DOT; break;
        case '<':
            if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_LE;t.len=2;}
            else if(l->src[l->pos]=='<'){
                l->pos++;
                if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_SHL_EQ;t.len=3;} else t.kind=TOK_SHL;t.len=2;
            } else t.kind=TOK_LT; break;
        case '>':
            if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_GE;t.len=2;}
            else if(l->src[l->pos]=='>'){
                l->pos++;
                if(l->src[l->pos]=='='){l->pos++;t.kind=TOK_SHR_EQ;t.len=3;} else t.kind=TOK_SHR;t.len=2;
            } else t.kind=TOK_GT; break;
        default: fprintf(stderr,"line %zu: unexpected '%c'\n",l->line,c); exit(1);
    }
    l->cur=t;
}

/* ---------------- 3. Parser & AST ---------------- */
typedef enum {
    EXPR_INT, EXPR_FLOAT, EXPR_STR, EXPR_BOOL, EXPR_NULL, EXPR_VAR, EXPR_UNARY,
    EXPR_BIN, EXPR_ABS, EXPR_CALL, EXPR_INPUT, EXPR_CAST, EXPR_MEMBER, EXPR_INDEX,
    EXPR_NEW_OBJECT, EXPR_NEW_ARRAY
} ExprKind;
typedef struct Expr Expr;
typedef struct ExprList { Expr *expr; struct ExprList *next; } ExprList;
struct Expr {
    ExprKind kind; Token name; uint64_t val; double fval; TokenKind op;
    struct Expr *lhs,*rhs,*arg1,*arg2;
    ExprList *args;
};

typedef enum {
    STMT_VAR, STMT_ASSIGN, STMT_RETURN, STMT_PRINT, STMT_EXPR, STMT_BLOCK,
    STMT_IF, STMT_SWITCH, STMT_WHILE, STMT_DOWHILE, STMT_FOR_C, STMT_FOR_RANGE,
    STMT_BREAK, STMT_CONTINUE, STMT_TRY, STMT_THROW, STMT_IMPORT, STMT_STUB
} StmtKind;

typedef struct Stmt {
    StmtKind kind; Token name, str_lit, type; TokenKind op; Expr *expr,*expr2,*expr3,*target;
    struct Stmt *a,*b,*next,*body,*else_body;
    struct Stmt *case_body,*default_body,*cases_next;
} Stmt;

typedef struct Param { Token name, type; bool has_default; Expr *def; struct Param *next; } Param;
typedef struct Class Class;
typedef struct Struct Struct;
typedef enum { ACCESS_PRIVATE, ACCESS_PROTECTED, ACCESS_PUBLIC } Access;
typedef struct Function {
    Token name; Token ret_type; Param *params; Stmt *body; Class *owner;
    Access access; bool is_constructor, is_destructor, is_override; struct Function *next;
} Function;
typedef struct SwitchCase { Expr *value; Stmt *body; struct SwitchCase *next; } SwitchCase;
typedef struct Field { Token name, type; size_t offset, size; Access access; Class *owner; Struct *struct_owner, *struct_type; struct Field *next; } Field;
struct Struct {
    Token name; Class *owner; Field *fields, *fields_tail; size_t size; unsigned layout_state; struct Struct *next;
};
struct Class {
    Token name, base_name; Class *base; Field *fields, *fields_tail;
    Struct *nested_structs; Function *constructor, *destructor;
    size_t field_count, size; uint32_t type_id; unsigned layout_state; struct Class *next;
};
typedef struct { Function *functions; Class *classes; Struct *structs; } Program;

static Token expect(Lexer*l,TokenKind k,const char*m) {
    if(l->cur.kind!=k){fprintf(stderr,"line %zu: expected %s, got token\n",l->cur.line,m);exit(1);}
    Token t=l->cur;lex_next(l);return t;
}
static bool type_start(TokenKind k) {
    return k==TOK_VOID||k==TOK_INT_TYPE||k==TOK_DOUBLE||k==TOK_STRING||k==TOK_BOOL||
           k==TOK_U8||k==TOK_U16||k==TOK_U32||k==TOK_U64||k==TOK_USIZE||k==TOK_IDENT||
           k==TOK_STAR||k==TOK_AT;
}

static Expr *parse_expr(Arena*,Lexer*);
static Stmt *parse_block(Arena*,Lexer*);
static Expr *parse_unary(Arena*,Lexer*);

static Expr *new_expr(Arena*a,ExprKind k) { Expr*e=(Expr*)arena_alloc(a,sizeof(Expr)); memset(e,0,sizeof(*e));e->kind=k;return e; }

static void parse_call_args(Arena*a,Lexer*l,Expr*e) {
    expect(l,TOK_LPAREN,"'('");
    if(l->cur.kind!=TOK_RPAREN){
        ExprList*tail=NULL;
        for(;;){
            ExprList*arg=(ExprList*)arena_alloc(a,sizeof(ExprList));memset(arg,0,sizeof(*arg));
            arg->expr=parse_expr(a,l);
            if(!e->args)e->args=arg;else tail->next=arg;tail=arg;
            if(!e->arg1)e->arg1=arg->expr;else if(!e->arg2)e->arg2=arg->expr;
            if(l->cur.kind!=TOK_COMMA)break;
            lex_next(l);
        }
    }
    expect(l,TOK_RPAREN,"')'");
}

static Expr *parse_primary(Arena*a,Lexer*l) {
    Token t=l->cur;
    if(t.kind==TOK_INT){lex_next(l);Expr*e=new_expr(a,EXPR_INT);e->val=t.val;return e;}
    if(t.kind==TOK_FLOAT){lex_next(l);Expr*e=new_expr(a,EXPR_FLOAT);e->fval=t.fval;return e;}
    if(t.kind==TOK_STR){lex_next(l);Expr*e=new_expr(a,EXPR_STR);e->name=t;return e;}
    if(t.kind==TOK_TRUE||t.kind==TOK_FALSE){lex_next(l);Expr*e=new_expr(a,EXPR_BOOL);e->val=t.kind==TOK_TRUE;return e;}
    if(t.kind==TOK_NULL){lex_next(l);return new_expr(a,EXPR_NULL);}
    if(t.kind==TOK_LPAREN){lex_next(l);Expr*e=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");return e;}
    if(t.kind==TOK_BAR){
        lex_next(l);Expr*v=parse_unary(a,l);expect(l,TOK_BAR,"'|' absolute-value terminator");
        Expr*e=new_expr(a,EXPR_ABS);e->lhs=v;return e;
    }
    if(t.kind==TOK_INPUT){
        lex_next(l);expect(l,TOK_LPAREN,"'('");
        Expr*e=new_expr(a,EXPR_INPUT);
        if(l->cur.kind==TOK_STR){e->lhs=new_expr(a,EXPR_STR);e->lhs->name=l->cur;lex_next(l);}
        expect(l,TOK_RPAREN,"')'");return e;
    }
    if(t.kind==TOK_INT_TYPE||t.kind==TOK_DOUBLE||t.kind==TOK_STRING||t.kind==TOK_BOOL||
       t.kind==TOK_U8||t.kind==TOK_U16||t.kind==TOK_U32||t.kind==TOK_U64||t.kind==TOK_USIZE){
        lex_next(l);Expr*e=new_expr(a,EXPR_CAST);e->name=t;
        expect(l,TOK_LPAREN,"'('");e->lhs=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");
        return e;
    }
    if(t.kind==TOK_IDENT||t.kind==TOK_THIS||t.kind==TOK_SUPER){
        lex_next(l);
        Expr*e=new_expr(a,EXPR_VAR);e->name=t;return e;
    }
    if(t.kind==TOK_NEW){
        lex_next(l);Token type=expect(l,TOK_IDENT,"class name");
        if(l->cur.kind==TOK_LBRACK){
            lex_next(l);Expr*e=new_expr(a,EXPR_NEW_ARRAY);e->name=type;e->lhs=parse_expr(a,l);
            expect(l,TOK_RBRACK,"']'");expect(l,TOK_LPAREN,"'('");expect(l,TOK_RPAREN,"')'");return e;
        }
        Expr*e=new_expr(a,EXPR_NEW_OBJECT);e->name=type;
        parse_call_args(a,l,e);return e;
    }
    fprintf(stderr,"line %zu: expected expression\n",t.line);exit(1);
}

static Expr *parse_postfix(Arena*a,Lexer*l) {
    Expr*e=parse_primary(a,l);
    for(;;){
        if(l->cur.kind==TOK_DOT){
            lex_next(l);Token member=expect(l,TOK_IDENT,"member name");
            if(l->cur.kind==TOK_LPAREN){
                Expr*call=new_expr(a,EXPR_CALL);call->name=member;call->lhs=e;
                parse_call_args(a,l,call);e=call;
            }else{
                Expr*field=new_expr(a,EXPR_MEMBER);field->name=member;field->lhs=e;e=field;
            }
        }else if(l->cur.kind==TOK_LBRACK){
            lex_next(l);Expr*index=new_expr(a,EXPR_INDEX);index->lhs=e;index->rhs=parse_expr(a,l);
            expect(l,TOK_RBRACK,"']'");e=index;
        }else if(l->cur.kind==TOK_LPAREN&&e->kind==EXPR_VAR){
            Expr*call=new_expr(a,EXPR_CALL);call->name=e->name;parse_call_args(a,l,call);e=call;
        }else if(l->cur.kind==TOK_INC||l->cur.kind==TOK_DEC){
            TokenKind op=l->cur.kind;lex_next(l);Expr*x=new_expr(a,EXPR_UNARY);x->op=op;x->lhs=e;e=x;
        }else break;
    }
    return e;
}
static Expr *parse_unary(Arena*a,Lexer*l) {
    if(l->cur.kind==TOK_MINUS||l->cur.kind==TOK_BANG||l->cur.kind==TOK_TILDE||
       l->cur.kind==TOK_AND||l->cur.kind==TOK_STAR){
        TokenKind op=l->cur.kind;lex_next(l);Expr*e=new_expr(a,EXPR_UNARY);e->op=op;e->lhs=parse_unary(a,l);return e;
    }
    return parse_postfix(a,l);
}
static Expr *parse_power(Arena*a,Lexer*l) {
    Expr*lhs=parse_unary(a,l);
    if(l->cur.kind==TOK_CARET){lex_next(l);Expr*r=parse_power(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=TOK_CARET;e->lhs=lhs;e->rhs=r;return e;}
    return lhs;
}
static Expr *parse_mul(Arena*a,Lexer*l) {
    Expr*lhs=parse_power(a,l);
    while(l->cur.kind==TOK_STAR||l->cur.kind==TOK_SLASH||l->cur.kind==TOK_PERCENT){
        TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_power(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;
    } return lhs;
}
static Expr *parse_add(Arena*a,Lexer*l) {
    Expr*lhs=parse_mul(a,l);
    while(l->cur.kind==TOK_PLUS||l->cur.kind==TOK_MINUS){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_mul(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_shift(Arena*a,Lexer*l) {
    Expr*lhs=parse_add(a,l);
    while(l->cur.kind==TOK_SHL||l->cur.kind==TOK_SHR){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_add(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_cmp(Arena*a,Lexer*l) {
    Expr*lhs=parse_shift(a,l);
    while(l->cur.kind==TOK_LT||l->cur.kind==TOK_LE||l->cur.kind==TOK_GT||l->cur.kind==TOK_GE){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_shift(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_eq(Arena*a,Lexer*l) {
    Expr*lhs=parse_cmp(a,l);
    while(l->cur.kind==TOK_EQEQ||l->cur.kind==TOK_NE){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_cmp(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_band(Arena*a,Lexer*l) {
    Expr*lhs=parse_eq(a,l);
    while(l->cur.kind==TOK_AND){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_eq(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_bxor(Arena*a,Lexer*l) {
    Expr*lhs=parse_band(a,l);
    while(l->cur.kind==TOK_XOR){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_band(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_bor(Arena*a,Lexer*l) {
    Expr*lhs=parse_bxor(a,l);
    while(l->cur.kind==TOK_BAR){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_bxor(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_land(Arena*a,Lexer*l) {
    Expr*lhs=parse_bor(a,l);
    while(l->cur.kind==TOK_AND_AND){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_bor(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_lor(Arena*a,Lexer*l) {
    Expr*lhs=parse_land(a,l);
    while(l->cur.kind==TOK_OR_OR){TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_land(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;lhs=e;}return lhs;
}
static Expr *parse_expr(Arena*a,Lexer*l) {
    Expr*lhs=parse_lor(a,l);
    if(l->cur.kind==TOK_EQ||l->cur.kind==TOK_PLUS_EQ||l->cur.kind==TOK_MINUS_EQ||l->cur.kind==TOK_STAR_EQ||
       l->cur.kind==TOK_SLASH_EQ||l->cur.kind==TOK_PERCENT_EQ||l->cur.kind==TOK_AND_EQ||l->cur.kind==TOK_OR_EQ||
       l->cur.kind==TOK_SHL_EQ||l->cur.kind==TOK_SHR_EQ){
        TokenKind op=l->cur.kind;lex_next(l);Expr*r=parse_expr(a,l);Expr*e=new_expr(a,EXPR_BIN);e->op=op;e->lhs=lhs;e->rhs=r;return e;
    } return lhs;
}

static void skip_advanced(Arena*a,Lexer*l) {
    (void)a;
    int depth=0;
    do {
        if(l->cur.kind==TOK_LBRACE) depth++;
        if(l->cur.kind==TOK_RBRACE) depth--;
        lex_next(l);
    } while(l->cur.kind!=TOK_EOF && (depth>0 || l->cur.kind!=TOK_SEMI));
    if(l->cur.kind==TOK_SEMI)lex_next(l);
}

static Stmt *stmt_new(Arena*a,StmtKind k){Stmt*s=(Stmt*)arena_alloc(a,sizeof(Stmt));memset(s,0,sizeof(*s));s->kind=k;return s;}
static Stmt *parse_stmt(Arena*a,Lexer*l);

static Stmt *parse_block(Arena*a,Lexer*l) {
    expect(l,TOK_LBRACE,"'{'");Stmt*head=NULL,*tail=NULL;
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Stmt*s=parse_stmt(a,l);
        if(!head)head=s;else tail->next=s;tail=s;
    }
    expect(l,TOK_RBRACE,"'}'");Stmt*b=stmt_new(a,STMT_BLOCK);b->body=head;return b;
}

static Stmt *parse_stmt(Arena*a,Lexer*l) {
    Token t=l->cur;
    if(t.kind==TOK_VAR||t.kind==TOK_CONST){
        lex_next(l);Stmt*s=stmt_new(a,STMT_VAR);
        if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT){
            s->type=l->cur;lex_next(l);s->name=expect(l,TOK_IDENT,"variable name");
        }else if(l->cur.kind==TOK_IDENT){
            Token first=l->cur;lex_next(l);
            if(l->cur.kind==TOK_IDENT){s->type=first;s->name=l->cur;lex_next(l);}
            else s->name=first;
        }else s->name=expect(l,TOK_IDENT,"variable name");
        if(l->cur.kind==TOK_EQ){lex_next(l);s->expr=parse_expr(a,l);}
        expect(l,TOK_SEMI,"';'");return s;
    }
    if(t.kind==TOK_RETURN){
        lex_next(l);Stmt*s=stmt_new(a,STMT_RETURN);
        if(l->cur.kind!=TOK_SEMI)s->expr=parse_expr(a,l);
        expect(l,TOK_SEMI,"';'");return s;
    }
    if(t.kind==TOK_PRINT){
        lex_next(l);Stmt*s=stmt_new(a,STMT_PRINT);expect(l,TOK_LPAREN,"'('");
        s->expr=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");expect(l,TOK_SEMI,"';'");return s;
    }
    if(t.kind==TOK_IF){
        lex_next(l);Stmt*s=stmt_new(a,STMT_IF);expect(l,TOK_LPAREN,"'('");s->expr=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");
        s->body=parse_block(a,l);
        if(l->cur.kind==TOK_ELSE){lex_next(l);if(l->cur.kind==TOK_IF)s->else_body=parse_stmt(a,l);else s->else_body=parse_block(a,l);}
        return s;
    }
    if(t.kind==TOK_WHILE){
        lex_next(l);Stmt*s=stmt_new(a,STMT_WHILE);expect(l,TOK_LPAREN,"'('");s->expr=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");
        s->body=parse_block(a,l);return s;
    }
    if(t.kind==TOK_DO){
        lex_next(l);Stmt*s=stmt_new(a,STMT_DOWHILE);s->body=parse_block(a,l);
        expect(l,TOK_WHILE,"'while'");expect(l,TOK_LPAREN,"'('");s->expr=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");expect(l,TOK_SEMI,"';'");return s;
    }
    if(t.kind==TOK_FOR){
        lex_next(l);expect(l,TOK_LPAREN,"'('");
        if(l->cur.kind==TOK_VAR||l->cur.kind==TOK_INT_TYPE||l->cur.kind==TOK_U64||l->cur.kind==TOK_IDENT){
            Token look=l->cur;
            if(look.kind==TOK_IDENT){
                lex_next(l);if(l->cur.kind==TOK_IN){
                    lex_next(l);Stmt*s=stmt_new(a,STMT_FOR_RANGE);s->name=look;s->expr=parse_expr(a,l);expect(l,TOK_DOTDOT,"'..'");
                    s->expr2=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");s->body=parse_block(a,l);return s;
                }
                /* classic loop began with bare ident: no var support, report */
                fprintf(stderr,"line %zu: expected 'in' or C-style for declaration\n",look.line);exit(1);
            }
            if(l->cur.kind==TOK_VAR)lex_next(l);
            if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT)lex_next(l);
            Token varname=expect(l,TOK_IDENT,"loop variable");
            Stmt*s=stmt_new(a,STMT_FOR_C);s->name=varname;
            if(l->cur.kind==TOK_EQ){lex_next(l);s->expr=parse_expr(a,l);}
            expect(l,TOK_SEMI,"';'");s->expr2=parse_expr(a,l);expect(l,TOK_SEMI,"';'");
            if(l->cur.kind==TOK_IDENT){
                Token update_name=l->cur;lex_next(l);
                Stmt*u=stmt_new(a,STMT_ASSIGN);u->name=update_name;
                if(l->cur.kind==TOK_INC||l->cur.kind==TOK_DEC){u->op=l->cur.kind;lex_next(l);}
                else if(l->cur.kind==TOK_PLUS_EQ||l->cur.kind==TOK_MINUS_EQ||l->cur.kind==TOK_STAR_EQ||l->cur.kind==TOK_SLASH_EQ){
                    u->op=l->cur.kind;lex_next(l);u->expr=parse_expr(a,l);
                }else if(l->cur.kind==TOK_EQ){u->op=l->cur.kind;lex_next(l);u->expr=parse_expr(a,l);}
                else{fprintf(stderr,"line %zu: unsupported for update\n",l->cur.line);exit(1);}
                s->a=u;
            }
            else { fprintf(stderr,"line %zu: unsupported for update; use i++\n",l->cur.line);exit(1);}
            expect(l,TOK_RPAREN,"')'");s->body=parse_block(a,l);return s;
        }
    }

    if(t.kind==TOK_SWITCH){
        lex_next(l);Stmt*s=stmt_new(a,STMT_SWITCH);expect(l,TOK_LPAREN,"'('");s->expr=parse_expr(a,l);expect(l,TOK_RPAREN,"')'");
        expect(l,TOK_LBRACE,"'{'");
        Stmt*cases=NULL,*ctail=NULL,*def=NULL;
        while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
            if(l->cur.kind==TOK_CASE){
                lex_next(l);Stmt*c=stmt_new(a,STMT_STUB);c->expr=parse_expr(a,l);expect(l,TOK_COLON,"':'");
                Stmt*ch=NULL,*ct=NULL;
                while(l->cur.kind!=TOK_CASE&&l->cur.kind!=TOK_DEFAULT&&l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
                    Stmt*x=parse_stmt(a,l);if(!ch)ch=x;else ct->next=x;ct=x;
                }
                c->body=ch;
                if(!cases)cases=c;else ctail->next=c;ctail=c;
            }else if(l->cur.kind==TOK_DEFAULT){
                lex_next(l);expect(l,TOK_COLON,"':'");Stmt*dh=NULL,*dt=NULL;
                while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){Stmt*x=parse_stmt(a,l);if(!dh)dh=x;else dt->next=x;dt=x;}
                def=stmt_new(a,STMT_BLOCK);def->body=dh;
            }else{fprintf(stderr,"line %zu: expected case or default\n",l->cur.line);exit(1);}
        }
        expect(l,TOK_RBRACE,"'}'");s->a=cases;s->b=def;return s;
    }
    if(t.kind==TOK_BREAK){lex_next(l);Stmt*s=stmt_new(a,STMT_BREAK);expect(l,TOK_SEMI,"';'");return s;}
    if(t.kind==TOK_CONTINUE){lex_next(l);Stmt*s=stmt_new(a,STMT_CONTINUE);expect(l,TOK_SEMI,"';'");return s;}
    if(t.kind==TOK_TRY||t.kind==TOK_THROW||t.kind==TOK_IMPORT||t.kind==TOK_CLASS||t.kind==TOK_STRUCT){
        if(t.kind==TOK_IMPORT){lex_next(l);Stmt*s=stmt_new(a,STMT_IMPORT);while(l->cur.kind!=TOK_SEMI&&l->cur.kind!=TOK_EOF)lex_next(l);expect(l,TOK_SEMI,"';'");return s;}
        if(t.kind==TOK_THROW){lex_next(l);Stmt*s=stmt_new(a,STMT_THROW);s->expr=parse_expr(a,l);expect(l,TOK_SEMI,"';'");return s;}
        fprintf(stderr,"line %zu: warning: advanced construct parsed as unsupported stub\n",t.line);
        skip_advanced(a,l);return stmt_new(a,STMT_STUB);
    }
    if(t.kind==TOK_IDENT||t.kind==TOK_THIS||t.kind==TOK_SUPER){
        Expr*lhs=parse_postfix(a,l);
        if(lhs->kind==EXPR_UNARY&&(lhs->op==TOK_INC||lhs->op==TOK_DEC)&&l->cur.kind==TOK_SEMI){
            Stmt*s=stmt_new(a,STMT_ASSIGN);s->target=lhs->lhs;s->op=lhs->op;
            if(s->target->kind==EXPR_VAR)s->name=s->target->name;
            expect(l,TOK_SEMI,"';'");return s;
        }
        if(l->cur.kind==TOK_EQ||l->cur.kind==TOK_PLUS_EQ||l->cur.kind==TOK_MINUS_EQ||l->cur.kind==TOK_STAR_EQ||
           l->cur.kind==TOK_SLASH_EQ||l->cur.kind==TOK_PERCENT_EQ||l->cur.kind==TOK_AND_EQ||l->cur.kind==TOK_OR_EQ||
           l->cur.kind==TOK_SHL_EQ||l->cur.kind==TOK_SHR_EQ){
            Stmt*s=stmt_new(a,STMT_ASSIGN);s->target=lhs;s->op=l->cur.kind;
            if(lhs->kind==EXPR_VAR)s->name=lhs->name;
            lex_next(l);s->expr=parse_expr(a,l);expect(l,TOK_SEMI,"';'");return s;
        }
        if(l->cur.kind==TOK_INC||l->cur.kind==TOK_DEC){
            Stmt*s=stmt_new(a,STMT_ASSIGN);s->target=lhs;s->op=l->cur.kind;
            if(lhs->kind==EXPR_VAR)s->name=lhs->name;
            lex_next(l);expect(l,TOK_SEMI,"';'");return s;
        }
        if(l->cur.kind==TOK_SEMI){expect(l,TOK_SEMI,"';'");Stmt*s=stmt_new(a,STMT_EXPR);s->expr=lhs;return s;}
    }
    if(t.kind==TOK_INPUT||t.kind==TOK_INT_TYPE||t.kind==TOK_DOUBLE||t.kind==TOK_STRING||
       t.kind==TOK_BOOL||t.kind==TOK_U8||t.kind==TOK_U16||t.kind==TOK_U32||
       t.kind==TOK_U64||t.kind==TOK_USIZE){
        Stmt*s=stmt_new(a,STMT_EXPR);s->expr=parse_expr(a,l);expect(l,TOK_SEMI,"';'");return s;
    }
    fprintf(stderr,"line %zu: unexpected statement token\n",t.line);exit(1);
}

static void parse_params(Arena*a,Lexer*l,Param**head,Param**tail) {
    if(l->cur.kind==TOK_RPAREN)return;
    bool saw_default=false;
    for(;;){
        if(l->cur.kind==TOK_VAR)lex_next(l);
        Token name,type={0};
        if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT){
            type=l->cur;lex_next(l);name=expect(l,TOK_IDENT,"parameter name");
        }else if(l->cur.kind==TOK_IDENT){
            Token first=l->cur;lex_next(l);
            if(l->cur.kind==TOK_IDENT){type=first;name=l->cur;lex_next(l);}else name=first;
        }else name=expect(l,TOK_IDENT,"parameter name");
        Param*p=(Param*)arena_alloc(a,sizeof(Param));memset(p,0,sizeof(*p));p->name=name;p->type=type;
        if(l->cur.kind==TOK_EQ){lex_next(l);p->has_default=true;p->def=parse_expr(a,l);saw_default=true;}
        else if(saw_default){fprintf(stderr,"line %zu: parameters with defaults must be trailing\n",name.line);exit(1);}
        if(!*head)*head=p;else (*tail)->next=p;*tail=p;
        if(l->cur.kind!=TOK_COMMA)break;
        lex_next(l);
    }
}

static Token parse_decl_name_type(Lexer*l,Token*type,const char*what) {
    *type=(Token){0};
    if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT){
        *type=l->cur;lex_next(l);return expect(l,TOK_IDENT,what);
    }
    if(l->cur.kind==TOK_IDENT){
        Token first=l->cur;lex_next(l);
        if(l->cur.kind==TOK_IDENT){*type=first;Token name=l->cur;lex_next(l);return name;}
        return first;
    }
    return expect(l,TOK_IDENT,what);
}

static void append_function(Program*p,Function*f) {
    if(!p->functions){p->functions=f;return;}
    Function*tail=p->functions;while(tail->next)tail=tail->next;tail->next=f;
}

static bool same_token(Token a,Token b) {
    return a.start&&b.start&&a.len==b.len&&memcmp(a.start,b.start,a.len)==0;
}

static Class *class_find_decl(Program*p,Token name) {
    for(Class*c=p->classes;c;c=c->next)if(same_token(c->name,name))return c;
    return NULL;
}

static Struct *struct_find_decl(Program*p,Class*owner,Token name) {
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

static bool params_same(Param*a,Param*b) {
    for(;a&&b;a=a->next,b=b->next)
        if((a->type.start||b->type.start)&&!same_token(a->type,b->type))return false;
    return !a&&!b;
}

static bool is_subclass(Class*child,Class*base) {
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

static void resolve_program(Program*p) {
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

static Access parse_access(Lexer*l) {
    if(l->cur.kind==TOK_PUBLIC){lex_next(l);return ACCESS_PUBLIC;}
    if(l->cur.kind==TOK_PROTECTED){lex_next(l);return ACCESS_PROTECTED;}
    if(l->cur.kind==TOK_PRIVATE){lex_next(l);return ACCESS_PRIVATE;}
    return ACCESS_PRIVATE;
}

static Struct *parse_struct_decl(Arena*a,Lexer*l,Program*p,Class*owner) {
    expect(l,TOK_STRUCT,"'struct'");
    Struct*s=(Struct*)arena_alloc(a,sizeof(Struct));memset(s,0,sizeof(*s));
    s->name=expect(l,TOK_IDENT,"struct name");s->owner=owner;
    expect(l,TOK_LBRACE,"'{'");
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Access access=parse_access(l);
        expect(l,TOK_VAR,"'var' in struct");
        Field*f=(Field*)arena_alloc(a,sizeof(Field));memset(f,0,sizeof(*f));
        f->name=parse_decl_name_type(l,&f->type,"struct field name");f->access=access;f->struct_owner=s;
        if(!s->fields)s->fields=f;else s->fields_tail->next=f;s->fields_tail=f;
        expect(l,TOK_SEMI,"';'");
    }
    expect(l,TOK_RBRACE,"'}'");
    if(!owner){
        if(!p->structs)p->structs=s;
        else{Struct*tail=p->structs;while(tail->next)tail=tail->next;tail->next=s;}
    }
    return s;
}

static Class *parse_class(Arena*a,Lexer*l,Program*p) {
    expect(l,TOK_CLASS,"'class'");Class*c=(Class*)arena_alloc(a,sizeof(Class));memset(c,0,sizeof(*c));
    c->name=expect(l,TOK_IDENT,"class name");
    if(l->cur.kind==TOK_EXTENDS){lex_next(l);c->base_name=expect(l,TOK_IDENT,"base class name");}
    expect(l,TOK_LBRACE,"'{'");
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Access access=parse_access(l);bool is_override=false;
        if(l->cur.kind==TOK_OVERRIDE){is_override=true;lex_next(l);}
        if(l->cur.kind==TOK_STRUCT){
            if(is_override){fprintf(stderr,"line %zu: override can only be used on methods\n",l->cur.line);exit(1);}
            Struct*s=parse_struct_decl(a,l,p,c);
            if(!c->nested_structs)c->nested_structs=s;
            else{Struct*tail=c->nested_structs;while(tail->next)tail=tail->next;tail->next=s;}
            continue;
        }
        if(l->cur.kind==TOK_VAR){
            if(is_override){fprintf(stderr,"line %zu: override can only be used on methods\n",l->cur.line);exit(1);}
            lex_next(l);Field*f=(Field*)arena_alloc(a,sizeof(Field));memset(f,0,sizeof(*f));
            f->name=parse_decl_name_type(l,&f->type,"field name");f->access=access;f->owner=c;
            if(!c->fields)c->fields=f;else c->fields_tail->next=f;c->fields_tail=f;
            expect(l,TOK_SEMI,"';'");continue;
        }
        bool is_dtor=false,is_ctor=false;Token ret={0},name={0};
        if(l->cur.kind==TOK_TILDE){
            lex_next(l);Token dtor_name=expect(l,TOK_IDENT,"destructor class name");
            if(dtor_name.len!=c->name.len||memcmp(dtor_name.start,c->name.start,c->name.len)!=0){
                fprintf(stderr,"line %zu: destructor name must match class\n",dtor_name.line);exit(1);
            }
            name=dtor_name;is_dtor=true;ret.kind=TOK_VOID;ret.start="void";ret.len=4;ret.line=dtor_name.line;
        }else{
            ret=l->cur;
            if(!type_start(ret.kind)){fprintf(stderr,"line %zu: expected class field or method\n",l->cur.line);exit(1);}
            lex_next(l);
            if(ret.kind==TOK_IDENT&&ret.len==c->name.len&&memcmp(ret.start,c->name.start,c->name.len)==0&&l->cur.kind==TOK_LPAREN){
                name=ret;is_ctor=true;
            }else name=expect(l,TOK_IDENT,"method name");
        }
        expect(l,TOK_LPAREN,"'('");Param*ph=NULL,*pt=NULL;parse_params(a,l,&ph,&pt);expect(l,TOK_RPAREN,"')'");
        Function*f=(Function*)arena_alloc(a,sizeof(Function));memset(f,0,sizeof(*f));
        if(is_override&&(is_ctor||is_dtor)){
            fprintf(stderr,"line %zu: constructors and destructors cannot be marked override\n",name.line);exit(1);
        }
        f->name=name;f->ret_type=ret;f->params=ph;f->owner=c;f->access=access;
        f->is_override=is_override;f->is_constructor=is_ctor;f->is_destructor=is_dtor;
        f->body=parse_block(a,l);
        if(is_dtor){if(c->destructor){fprintf(stderr,"line %zu: multiple destructors are not supported\n",name.line);exit(1);}c->destructor=f;}
        if(is_ctor&&!c->constructor)c->constructor=f;
        append_function(p,f);
    }
    expect(l,TOK_RBRACE,"'}'");return c;
}

static Program parse_program(Arena*a,Lexer*l) {
    Program p={0};
    while(l->cur.kind!=TOK_EOF){
        if(l->cur.kind==TOK_CLASS){
            Class*c=parse_class(a,l,&p);
            if(!p.classes)p.classes=c;else{Class*tail=p.classes;while(tail->next)tail=tail->next;tail->next=c;}
            continue;
        }
        if(l->cur.kind==TOK_STRUCT){
            parse_struct_decl(a,l,&p,NULL);
            continue;
        }
        if(l->cur.kind==TOK_IMPORT||l->cur.kind==TOK_FROM){
            fprintf(stderr,"line %zu: warning: import parsed but native/foreign modules are unsupported\n",l->cur.line);
            while(l->cur.kind!=TOK_SEMI&&l->cur.kind!=TOK_EOF)lex_next(l);
            if(l->cur.kind==TOK_SEMI)lex_next(l);
            continue;
        }
        if(l->cur.kind==TOK_AT||l->cur.kind==TOK_TRY){
            fprintf(stderr,"line %zu: warning: advanced declaration parsed as unsupported stub\n",l->cur.line);
            skip_advanced(a,l);continue;
        }
        if(!type_start(l->cur.kind)){fprintf(stderr,"line %zu: expected function return type\n",l->cur.line);exit(1);}
        Token ret=l->cur;lex_next(l);
        Token name=expect(l,TOK_IDENT,"function name");
        expect(l,TOK_LPAREN,"'('");
        Param*phead=NULL,*ptail=NULL;parse_params(a,l,&phead,&ptail);expect(l,TOK_RPAREN,"')'");
        if(l->cur.kind==TOK_THROWS){lex_next(l);while(l->cur.kind!=TOK_LBRACE&&l->cur.kind!=TOK_EOF)lex_next(l);}
        Stmt*body=parse_block(a,l);
        Function*f=(Function*)arena_alloc(a,sizeof(Function));memset(f,0,sizeof(*f));
        f->name=name;f->ret_type=ret;f->params=phead;f->body=body;f->access=ACCESS_PUBLIC;
        append_function(&p,f);
    }
    resolve_program(&p);
    return p;
}

/* ---------------- 4. Direct x86_64 Code Emitter ---------------- */
typedef struct { uint8_t*buf; size_t len,cap; } CodeBuf;
static void emit_u8(CodeBuf*c,uint8_t v){if(c->len>=c->cap){fprintf(stderr,"error: code buffer full\n");exit(1);}c->buf[c->len++]=v;}
static void emit_u32(CodeBuf*c,uint32_t v){for(int i=0;i<4;i++)emit_u8(c,(uint8_t)(v>>(i*8))); }
static void emit_i32(CodeBuf*c,int32_t v){emit_u32(c,(uint32_t)v);}
static void emit_u64(CodeBuf*c,uint64_t v){for(int i=0;i<8;i++)emit_u8(c,(uint8_t)(v>>(i*8))); }

#define MAX_SYMS 128
#define MAX_STRINGS 128
#define MAX_INPUT_TEMPS 48
typedef struct { const char*name; size_t len; int32_t off,len_off; Token type; bool is_object,is_array,is_owned; } VSym;
typedef struct { VSym items[MAX_SYMS]; size_t count; int32_t next_off; } SymTable;
static Class *class_find(Program*p,Token name) {
    for(Class*c=p->classes;c;c=c->next)
        if(c->name.len==name.len&&memcmp(c->name.start,name.start,name.len)==0)return c;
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
typedef struct { size_t breaks[256]; size_t break_count; size_t continues[256]; size_t continue_count; } LoopCtx;

static void patch_jump(CodeBuf*c,size_t patch) {
    int32_t disp=(int32_t)(c->len-(patch+5));if(c->buf[patch]==0x0F)disp=(int32_t)(c->len-(patch+6));
    size_t pos=patch+(c->buf[patch]==0x0F?2:1);memcpy(c->buf+pos,&disp,4);
}
typedef struct {
    CodeBuf*cb;SymTable*st;StringPool*sp;CallFixPool*calls;LoopCtx*loop;
    Arena*arena;Program*program;Function*function;Class*current_class;
    Expr*input_exprs[MAX_INPUT_TEMPS];int32_t input_offsets[MAX_INPUT_TEMPS];size_t input_count;
} EmitCtx;

#define SCRATCH_RET 8000
#define SCRATCH_ARRAY_PTR 8008
#define SCRATCH_ARRAY_NEWLEN 8016
#define SCRATCH_ARRAY_OLDLEN 8024
#define SCRATCH_ARRAY_INDEX 8032
#define SCRATCH_ARRAY_NEWBASE 8040
#define SCRATCH_DTOR_PTR 8048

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

static Class *expr_class(EmitCtx*x,Expr*e) {
    return e?class_find(x->program,expr_type(x,e)):NULL;
}

static Field *field_find(Class*c,Token name) {
    for(;c;c=c->base)for(Field*f=c->fields;f;f=f->next)
        if(f->name.len==name.len&&memcmp(f->name.start,name.start,name.len)==0)return f;
    return NULL;
}

static Field *struct_field_find(Struct*s,Token name) {
    if(!s)return NULL;
    for(Field*f=s->fields;f;f=f->next)if(same_token(f->name,name))return f;
    return NULL;
}

static Struct *expr_struct_type(EmitCtx*,Expr*);
static Field *field_find_for_expr(EmitCtx*x,Expr*base,Token name) {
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

static Function *resolve_overload(EmitCtx*,Class*,Token,ExprList*,bool,bool,bool);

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

static Token expr_type(EmitCtx*x,Expr*e) {
    if(!e)return (Token){0};
    switch(e->kind){
        case EXPR_INT:return builtin_type(TOK_INT_TYPE);
        case EXPR_FLOAT:return builtin_type(TOK_DOUBLE);
        case EXPR_STR:return builtin_type(TOK_STRING);
        case EXPR_BOOL:return builtin_type(TOK_BOOL);
        case EXPR_NULL:return (Token){.kind=TOK_NULL,.start="null",.len=4};
        case EXPR_VAR:{
            VSym*v=sym_find(x->st,e->name);return v?v->type:(Token){0};
        }
        case EXPR_NEW_OBJECT:case EXPR_NEW_ARRAY:return e->name;
        case EXPR_INDEX:return expr_type(x,e->lhs);
        case EXPR_MEMBER:{
            Field*f=field_find_for_expr(x,e->lhs,e->name);
            return f?f->type:(Token){0};
        }
        case EXPR_CALL:{
            if(e->lhs){
                if(e->lhs->kind==EXPR_VAR&&e->lhs->name.kind==TOK_SUPER){
                    Function*f=resolve_overload(x,x->current_class?x->current_class->base:NULL,e->name,e->args,false,true,false);
                    return f?f->ret_type:(Token){0};
                }
                Class*c=class_find(x->program,expr_type(x,e->lhs));
                Function*f=resolve_overload(x,c,e->name,e->args,false,true,false);
                return f?f->ret_type:(Token){0};
            }
            if(e->name.kind==TOK_SUPER){
                Class*c=x->current_class?x->current_class->base:NULL;
                Function*f=resolve_overload(x,c,c?c->name:e->name,e->args,false,true,true);
                return f?f->ret_type:(Token){0};
            }
            Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false);
            return f?f->ret_type:(Token){0};
        }
        case EXPR_UNARY:{
            if(e->op==TOK_BANG)return builtin_type(TOK_BOOL);
            Token operand=expr_type(x,e->lhs);
            return operand.kind==TOK_INPUT_VALUE?builtin_type(TOK_INT_TYPE):operand;
        }
        case EXPR_ABS:{
            Token operand=expr_type(x,e->lhs);
            return operand.kind==TOK_INPUT_VALUE?builtin_type(TOK_INT_TYPE):operand;
        }
        case EXPR_BIN:{
            if(e->op==TOK_EQEQ||e->op==TOK_NE||e->op==TOK_LT||e->op==TOK_LE||
               e->op==TOK_GT||e->op==TOK_GE||e->op==TOK_AND_AND||e->op==TOK_OR_OR)
                return builtin_type(TOK_BOOL);
            Token left=expr_type(x,e->lhs),right=expr_type(x,e->rhs);
            return left.kind==TOK_DOUBLE||right.kind==TOK_DOUBLE?builtin_type(TOK_DOUBLE):builtin_type(TOK_INT_TYPE);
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

static bool argument_type_matches(EmitCtx*x,Token actual,Token expected,bool*exact) {
    if(!actual.start||!expected.start)return true;
    if(actual.kind==TOK_NULL){
        Class*expected_class=class_find(x->program,expected);
        return expected_class||expected.kind==TOK_STRING;
    }
    if(same_token(actual,expected)){*exact=true;return true;}
    Class*actual_class=class_find(x->program,actual);
    Class*expected_class=class_find(x->program,expected);
    return actual_class&&expected_class&&is_subclass(actual_class,expected_class);
}

static bool overload_matches(EmitCtx*x,Function*f,ExprList*args,size_t*exact_count,size_t*defaults) {
    size_t actual_count=expr_list_count(args),param_count=0;
    for(Param*p=f->params;p;p=p->next)param_count++;
    if(actual_count>param_count||param_count>(f->owner?5u:6u))return false;
    ExprList*arg=args;Param*p=f->params;*exact_count=0;*defaults=0;
    for(;p;p=p->next){
        if(arg){
            bool exact=false;
            if(!argument_type_matches(x,expr_type(x,arg->expr),param_type(x,p),&exact))return false;
            if(exact)(*exact_count)++;
            arg=arg->next;
        }else{
            if(!p->has_default)return false;
            (*defaults)++;
        }
    }
    return true;
}

static Function *resolve_overload(EmitCtx*x,Class*owner,Token name,ExprList*args,
                                  bool global_only,bool include_ancestors,bool constructor) {
    Function*best=NULL;size_t best_exact=0,best_defaults=SIZE_MAX,best_depth=SIZE_MAX;
    bool ambiguous=false;
    size_t depth=0;
    for(Class*scope=owner;;scope=include_ancestors&&scope?scope->base:NULL,depth++){
        for(Function*f=x->program->functions;f;f=f->next){
            if(global_only?f->owner!=NULL:f->owner!=scope)continue;
            if(!same_token(f->name,name))continue;
            if(f->is_constructor!=constructor||f->is_destructor)continue;
            size_t exact=0,defaults=0;
            if(!overload_matches(x,f,args,&exact,&defaults))continue;
            if(!best||exact>best_exact||
               (exact==best_exact&&defaults<best_defaults)||
               (exact==best_exact&&defaults==best_defaults&&depth<best_depth)){
                best=f;best_exact=exact;best_defaults=defaults;best_depth=depth;ambiguous=false;
            }else if(exact==best_exact&&defaults==best_defaults&&depth==best_depth){
                ambiguous=true;
            }
        }
        if(global_only||!include_ancestors||!scope)break;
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
    if(count>(f->owner?5u:6u)){fprintf(stderr,"line %zu: function has too many parameters for the native ABI\n",f->name.line);exit(1);}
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
        if(!is_subclass(runtime,c))continue;
        for(Class*k=runtime;k;k=k->base){
            if(k->destructor)return true;
            if(k==c)break;
        }
    }
    return false;
}

static void emit_ctor_call(EmitCtx*x,Class*c,ExprList*args) {
    Function*ctor=resolve_overload(x,c,c->name,args,false,false,true);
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

static void emit_object_header(CodeBuf*cb,Class*c) {
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x00);emit_u32(cb,c->type_id);
    emit_u8(cb,0x48);emit_u8(cb,0xC7);emit_u8(cb,0x40);emit_u8(cb,0x08);emit_u32(cb,(uint32_t)class_size(c));
}

static void emit_new_object(EmitCtx*x,Expr*e) {
    Class*c=class_find(x->program,e->name);
    if(!c){fprintf(stderr,"line %zu: unknown class\n",e->name.line);exit(1);}
    emit_mmap(x->cb,class_size(c));
    emit_object_header(x->cb,c);
    emit_ctor_call(x,c,e->args);
}

static void emit_resize_array(EmitCtx*,Expr*);
static void emit_destroy_pointer(EmitCtx*,Class*);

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
    CodeBuf*cb=x->cb;size_t branch_patches[128],branch_count=0;Function*targets[128];
    for(Class*c=x->program->classes;c;c=c->next){
        if(c==static_class||!is_subclass(c,static_class))continue;
        Function*override=effective_method(x->program,c,static_class,m);
        if(!override||override==m)continue;
        if(branch_count>=128){fprintf(stderr,"error: too many method overrides\n");exit(1);}
        emit_u8(cb,0x48);emit_u8(cb,0x81);emit_u8(cb,0x3F);emit_u32(cb,c->type_id);
        branch_patches[branch_count]=cb->len;emit_u8(cb,0x0F);emit_u8(cb,0x84);emit_i32(cb,0);
        targets[branch_count++]=override;
    }
    emit_call_fixup(x,m);size_t end_jump=cb->len;emit_u8(cb,0xE9);emit_i32(cb,0);
    for(size_t i=0;i<branch_count;i++){
        patch_jump(cb,branch_patches[i]);emit_call_fixup(x,targets[i]);
        size_t jump=cb->len;emit_u8(cb,0xE9);emit_i32(cb,0);patch_jump(cb,jump);
    }
    patch_jump(cb,end_jump);
}

static void emit_method_call(EmitCtx*x,Expr*e) {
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
    Function*m=resolve_overload(x,c,e->name,e->args,false,true,false);
    if(!m){fprintf(stderr,"line %zu: unknown method or no matching overload\n",e->name.line);exit(1);}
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
    Class*c=expr_class(x,e->lhs);
    if(!c){fprintf(stderr,"line %zu: indexing requires a class array\n",e->name.line);exit(1);}
    emit_expr(x,e->rhs);emit_u8(x->cb,0x50);
    emit_expr(x,e->lhs);
    emit_u8(x->cb,0x59); /* index -> rcx */
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x69);emit_u8(x->cb,0xC9);emit_u32(x->cb,(uint32_t)class_size(c));
    emit_u8(x->cb,0x48);emit_u8(x->cb,0x01);emit_u8(x->cb,0xC8);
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
            VSym*s=sym_find(x->st,e->name);if(!s){fprintf(stderr,"line %zu: undefined variable\n",e->name.line);exit(1);}
            emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x85);emit_i32(c,-s->off);break;
        }
        case EXPR_MEMBER:{
            Field*f=field_find_for_expr(x,e->lhs,e->name);
            if(!f){fprintf(stderr,"line %zu: unknown field\n",e->name.line);exit(1);}
            check_field_access(x,f,e->name);
            emit_expr(x,e->lhs);
            if(f->struct_type){
                emit_u8(c,0x48);emit_u8(c,0x8D);emit_u8(c,0x80);emit_i32(c,(int32_t)f->offset);
            }else{
                emit_u8(c,0x48);emit_u8(c,0x8B);emit_u8(c,0x80);emit_i32(c,(int32_t)f->offset);
            }
            break;
        }
        case EXPR_INDEX:
            emit_index_address(x,e);break;
        case EXPR_NEW_OBJECT:
            emit_new_object(x,e);break;
        case EXPR_NEW_ARRAY:
            fprintf(stderr,"line %zu: object arrays can only be initialized in a variable declaration\n",e->name.line);exit(1);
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
                Function*f=resolve_overload(x,NULL,e->name,e->args,true,false,false);
                if(!f){fprintf(stderr,"line %zu: no matching function overload for '%.*s'\n",e->name.line,(int)e->name.len,e->name.start);exit(1);}
                emit_call_arguments(x,f,e->args,NULL,false,false);emit_call_fixup(x,f);
            }break;
        case EXPR_BIN:{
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
            else if(e->op==TOK_SLASH||e->op==TOK_PERCENT){emit_u8(c,0x48);emit_u8(c,0x99);emit_u8(c,0x48);emit_u8(c,0xF7);emit_u8(c,0xF9);if(e->op==TOK_PERCENT){emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xD0);}}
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
        VSym*v=sym_find(x->st,target->name);
        if(!v){fprintf(stderr,"line %zu: undefined variable\n",target->name.line);exit(1);}
        emit_store_rax_rbp(cb,v->off);return;
    }
    if(target->kind==EXPR_MEMBER){
        Field*f=field_find_for_expr(x,target->lhs,target->name);
        if(!f){fprintf(stderr,"line %zu: unknown field\n",target->name.line);exit(1);}
        check_field_access(x,f,target->name);
        if(f->struct_type){
            fprintf(stderr,"line %zu: whole-struct assignment is not supported; assign its fields individually\n",target->name.line);exit(1);
        }
        emit_u8(cb,0x50);emit_expr(x,target->lhs);emit_u8(cb,0x59);
        emit_u8(cb,0x48);emit_u8(cb,0x89);emit_u8(cb,0x88);emit_i32(cb,(int32_t)f->offset);return;
    }
    if(target->kind==EXPR_INDEX){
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
    Function*ctor=resolve_overload(x,base,base->name,args,false,false,true);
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
                if(!type.start&&s->expr)type=expr_type(x,s->expr);
                VSym*v=sym_add_typed(x->st,s->name,type,x->program);
                if(s->expr&&s->expr->kind==EXPR_NEW_ARRAY){
                    sym_add_len_slot(x->st,v);v->is_owned=true;emit_array_init(x,s->expr,v);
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
                    emit_expr(x,s->target);
                    emit_u8(c,0x48);emit_u8(c,0xFF);emit_u8(c,(uint8_t)(s->op==TOK_INC?0xC0:0xC8));
                    emit_store_target(x,s->target);break;
                }
                if(s->op==TOK_EQ)emit_expr(x,s->expr);
                else{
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
                emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x85);emit_u8(c,0xC0);
                emit_u8(c,0x0F);emit_u8(c,0x85);emit_i32(c,(int32_t)(start-(c->len)));
                break;
            }
            case STMT_FOR_RANGE:{
                if(expr_type(x,s->expr).kind==TOK_INPUT_VALUE||expr_type(x,s->expr2).kind==TOK_INPUT_VALUE){
                    fprintf(stderr,"line %zu: convert dynamic input before using it in a loop range\n",x->function->name.line);exit(1);
                }
                size_t oldb=x->loop->break_count,oldc=x->loop->continue_count;
                VSym*v=sym_add(x->st,s->name);emit_expr(x,s->expr);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-v->off);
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
                emit_expr(x,s->expr);VSym*v=sym_add(x->st,s->name);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0x85);emit_i32(c,-v->off);
                size_t start=c->len;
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
                size_t oldb=x->loop->break_count;
                emit_expr(x,s->expr);emit_u8(c,0x49);emit_u8(c,0x89);emit_u8(c,0xC0); /* r8 = switch value */
                size_t matches[128]={0};size_t nm=0;
                for(Stmt*q=s->a;q;q=q->next){
                    if(expr_type(x,q->expr).kind==TOK_INPUT_VALUE){
                        fprintf(stderr,"line %zu: convert dynamic input before using it in a switch\n",x->function->name.line);exit(1);
                    }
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

static void compile_program(CodeBuf*c,Program*program,Arena*arena) {
        size_t start_call=c->len;emit_u8(c,0xE8);emit_i32(c,0);
        emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xC7);
        emit_u8(c,0x48);emit_u8(c,0xC7);emit_u8(c,0xC0);emit_u32(c,60);
        emit_u8(c,0x0F);emit_u8(c,0x05);

        FuncAddr addrs[128]={0};size_t ac=0;
        StringPool sp={0};CallFixPool calls={0};LoopCtx loop={0};

        for(Function*f=program->functions;f;f=f->next){
            if(ac>=128){fprintf(stderr,"error: too many functions\n");exit(1);}
            addrs[ac].function=f;addrs[ac].addr=c->len;ac++;
            SymTable st={0};
            if(f->owner){
                Token this_name={.kind=TOK_IDENT,.start="this",.len=4,.line=f->name.line};
                VSym*this_sym=sym_add(&st,this_name);this_sym->type=f->owner->name;
            }
            for(Param*p=f->params;p;p=p->next)sym_add_typed(&st,p->name,p->type,program);
            EmitCtx x={.cb=c,.st=&st,.sp=&sp,.calls=&calls,.loop=&loop,.arena=arena,.program=program,.function=f,.current_class=f->owner};
            emit_u8(c,0x55);emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xE5);
            emit_u8(c,0x48);emit_u8(c,0x81);emit_u8(c,0xEC);emit_u32(c,8192);
            size_t pi=f->owner?1:0;
            if(f->owner){VSym*ts=sym_find(&st,(Token){.start="this",.len=4});emit_u8(c,0x48);emit_u8(c,0x89);emit_u8(c,0xBD);emit_i32(c,-ts->off);}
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
            if(!f->owner&&f->name.len==4&&memcmp(f->name.start,"main",4)==0)main_addr=addrs[i].addr;
        }
        if(main_addr==SIZE_MAX){fprintf(stderr,"error: missing int main() function\n");exit(1);}
        int32_t rel=(int32_t)(main_addr-(start_call+5));memcpy(c->buf+start_call+1,&rel,4);
        for(size_t i=0;i<sp.count;i++){
            size_t off=c->len;int32_t disp=(int32_t)(off-(sp.items[i].patch_pos+4));
            memcpy(c->buf+sp.items[i].patch_pos,&disp,4);
            for(size_t j=0;j<sp.items[i].len;j++)emit_u8(c,(uint8_t)sp.items[i].data[j]);
            emit_u8(c,0);
        }
    }

static void put_u16(uint8_t*p,uint16_t v){memcpy(p,&v,2);}
static void put_u32(uint8_t*p,uint32_t v){memcpy(p,&v,4);}
static void put_u64(uint8_t*p,uint64_t v){memcpy(p,&v,8);}
static void write_elf64(const char*path,const CodeBuf*c){
        uint8_t h[120]={0};uint64_t total=120+c->len;
        h[0]=0x7f;h[1]='E';h[2]='L';h[3]='F';h[4]=2;h[5]=1;h[6]=1;
        put_u16(h+16,2);put_u16(h+18,0x3e);put_u32(h+20,1);put_u64(h+24,0x400078);put_u64(h+32,64);
        put_u16(h+52,64);put_u16(h+54,56);put_u16(h+56,1);
        put_u32(h+64,1);put_u32(h+68,5);put_u64(h+72,0);put_u64(h+80,0x400000);put_u64(h+88,0x400000);
        put_u64(h+96,total);put_u64(h+104,total);put_u64(h+112,0x1000);
        FILE*f=fopen(path,"wb");if(!f){perror(path);exit(1);}
        if(fwrite(h,1,sizeof(h),f)!=sizeof(h)||fwrite(c->buf,1,c->len,f)!=c->len){fprintf(stderr,"error: write failed\n");fclose(f);exit(1);}
        fclose(f);chmod(path,0755);
    }

int main(int argc,char**argv){
        if(argc<2){fprintf(stderr,"usage: %s <input.vosl> [-o output]\n",argv[0]);return 1;}
        const char*out="a.out";if(argc>=4&&strcmp(argv[2],"-o")==0)out=argv[3];
        Arena a;arena_init(&a,16*1024*1024);char*src=read_file(&a,argv[1]);
        Lexer l={.arena=&a,.src=src,.pos=0,.line=1};lex_next(&l);
        Program program=parse_program(&a,&l);
        CodeBuf c={.buf=(uint8_t*)arena_alloc(&a,256*1024),.len=0,.cap=256*1024};
        compile_program(&c,&program,&a);write_elf64(out,&c);
        printf("Compiled %s -> %s (%zu bytes ELF64)\n",argv[1],out,120+c.len);
        return 0;
    }

