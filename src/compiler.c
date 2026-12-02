/* compiler.c - Translates a small unsigned-short C function into SJ16 assembly. Owner: Mokshit */
#include "compiler.h"
#include "util.h"

#define NAME_LIMIT 15
#define VARIABLE_LIMIT 3

enum {
    TOKEN_NAME = 256, TOKEN_NUMBER, TOKEN_UNSIGNED, TOKEN_SHORT,
    TOKEN_VOID, TOKEN_FOR, TOKEN_RETURN, TOKEN_LE, TOKEN_INCREMENT
};

typedef struct {
    int kind, line;
    char name[NAME_LIMIT + 1];
    unsigned number;
} Token;

typedef struct {
    char name[NAME_LIMIT + 1];
    unsigned initial;
} Variable;

typedef struct {
    int init, condition_left, condition_right, step;
    int destination, left, right, operation;
    unsigned start;
    int init_line, condition_line, step_line, body_line;
} Loop;

typedef struct {
    const char *next;
    int line, error, program_line, return_line;
    Token token;
    Variable variables[VARIABLE_LIMIT];
    int variable_count, result;
    Loop loop;
} Parser;

typedef struct {
    char *text;
    int capacity, length, line, error;
} Writer;

/* Retains the first error instead of replacing it with a later parsing failure. */
static int fail(Parser *parser, int line)
{
    if (parser->error == 0)
        parser->error = line;
    return 0;
}

/* Returns the keyword token of name, -1 for an unsupported C keyword, else TOKEN_NAME. */
static int keyword(const char *name)
{
    static const char *const unsupported[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do",
        "double", "else", "enum", "extern", "float", "goto", "if", "inline",
        "int", "long", "register", "restrict", "signed", "sizeof", "static",
        "struct", "switch", "typedef", "union", "volatile", "while",
        "_Bool", "_Complex", "_Imaginary"
    };
    unsigned i;
    if (str_eq(name, "unsigned")) return TOKEN_UNSIGNED;
    if (str_eq(name, "short")) return TOKEN_SHORT;
    if (str_eq(name, "void")) return TOKEN_VOID;
    if (str_eq(name, "for")) return TOKEN_FOR;
    if (str_eq(name, "return")) return TOKEN_RETURN;
    for (i = 0; i < sizeof unsupported / sizeof unsupported[0]; i++)
        if (str_eq(name, unsupported[i]))
            return -1;
    return TOKEN_NAME;
}

/* Reads the next token from the source and counts lines. */
static void next_token(Parser *parser)
{
    const char *source = parser->next;
    Token *token = &parser->token;
    int length = 0;
    if (parser->error != 0)
        return;
    while (is_space(*source) || *source == '\n' || *source == '\v' || *source == '\f') {
        if (*source == '\n')
            parser->line++;
        source++;
    }
    token->line = parser->line;
    if (is_alpha(*source)) {
        while (is_alpha(*source) || is_digit(*source)) {
            if (length == NAME_LIMIT) {
                fail(parser, token->line);
                return;
            }
            token->name[length++] = *source++;
        }
        token->name[length] = '\0';
        token->kind = keyword(token->name);
        if (token->kind < 0)
            fail(parser, token->line);
    } else if (is_digit(*source)) {
        token->kind = TOKEN_NUMBER;
        token->number = 0;
        while (is_digit(*source)) {
            unsigned digit = (unsigned)(*source++ - '0');
            if (token->number > (65535U - digit) / 10U) {
                fail(parser, token->line);
                return;
            }
            token->number = token->number * 10U + digit;
        }
        if (is_alpha(*source))
            fail(parser, token->line);
    } else if (*source == '<' && source[1] == '=') {
        token->kind = TOKEN_LE;
        source += 2;
    } else if (*source == '+' && source[1] == '+') {
        token->kind = TOKEN_INCREMENT;
        source += 2;
    } else {
        token->kind = (unsigned char)*source;
        switch (*source) {
        case '\0':
            break;
        case '(': case ')': case '{': case '}': case ',': case ';':
        case '=': case '+': case '-': case '*':
            source++;
            break;
        default:
            fail(parser, token->line);
        }
    }
    parser->next = source;
}

/* Accepts the current token if it has this kind and moves on; otherwise records an error. */
static int consume(Parser *parser, int kind)
{
    if (parser->error != 0)
        return 0;
    if (parser->token.kind != kind)
        return fail(parser, parser->token.line);
    next_token(parser);
    return parser->error == 0;
}

