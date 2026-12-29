#ifndef VOSL_H
#define VOSL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { uint8_t *base; size_t used, cap; } Arena;
void arena_init(Arena *arena, size_t cap);
void *arena_alloc(Arena *arena, size_t size);
char *read_file(Arena *arena, const char *path);

typedef enum {
    TOK_EOF, TOK_IDENT, TOK_INT, TOK_FLOAT, TOK_STR, TOK_TRUE, TOK_FALSE, TOK_NULL,
    TOK_VAR, TOK_CONST,
    TOK_VOID, TOK_INT_TYPE, TOK_DOUBLE, TOK_STRING, TOK_BOOL, TOK_U8, TOK_U16,
    TOK_U32, TOK_U64, TOK_USIZE,
    TOK_RETURN, TOK_PRINT, TOK_INPUT, TOK_STATIC,
    TOK_IF, TOK_ELSE, TOK_SWITCH, TOK_CASE, TOK_DEFAULT, TOK_WHILE, TOK_DO, TOK_FOR,
    TOK_IN, TOK_BREAK, TOK_CONTINUE,
    TOK_CLASS, TOK_INTERFACE, TOK_IMPLEMENTS, TOK_STRUCT, TOK_TABLE, TOK_ENUM, TOK_PUBLIC, TOK_PRIVATE, TOK_PROTECTED, TOK_OVERRIDE, TOK_THIS,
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

typedef struct {
    TokenKind kind;
    const char *start;
    size_t len, line;
    uint64_t val;
    double fval;
} Token;

typedef struct {
    Arena *arena;
    const char *src;
    size_t pos, line;
    Token cur;
} Lexer;
void lex_next(Lexer *lexer);
bool tok_eq(Token token, const char *text);

typedef enum {
    EXPR_INT, EXPR_FLOAT, EXPR_STR, EXPR_BOOL, EXPR_NULL, EXPR_VAR, EXPR_UNARY,
    EXPR_BIN, EXPR_ABS, EXPR_CALL, EXPR_INPUT, EXPR_CAST, EXPR_MEMBER, EXPR_INDEX,
    EXPR_NEW_OBJECT, EXPR_NEW_ARRAY, EXPR_NEW_COLLECTION, EXPR_MATRIX_LITERAL
} ExprKind;

typedef struct Expr Expr;
typedef struct ExprList { Expr *expr; struct ExprList *next; } ExprList;
struct Expr {
    ExprKind kind;
    Token name, type_arg;
    uint64_t val;
    double fval;
    size_t rows, cols;
    TokenKind op;
    Expr *lhs, *rhs, *arg1, *arg2;
    ExprList *args;
};

typedef enum {
    STMT_VAR, STMT_ASSIGN, STMT_RETURN, STMT_PRINT, STMT_EXPR, STMT_BLOCK,
    STMT_IF, STMT_SWITCH, STMT_WHILE, STMT_DOWHILE, STMT_FOR_C, STMT_FOR_RANGE,
    STMT_BREAK, STMT_CONTINUE, STMT_TRY, STMT_THROW, STMT_IMPORT, STMT_STUB
} StmtKind;

typedef struct Stmt {
    StmtKind kind;
    Token name, str_lit, type, type_arg;
    TokenKind op;
    Expr *expr, *expr2, *expr3, *target;
    struct Stmt *a, *b, *next, *body, *else_body;
    struct Stmt *case_body, *default_body, *cases_next;
} Stmt;

typedef struct Param { Token name, type, type_arg; bool has_default; Expr *def; struct Param *next; } Param;
typedef struct Class Class;
typedef struct Struct Struct;
typedef struct Module Module;
typedef struct ModuleImport ModuleImport;
typedef enum { ACCESS_PRIVATE, ACCESS_PROTECTED, ACCESS_PUBLIC } Access;

typedef struct Function {
    Token name, ret_type;
    Param *params;
    Stmt *body;
    Module *module;
    Class *owner;
    Access access;
    bool is_constructor, is_destructor, is_override, is_static, is_abstract;
    struct Function *next;
} Function;

typedef struct SwitchCase { Expr *value; Stmt *body; struct SwitchCase *next; } SwitchCase;
typedef struct ClassBase {
    Token name;
    Class *klass;
    struct ClassBase *next;
} ClassBase;
typedef struct Field {
    Token name, type;
    size_t offset, size;
    Access access;
    Class *owner;
    Struct *struct_owner, *struct_type;
    bool is_static;
    size_t static_slot;
    Expr *init;
    struct Field *next;
} Field;

struct Struct {
    Token name;
    Class *owner;
    Field *fields, *fields_tail;
    size_t size;
    unsigned layout_state;
    struct Struct *next;
};

struct Class {
    Token name, base_name;
    Class *base;
    ClassBase *interfaces, *interfaces_tail;
    ClassBase *interface_bases, *interface_bases_tail;
    Field *fields, *fields_tail;
    Struct *nested_structs;
    Function *constructor, *destructor;
    size_t field_count, size;
    uint32_t type_id;
    unsigned layout_state, inheritance_state;
    bool is_interface, is_table;
    struct Class *next;
};

typedef struct EnumValue {
    Token name;
    uint64_t value;
    struct EnumValue *next;
} EnumValue;

typedef struct EnumDecl {
    Token name;
    EnumValue *values, *values_tail;
    struct EnumDecl *next;
} EnumDecl;

struct ModuleImport {
    Token alias, imported_name, local_name;
    Module *target;
    bool is_symbol;
    ModuleImport *next;
};

struct Module {
    char *path;
    Token name;
    ModuleImport *imports, *imports_tail;
    unsigned state;
    Module *next;
};

typedef struct {
    Function *functions;
    Class *classes;
    Struct *structs;
    EnumDecl *enums;
    Module *modules, *modules_tail, *root_module;
} Program;
Program parse_program(Arena *arena, const char *path);
Expr *parse_expr(Arena *arena, Lexer *lexer);
void resolve_program(Program *program);
bool same_token(Token a, Token b);
bool params_same(Param *a, Param *b);
Struct *struct_find_decl(Program *program, Class *owner, Token name);
bool is_subclass(Class *child, Class *base);
typedef enum {
    COLLECTION_NONE, COLLECTION_LIST, COLLECTION_TUPLE, COLLECTION_MAP, COLLECTION_SET,
    COLLECTION_STACK, COLLECTION_QUEUE, COLLECTION_CIRCULAR_QUEUE, COLLECTION_VRING,
    COLLECTION_RING, COLLECTION_LINKED_LIST, COLLECTION_CIRCULAR_LINKED_LIST
} CollectionKind;
CollectionKind collection_kind(Token name);

typedef struct { uint8_t *buf; size_t len, cap; } CodeBuf;
void compile_program(CodeBuf *code, Program *program, Arena *arena);
void write_elf64(const char *path, const CodeBuf *code);

#endif
