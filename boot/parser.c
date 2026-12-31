#define _XOPEN_SOURCE 700
#include "vosl.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Token expect(Lexer*l,TokenKind k,const char*m) {
    if(l->cur.kind!=k){fprintf(stderr,"line %zu: expected %s, got token\n",l->cur.line,m);exit(1);}
    Token t=l->cur;lex_next(l);return t;
}
static bool type_start(TokenKind k) {
    return k==TOK_VOID||k==TOK_INT_TYPE||k==TOK_DOUBLE||k==TOK_STRING||k==TOK_BOOL||
           k==TOK_U8||k==TOK_U16||k==TOK_U32||k==TOK_U64||k==TOK_USIZE||k==TOK_IDENT||
           k==TOK_STAR||k==TOK_AT;
}

static Token parse_type_argument(Lexer*l) {
    if(!type_start(l->cur.kind)){
        fprintf(stderr,"line %zu: expected generic type argument\n",l->cur.line);exit(1);
    }
    Token type=l->cur;lex_next(l);return type;
}

Expr *parse_expr(Arena*,Lexer*);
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
    if(t.kind==TOK_LBRACK){
        Expr*e=new_expr(a,EXPR_MATRIX_LITERAL);
        ExprList*tail=NULL;
        lex_next(l);
        while(l->cur.kind!=TOK_RBRACK&&l->cur.kind!=TOK_EOF){
            expect(l,TOK_LBRACK,"'[' starting matrix row");
            size_t row_cols=0;
            do{
                ExprList*cell=(ExprList*)arena_alloc(a,sizeof(ExprList));memset(cell,0,sizeof(*cell));
                cell->expr=parse_expr(a,l);
                if(!e->args)e->args=cell;else tail->next=cell;
                tail=cell;row_cols++;
                if(l->cur.kind!=TOK_COMMA)break;
                lex_next(l);
            }while(true);
            expect(l,TOK_RBRACK,"']' ending matrix row");
            if(!row_cols){fprintf(stderr,"line %zu: matrix rows cannot be empty\n",t.line);exit(1);}
            if(!e->rows)e->cols=row_cols;
            else if(e->cols!=row_cols){fprintf(stderr,"line %zu: matrix literal rows must have equal lengths\n",t.line);exit(1);}
            e->rows++;
            if(l->cur.kind!=TOK_COMMA)break;
            lex_next(l);
        }
        expect(l,TOK_RBRACK,"']' ending matrix literal");
        if(!e->rows){fprintf(stderr,"line %zu: matrix literal cannot be empty\n",t.line);exit(1);}
        return e;
    }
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
        if(tok_eq(type,"matrix")&&l->cur.kind==TOK_LT){
            lex_next(l);Token element=parse_type_argument(l);
            expect(l,TOK_GT,"'>'");
            Expr*e=new_expr(a,EXPR_NEW_COLLECTION);e->name=type;e->type_arg=element;
            parse_call_args(a,l,e);return e;
        }
        if(collection_kind(type)!=COLLECTION_NONE){
            Expr*e=new_expr(a,EXPR_NEW_COLLECTION);e->name=type;
            parse_call_args(a,l,e);return e;
        }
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
Expr *parse_expr(Arena*a,Lexer*l) {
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
            if(tok_eq(first,"matrix")&&l->cur.kind==TOK_LT){
                s->type=first;lex_next(l);s->type_arg=parse_type_argument(l);
                expect(l,TOK_GT,"'>'");s->name=expect(l,TOK_IDENT,"variable name");
            }else if(l->cur.kind==TOK_IDENT){s->type=first;s->name=l->cur;lex_next(l);}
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
            Token loop_type={0};
            if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT){
                loop_type=l->cur;lex_next(l);
            }
            Token varname=expect(l,TOK_IDENT,"loop variable");
            Stmt*s=stmt_new(a,STMT_FOR_C);s->name=varname;
            s->type=loop_type.start?loop_type:(Token){.kind=TOK_INT_TYPE,.start="int",.len=3,.line=varname.line};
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
        if(t.kind==TOK_IMPORT){fprintf(stderr,"line %zu: imports must be declared at module scope\n",t.line);exit(1);}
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
        Token name,type={0},type_arg={0};
        if(type_start(l->cur.kind)&&l->cur.kind!=TOK_IDENT){
            type=l->cur;lex_next(l);name=expect(l,TOK_IDENT,"parameter name");
        }else if(l->cur.kind==TOK_IDENT){
            Token first=l->cur;lex_next(l);
            if(tok_eq(first,"matrix")&&l->cur.kind==TOK_LT){
                type=first;lex_next(l);type_arg=parse_type_argument(l);expect(l,TOK_GT,"'>'");
                name=expect(l,TOK_IDENT,"parameter name");
            }else if(l->cur.kind==TOK_IDENT){type=first;name=l->cur;lex_next(l);}else name=first;
        }else name=expect(l,TOK_IDENT,"parameter name");
        Param*p=(Param*)arena_alloc(a,sizeof(Param));memset(p,0,sizeof(*p));p->name=name;p->type=type;p->type_arg=type_arg;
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

