#include "vosl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <input.vosl> [-o output]\n", argv[0]);
        return 1;
    }

    const char *out = "a.out";
    if (argc >= 4 && strcmp(argv[2], "-o") == 0) out = argv[3];

    Arena arena;
    arena_init(&arena, 16 * 1024 * 1024);
    char *source = read_file(&arena, argv[1]);

    Lexer lexer = {.arena = &arena, .src = source, .pos = 0, .line = 1};
    lex_next(&lexer);
    Program program = parse_program(&arena, &lexer);

    CodeBuf code = {
        .buf = (uint8_t *)arena_alloc(&arena, 256 * 1024),
        .len = 0,
        .cap = 256 * 1024
    };
    compile_program(&code, &program, &arena);
    write_elf64(out, &code);
    printf("Compiled %s -> %s (%zu bytes ELF64)\n", argv[1], out, 120 + code.len);
    return 0;
}

