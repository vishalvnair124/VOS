#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool alnum(char c) { return alpha(c) || digit(c); }
bool tok_eq(Token t, const char *s) { size_t n = strlen(s); return t.len == n && memcmp(t.start, s, n) == 0; }

void lex_next(Lexer *l) {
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
        KW("var",TOK_VAR); KW("const",TOK_CONST); KW("static",TOK_STATIC);
        KW("void",TOK_VOID); KW("int",TOK_INT_TYPE); KW("double",TOK_DOUBLE); KW("string",TOK_STRING);
        KW("bool",TOK_BOOL); KW("u8",TOK_U8); KW("u16",TOK_U16); KW("u32",TOK_U32); KW("u64",TOK_U64); KW("usize",TOK_USIZE);
        KW("return",TOK_RETURN); KW("print",TOK_PRINT); KW("input",TOK_INPUT);
        KW("if",TOK_IF); KW("else",TOK_ELSE); KW("switch",TOK_SWITCH); KW("case",TOK_CASE); KW("default",TOK_DEFAULT);
        KW("while",TOK_WHILE); KW("do",TOK_DO); KW("for",TOK_FOR); KW("in",TOK_IN); KW("break",TOK_BREAK); KW("continue",TOK_CONTINUE);
        KW("class",TOK_CLASS); KW("interface",TOK_INTERFACE); KW("implements",TOK_IMPLEMENTS);
        KW("struct",TOK_STRUCT); KW("table",TOK_TABLE); KW("enum",TOK_ENUM); KW("public",TOK_PUBLIC); KW("private",TOK_PRIVATE); KW("this",TOK_THIS);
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