static Module *current_module;
static void parse_module_source(Arena*,Program*,Module*,const char*);

static char *canonical_path(Arena*a,const char*path,size_t line) {
    char *resolved=realpath(path,NULL);
    if(!resolved){
        fprintf(stderr,"line %zu: cannot resolve module path '%s': %s\n",line,path,strerror(errno));
        exit(1);
    }
    size_t len=strlen(resolved)+1;
    char *copy=(char*)arena_alloc(a,len);memcpy(copy,resolved,len);free(resolved);
    return copy;
}

static char *module_spec_path(Arena*a,Lexer*l) {
    if(l->cur.kind==TOK_STR){
        Token path=l->cur;lex_next(l);
        char *copy=(char*)arena_alloc(a,path.len+1);
        memcpy(copy,path.start,path.len);copy[path.len]='\0';return copy;
    }
    Token first=expect(l,TOK_IDENT,"module name");
    size_t cap=4096,len=0;
    char *path=(char*)arena_alloc(a,cap);
    for(;;){
        if(len+first.len+2>cap){fprintf(stderr,"error: module path is too long\n");exit(1);}
        memcpy(path+len,first.start,first.len);len+=first.len;
        if(l->cur.kind!=TOK_DOT)break;
        lex_next(l);
        path[len++]='/';
        first=expect(l,TOK_IDENT,"module name after '.'");
    }
    path[len]='\0';return path;
}

static char *resolve_import_path(Arena*a,Module*from,const char*spec,size_t line) {
    char *mapped=(char*)arena_alloc(a,strlen(spec)+6);
    strcpy(mapped,spec);
    size_t len=strlen(mapped);
    if(len<5||strcmp(mapped+len-5,".vosl")!=0)strcat(mapped,".vosl");
    char candidate[4096];
    if(mapped[0]=='/'){
        if(strlen(mapped)>=sizeof(candidate)){fprintf(stderr,"line %zu: module path is too long\n",line);exit(1);}
        strcpy(candidate,mapped);
    }else{
        const char *slash=strrchr(from->path,'/');
        size_t dirlen=slash?(size_t)(slash-from->path):0;
        if(dirlen+1+strlen(mapped)+1>sizeof(candidate)){
            fprintf(stderr,"line %zu: module path is too long\n",line);exit(1);
        }
        if(dirlen)memcpy(candidate,from->path,dirlen);
        candidate[dirlen]='/';strcpy(candidate+dirlen+1,mapped);
    }
    return canonical_path(a,candidate,line);
}

static Module *module_find(Program*p,const char*path) {
    for(Module*m=p->modules;m;m=m->next)if(strcmp(m->path,path)==0)return m;
    return NULL;
}