/* Returns the index of the variable called name, or -1. */
static int find_variable(const Parser *parser, const char *name)
{
    int i;
    for (i = 0; i < parser->variable_count; i++)
        if (str_eq(parser->variables[i].name, name))
            return i;
    return -1;
}

/* Parses the name of a declared variable and gives its index. */
static int parse_variable(Parser *parser, int *index)
{
    if (parser->error != 0)
        return 0;
    if (parser->token.kind != TOKEN_NAME)
        return fail(parser, parser->token.line);
    *index = find_variable(parser, parser->token.name);
    if (*index < 0)
        return fail(parser, parser->token.line);
    return consume(parser, TOKEN_NAME);
}

/* Parses one declared name with an optional initial value. */
static int parse_item(Parser *parser)
{
    Variable *variable;
    int i;
    if (parser->error != 0)
        return 0;
    if (parser->token.kind != TOKEN_NAME || parser->variable_count == VARIABLE_LIMIT ||
        find_variable(parser, parser->token.name) >= 0)
        return fail(parser, parser->token.line);
    variable = &parser->variables[parser->variable_count++];
    for (i = 0; parser->token.name[i] != '\0'; i++)
        variable->name[i] = parser->token.name[i];
    variable->name[i] = '\0';
    variable->initial = 0;
    if (!consume(parser, TOKEN_NAME))
        return 0;
    if (parser->token.kind == '=') {
        if (!consume(parser, '='))
            return 0;
        if (parser->token.kind != TOKEN_NUMBER)
            return fail(parser, parser->token.line);
        variable->initial = parser->token.number;
        return consume(parser, TOKEN_NUMBER);
    }
    return 1;
}

/* Parses: unsigned short item {, item}; */
static int parse_declaration(Parser *parser)
{
    if (!consume(parser, TOKEN_UNSIGNED) || !consume(parser, TOKEN_SHORT) || !parse_item(parser))
        return 0;
    while (parser->token.kind == ',')
        if (!consume(parser, ',') || !parse_item(parser))
            return 0;
    return consume(parser, ';');
}

/* Parses the loop body: d = x op y; where op is + - or *. */
static int parse_body(Parser *parser)
{
    Loop *loop = &parser->loop;
    loop->body_line = parser->token.line;
    if (!parse_variable(parser, &loop->destination) || !consume(parser, '=') ||
        !parse_variable(parser, &loop->left))
        return 0;
    loop->operation = parser->token.kind;
    if (loop->operation != '+' && loop->operation != '-' && loop->operation != '*')
        return fail(parser, parser->token.line);
    return consume(parser, loop->operation) && parse_variable(parser, &loop->right) && consume(parser, ';');
}

/* Parses: for (i = number; a <= b; w++) body */
static int parse_for(Parser *parser)
{
    Loop *loop = &parser->loop;
    if (!consume(parser, TOKEN_FOR) || !consume(parser, '('))
        return 0;
    loop->init_line = parser->token.line;
    if (!parse_variable(parser, &loop->init) || !consume(parser, '='))
        return 0;
    if (parser->token.kind != TOKEN_NUMBER || parser->token.number > 511)
        return fail(parser, parser->token.line);
    loop->start = parser->token.number;
    if (!consume(parser, TOKEN_NUMBER) || !consume(parser, ';'))
        return 0;
    loop->condition_line = parser->token.line;
    if (!parse_variable(parser, &loop->condition_left) || !consume(parser, TOKEN_LE) ||
        !parse_variable(parser, &loop->condition_right) || !consume(parser, ';'))
        return 0;
    loop->step_line = parser->token.line;
    return parse_variable(parser, &loop->step) && consume(parser, TOKEN_INCREMENT) &&
           consume(parser, ')') && parse_body(parser);
}

/* Parses: return name; */
static int parse_return(Parser *parser)
{
    parser->return_line = parser->token.line;
    return consume(parser, TOKEN_RETURN) && parse_variable(parser, &parser->result) && consume(parser, ';');
}

/* Parses the whole function: header, declarations, for loop, return. */
static int parse_program(Parser *parser)
{
    next_token(parser);
    parser->program_line = parser->token.line;
    if (!consume(parser, TOKEN_UNSIGNED) || !consume(parser, TOKEN_SHORT) ||
        !consume(parser, TOKEN_NAME) || !consume(parser, '(') ||
        !consume(parser, TOKEN_VOID) || !consume(parser, ')') || !consume(parser, '{'))
        return 0;
    while (parser->token.kind == TOKEN_UNSIGNED)
        if (!parse_declaration(parser))
            return 0;
    return parse_for(parser) && parse_return(parser) && consume(parser, '}') && consume(parser, 0);
}