static Token module_name_token(Arena*a,const char*path) {
    const char *base=strrchr(path,'/');
    base=base?base+1:path;
    size_t len=strlen(base);
    if(len>=5&&strcmp(base+len-5,".vosl")==0)len-=5;
    char *name=(char*)arena_alloc(a,len+1);memcpy(name,base,len);name[len]='\0';
    return (Token){.kind=TOK_IDENT,.start=name,.len=len,.line=1};
}

static Module *module_get(Arena*a,Program*p,char*path) {
    Module*m=module_find(p,path);if(m)return m;
    m=(Module*)arena_alloc(a,sizeof(Module));memset(m,0,sizeof(*m));
    m->path=path;m->name=module_name_token(a,path);
    if(!p->modules)p->modules=m;else p->modules_tail->next=m;
    p->modules_tail=m;return m;
}

static void append_module_import(Arena*a,Module*from,Module*target,
                                Token alias,Token imported,Token local,bool is_symbol) {
    for(ModuleImport*i=from->imports;i;i=i->next){
        Token existing=i->is_symbol?i->local_name:i->alias;
        Token added=is_symbol?local:alias;
        if(same_token(existing,added)){
            fprintf(stderr,"line %zu: duplicate import name '%.*s'\n",
                    added.line,(int)added.len,added.start);exit(1);
        }
    }
    ModuleImport*i=(ModuleImport*)arena_alloc(a,sizeof(ModuleImport));memset(i,0,sizeof(*i));
    i->alias=alias;i->imported_name=imported;i->local_name=local;
    i->target=target;i->is_symbol=is_symbol;
    if(!from->imports)from->imports=i;else from->imports_tail->next=i;
    from->imports_tail=i;
}

static void parse_import(Arena*a,Program*p,Module*from,Lexer*l) {
    bool selective=l->cur.kind==TOK_FROM;
    size_t line=l->cur.line;lex_next(l);
    char *spec=module_spec_path(a,l);
    char *path=resolve_import_path(a,from,spec,line);
    Module*target=module_get(a,p,path);
    if(!selective){
        Token alias=target->name;
        if(l->cur.kind==TOK_AS){lex_next(l);alias=expect(l,TOK_IDENT,"module alias");}
        append_module_import(a,from,target,alias,(Token){0},(Token){0},false);
        expect(l,TOK_SEMI,"';'");
    }else{
        expect(l,TOK_IMPORT,"'import'");
        for(;;){
            Token imported=expect(l,TOK_IDENT,"imported function name");
            Token local=imported;
            if(l->cur.kind==TOK_AS){lex_next(l);local=expect(l,TOK_IDENT,"import alias");}
            append_module_import(a,from,target,(Token){0},imported,local,true);
            if(l->cur.kind!=TOK_COMMA)break;
            lex_next(l);
        }
        expect(l,TOK_SEMI,"';'");
    }
    if(target->state==0){
        target->state=1;
        char *source=read_file(a,target->path);
        parse_module_source(a,p,target,source);
        target->state=2;
    }
}

static EnumDecl *parse_enum_decl(Arena*a,Lexer*l) {
    expect(l,TOK_ENUM,"'enum'");
    EnumDecl*e=(EnumDecl*)arena_alloc(a,sizeof(EnumDecl));memset(e,0,sizeof(*e));
    e->name=expect(l,TOK_IDENT,"enum name");
    expect(l,TOK_LBRACE,"'{'");
    uint64_t next_value=0;
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Token name=expect(l,TOK_IDENT,"enum member name");
        for(EnumValue*v=e->values;v;v=v->next)
            if(same_token(v->name,name)){
                fprintf(stderr,"line %zu: duplicate enum member '%.*s'\n",name.line,(int)name.len,name.start);exit(1);
            }
        uint64_t value=next_value;
        if(l->cur.kind==TOK_EQ){
            lex_next(l);
            bool negative=false;
            if(l->cur.kind==TOK_MINUS){negative=true;lex_next(l);}
            Token literal=expect(l,TOK_INT,"integer enum value");
            value=negative?UINT64_C(0)-literal.val:literal.val;
        }
        EnumValue*v=(EnumValue*)arena_alloc(a,sizeof(EnumValue));memset(v,0,sizeof(*v));
        v->name=name;v->value=value;
        if(!e->values)e->values=v;else e->values_tail->next=v;e->values_tail=v;
        next_value=value+1;
        if(l->cur.kind!=TOK_COMMA)break;
        lex_next(l);
    }
    expect(l,TOK_RBRACE,"'}'");
    if(!e->values){fprintf(stderr,"line %zu: enum must declare at least one member\n",e->name.line);exit(1);}
    return e;
}