/* Every append reserves space for the terminating NUL, even when output is full. */
static void append_char(Writer *writer, char ch)
{
    if (writer->error != 0)
        return;
    if (writer->length >= writer->capacity - 1) {
        writer->error = writer->line;
        return;
    }
    writer->text[writer->length++] = ch;
    writer->text[writer->length] = '\0';
}

/* Appends a string to the output buffer. */
static void append_text(Writer *writer, const char *text)
{
    while (*text != '\0' && writer->error == 0)
        append_char(writer, *text++);
}

/* Appends an unsigned number in decimal. */
static void append_number(Writer *writer, unsigned value)
{
    unsigned divisor = 10000;
    while (divisor > value && divisor > 1)
        divisor /= 10;
    do {
        append_char(writer, (char)('0' + value / divisor));
        value %= divisor;
        divisor /= 10;
    } while (divisor != 0);
}

/* Appends one line that uses a variable's address, for example [R0+0x32]. */
static void emit_memory(Writer *writer, const char *prefix, int variable)
{
    const char *hex = "0123456789ABCDEF";
    unsigned address = 0x30U + 2U * (unsigned)variable;
    append_text(writer, prefix);
    append_text(writer, "[R0+0x");
    append_char(writer, hex[address >> 4]);
    append_char(writer, hex[address & 15]);
    append_text(writer, "]\n");
}

/* Source lines follow each emitted group so output-space errors remain traceable. */
static void emit_program(const Parser *parser, const char *tag, Writer *writer)
{
    const Loop *loop = &parser->loop;
    int i;
    writer->line = parser->program_line;
    append_text(writer, "        .org 0x00\n");
    writer->line = loop->init_line;
    append_text(writer, "        LDI  R1, ");
    append_number(writer, loop->start);
    append_char(writer, '\n');
    emit_memory(writer, "        ST   R1, ", loop->init);
    writer->line = loop->condition_line;
    emit_memory(writer, "loop:   LD   R1, ", loop->condition_left);
    emit_memory(writer, "        LD   R2, ", loop->condition_right);
    /* CMP b,a sets borrow when b < a, which ends an unsigned a <= b loop. */
    append_text(writer, "        CMP  R2, R1\n        JC   done\n");
    writer->line = loop->body_line;
    emit_memory(writer, "        LD   R1, ", loop->left);
    emit_memory(writer, "        LD   R2, ", loop->right);
    if (loop->operation == '+')
        append_text(writer, "        ADD  R1, R1, R2\n");
    else if (loop->operation == '-')
        append_text(writer, "        SUB  R1, R1, R2\n");
    else
        append_text(writer, "        MUL  R1, R1, R2\n");
    emit_memory(writer, "        ST   R1, ", loop->destination);
    writer->line = loop->step_line;
    emit_memory(writer, "        LD   R1, ", loop->step);
    append_text(writer, "        ADDI R1, R1, 1\n");
    emit_memory(writer, "        ST   R1, ", loop->step);
    append_text(writer, "        JMP  loop\n");
    writer->line = parser->return_line;
    emit_memory(writer, "done:   LD   R1, ", parser->result);
    emit_memory(writer, "        ST   R1, ", parser->variable_count);
    append_text(writer, "        HLT\n        .org 0x30\n");
    for (i = 0; i < parser->variable_count; i++) {
        append_text(writer, "        .word ");
        append_number(writer, parser->variables[i].initial);
        append_char(writer, '\n');
    }
    append_text(writer, "        .word 0\n        .org 0x38\n        .ascii \"");
    append_text(writer, tag);
    append_text(writer, "\"\n");
}

/* Compiles the C subset to SJ16 assembly. Returns 0, or the failing line number. */
int compile(const char *c_source, const char *tag, char *asm_out, int capacity)
{
    Parser parser;
    Writer writer;
    int i;
    if (asm_out == 0 || capacity <= 0)
        return 1;
    asm_out[0] = '\0';
    if (c_source == 0 || tag == 0)
        return 1;
    /* Tags occupy eight bytes; quotes and newlines cannot be emitted literally. */
    for (i = 0; tag[i] != '\0'; i++)
        if (i == 8 || tag[i] == '"' || tag[i] == '\n')
            return 1;
    parser.next = c_source;
    parser.line = 1;
    parser.error = 0;
    parser.variable_count = 0;
    if (!parse_program(&parser))
        return parser.error;
    writer.text = asm_out;
    writer.capacity = capacity;
    writer.length = 0;
    writer.line = 1;
    writer.error = 0;
    emit_program(&parser, tag, &writer);
    if (writer.error != 0)
        asm_out[0] = '\0';
    return writer.error;
}