static Access parse_access(Lexer*l) {
    if(l->cur.kind==TOK_PUBLIC){lex_next(l);return ACCESS_PUBLIC;}
    if(l->cur.kind==TOK_PROTECTED){lex_next(l);return ACCESS_PROTECTED;}
    if(l->cur.kind==TOK_PRIVATE){lex_next(l);return ACCESS_PRIVATE;}
    return ACCESS_PRIVATE;
}

static bool static_member_is_field(Lexer*l) {
    Lexer peek=*l;
    if(peek.cur.kind==TOK_VAR)lex_next(&peek);
    if(!type_start(peek.cur.kind))return false;
    lex_next(&peek);
    if(peek.cur.kind==TOK_IDENT)lex_next(&peek);
    return peek.cur.kind==TOK_EQ||peek.cur.kind==TOK_SEMI;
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

static size_t next_static_slot;

static void append_class_reference(Arena*a,Lexer*l,ClassBase**head,ClassBase**tail) {
    ClassBase*ref=(ClassBase*)arena_alloc(a,sizeof(ClassBase));memset(ref,0,sizeof(*ref));
    ref->name=expect(l,TOK_IDENT,"parent type name");
    if(!*head)*head=ref;else (*tail)->next=ref;
    *tail=ref;
}

static Class *parse_type_decl(Arena*a,Lexer*l,Program*p) {
    bool is_interface=l->cur.kind==TOK_INTERFACE;
    lex_next(l);
    Class*c=(Class*)arena_alloc(a,sizeof(Class));memset(c,0,sizeof(*c));c->is_interface=is_interface;
    c->name=expect(l,TOK_IDENT,"class name");
    if(l->cur.kind==TOK_EXTENDS){
        lex_next(l);
        if(is_interface){
            append_class_reference(a,l,&c->interface_bases,&c->interface_bases_tail);
            while(l->cur.kind==TOK_COMMA){lex_next(l);append_class_reference(a,l,&c->interface_bases,&c->interface_bases_tail);}
        }else{
            c->base_name=expect(l,TOK_IDENT,"base class name");
            if(l->cur.kind==TOK_COMMA){
                fprintf(stderr,"line %zu: a class may extend only one class; use implements for interfaces\n",l->cur.line);exit(1);
            }
        }
    }
    if(l->cur.kind==TOK_IMPLEMENTS){
        if(is_interface){fprintf(stderr,"line %zu: interfaces extend other interfaces; they do not use implements\n",l->cur.line);exit(1);}
        lex_next(l);
        append_class_reference(a,l,&c->interfaces,&c->interfaces_tail);
        while(l->cur.kind==TOK_COMMA){lex_next(l);append_class_reference(a,l,&c->interfaces,&c->interfaces_tail);}
    }
    expect(l,TOK_LBRACE,"'{'");
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Access access=is_interface?ACCESS_PUBLIC:parse_access(l);
        bool is_override=false,is_static=false;
        for(;;){
            if(l->cur.kind==TOK_PUBLIC){lex_next(l);access=ACCESS_PUBLIC;}
            else if(l->cur.kind==TOK_PROTECTED){lex_next(l);access=ACCESS_PROTECTED;}
            else if(l->cur.kind==TOK_PRIVATE){lex_next(l);access=ACCESS_PRIVATE;}
            else if(l->cur.kind==TOK_STATIC){is_static=true;lex_next(l);}
            else if(l->cur.kind==TOK_OVERRIDE){is_override=true;lex_next(l);}
            else break;
        }
        if(l->cur.kind==TOK_STRUCT){
            if(is_interface){fprintf(stderr,"line %zu: interfaces cannot declare fields or nested structs\n",l->cur.line);exit(1);}
            if(is_override){fprintf(stderr,"line %zu: override can only be used on methods\n",l->cur.line);exit(1);}
            Struct*s=parse_struct_decl(a,l,p,c);
            if(!c->nested_structs)c->nested_structs=s;
            else{Struct*tail=c->nested_structs;while(tail->next)tail=tail->next;tail->next=s;}
            continue;
        }
        if(l->cur.kind==TOK_VAR||(is_static&&static_member_is_field(l))){
            if(is_interface){fprintf(stderr,"line %zu: interfaces cannot declare fields\n",l->cur.line);exit(1);}
            if(is_override){fprintf(stderr,"line %zu: override can only be used on methods\n",l->cur.line);exit(1);}
            if(l->cur.kind==TOK_VAR)lex_next(l);
            Field*f=(Field*)arena_alloc(a,sizeof(Field));memset(f,0,sizeof(*f));
            f->name=parse_decl_name_type(l,&f->type,"field name");f->access=access;f->owner=c;
            f->is_static=is_static;
            if(is_static){f->static_slot=next_static_slot++;}
            if(l->cur.kind==TOK_EQ){lex_next(l);f->init=parse_expr(a,l);}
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
        if(is_interface&&(is_ctor||is_dtor||is_static||is_override||access!=ACCESS_PUBLIC)){
            fprintf(stderr,"line %zu: interface methods must be public instance method declarations\n",name.line);exit(1);
        }
        if(is_override&&(is_ctor||is_dtor)){
            fprintf(stderr,"line %zu: constructors and destructors cannot be marked override\n",name.line);exit(1);
        }
        if(is_static&&(is_ctor||is_dtor)){
            fprintf(stderr,"line %zu: constructors and destructors cannot be static\n",name.line);exit(1);
        }
        f->name=name;f->ret_type=ret;f->params=ph;f->module=current_module;f->owner=c;f->access=access;
        f->is_override=is_override;f->is_static=is_static;f->is_constructor=is_ctor;f->is_destructor=is_dtor;
        if(is_interface){
            expect(l,TOK_SEMI,"';' after interface method declaration");
            f->is_abstract=true;
        }else f->body=parse_block(a,l);
        if(is_dtor){if(c->destructor){fprintf(stderr,"line %zu: multiple destructors are not supported\n",name.line);exit(1);}c->destructor=f;}
        if(is_ctor&&!c->constructor)c->constructor=f;
        append_function(p,f);
    }
    expect(l,TOK_RBRACE,"'}'");return c;
}

static Class *parse_table_decl(Arena*a,Lexer*l) {
    expect(l,TOK_TABLE,"'table'");
    Class*c=(Class*)arena_alloc(a,sizeof(Class));memset(c,0,sizeof(*c));
    c->name=expect(l,TOK_IDENT,"table schema name");c->is_table=true;
    expect(l,TOK_LBRACE,"'{'");
    while(l->cur.kind!=TOK_RBRACE&&l->cur.kind!=TOK_EOF){
        Field*f=(Field*)arena_alloc(a,sizeof(Field));memset(f,0,sizeof(*f));
        f->name=expect(l,TOK_IDENT,"table column name");
        expect(l,TOK_COLON,"':' after table column name");
        f->type=l->cur;
        if(!type_start(f->type.kind)){
            fprintf(stderr,"line %zu: expected table column type\n",l->cur.line);exit(1);
        }
        lex_next(l);f->owner=c;f->access=ACCESS_PUBLIC;
        if(!c->fields)c->fields=f;else c->fields_tail->next=f;c->fields_tail=f;
        if(l->cur.kind==TOK_COMMA)lex_next(l);
        else if(l->cur.kind!=TOK_RBRACE){fprintf(stderr,"line %zu: expected ',' or '}' after table column\n",l->cur.line);exit(1);}
    }
    expect(l,TOK_RBRACE,"'}'");
    if(!c->fields){fprintf(stderr,"line %zu: table schema must declare at least one column\n",c->name.line);exit(1);}
    return c;
}

static void parse_module_source(Arena*a,Program*p,Module*module,const char*source) {
    Lexer lexer={.arena=a,.src=source,.pos=0,.line=1};
    lex_next(&lexer);
    Lexer*l=&lexer;
    Module*previous=current_module;current_module=module;
    while(l->cur.kind!=TOK_EOF){
        if(l->cur.kind==TOK_ENUM){
            EnumDecl*e=parse_enum_decl(a,l);
            for(EnumDecl*existing=p->enums;existing;existing=existing->next)
                if(same_token(existing->name,e->name)){
                    fprintf(stderr,"line %zu: duplicate enum '%.*s'\n",e->name.line,(int)e->name.len,e->name.start);exit(1);
                }
            if(!p->enums)p->enums=e;else{EnumDecl*tail=p->enums;while(tail->next)tail=tail->next;tail->next=e;}
            continue;
        }
        if(l->cur.kind==TOK_CLASS||l->cur.kind==TOK_INTERFACE){
            Class*c=parse_type_decl(a,l,p);
            if(!p->classes)p->classes=c;else{Class*tail=p->classes;while(tail->next)tail=tail->next;tail->next=c;}
            continue;
        }
        if(l->cur.kind==TOK_TABLE){
            Class*c=parse_table_decl(a,l);
            if(!p->classes)p->classes=c;else{Class*tail=p->classes;while(tail->next)tail=tail->next;tail->next=c;}
            continue;
        }
        if(l->cur.kind==TOK_STRUCT){
            parse_struct_decl(a,l,p,NULL);
            continue;
        }
        if(l->cur.kind==TOK_IMPORT||l->cur.kind==TOK_FROM){
            parse_import(a,p,module,l);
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
        f->name=name;f->ret_type=ret;f->params=phead;f->body=body;f->module=module;f->access=ACCESS_PUBLIC;
        append_function(p,f);
    }
    current_module=previous;
}

static void validate_module_imports(Program*p) {
    for(Module*module=p->modules;module;module=module->next){
        for(ModuleImport*i=module->imports;i;i=i->next){
            if(!i->is_symbol)continue;
            for(Function*f=p->functions;f;f=f->next)
                if(!f->owner&&f->module==module&&same_token(f->name,i->local_name)){
                    fprintf(stderr,"line %zu: imported name '%.*s' conflicts with a local function\n",
                            i->local_name.line,(int)i->local_name.len,i->local_name.start);exit(1);
                }
            bool found=false;
            for(Function*f=p->functions;f;f=f->next)
                if(!f->owner&&f->module==i->target&&same_token(f->name,i->imported_name)){
                    found=true;break;
                }
            if(!found){
                fprintf(stderr,"line %zu: module '%.*s' has no function '%.*s'\n",
                        i->imported_name.line,(int)i->target->name.len,i->target->name.start,
                        (int)i->imported_name.len,i->imported_name.start);exit(1);
            }
        }
    }
}

Program parse_program(Arena*a,const char*path) {
    Program p={0};
    next_static_slot=0;
    char *root_path=canonical_path(a,path,1);
    Module*root=module_get(a,&p,root_path);
    p.root_module=root;root->state=1;
    char *source=read_file(a,root_path);
    parse_module_source(a,&p,root,source);
    root->state=2;
    validate_module_imports(&p);
    resolve_program(&p);
    return p;
}

