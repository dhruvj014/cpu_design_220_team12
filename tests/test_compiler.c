/* test_compiler.c - Checks C translation, rejected input, output bounds and execution results. Owner: Mokshit */
#include <stdio.h>
#include "compiler.h"
#include "assembler.h"
#include "cpu.h"
#include "cpu_layout.h"
#include "util.h"

static const char *const FACT_C =
#include "fact_c.inc"
;
static const char *const FACT_ASM =
#include "fact.inc"
;

static int checks = 0;
static int failures = 0;

/* Records one check and prints it if it fails. */
static void expect(int condition, const char *name)
{
    checks++;
    if (!condition) {
        failures++;
        printf("FAIL: %s\n", name);
    }
}

/* Checks that two numbers are equal and prints both if not. */
static void expect_value(int actual, int expected, const char *name)
{
    checks++;
    if (actual != expected) {
        failures++;
        printf("FAIL: %s: got %d, expected %d\n", name, actual, expected);
    }
}

/* Returns the big-endian word at address. */
static u16 word_at(const Memory *memory, int address)
{
    return (u16)((memory->byte[address] << 8) | memory->byte[address + 1]);
}

/* Returns 1 if both memory images are identical. */
static int same_memory(const Memory *left, const Memory *right)
{
    int i;
    for (i = 0; i < MEM_SIZE; i++)
        if (left->byte[i] != right->byte[i])
            return 0;
    return 1;
}

/* Changes one known fragment to keep each test focused on a single input rule. */
static int change_source(const char *old, const char *replacement, char *out, int capacity)
{
    int from = 0, to = 0, matched = 0;
    int old_length = str_len(old);
    while (FACT_C[from] != '\0') {
        int i = 0;
        if (!matched) {
            while (i < old_length && FACT_C[from + i] == old[i])
                i++;
        }
        if (!matched && i == old_length) {
            for (i = 0; replacement[i] != '\0'; i++) {
                if (to >= capacity - 1)
                    return 0;
                out[to++] = replacement[i];
            }
            from += old_length;
            matched = 1;
        } else {
            if (to >= capacity - 1)
                return 0;
            out[to++] = FACT_C[from++];
        }
    }
    out[to] = '\0';
    return matched;
}

/* Compiles source and assembles the result into memory. */
static int compile_image(const char *source, Memory *memory, const char *name)
{
    char assembly[ASM_CAP];
    int line = compile(source, "FACT 8! ", assembly, ASM_CAP);
    expect_value(line, 0, name);
    if (line != 0)
        return 0;
    line = assemble(assembly, memory, &CPU_LAYOUT);
    expect_value(line, 0, "generated assembly is accepted");
    return line == 0;
}

/* Runs a program and checks its result and step count. */
static void check_execution(Memory *memory, u16 return_address, int result,
                            int expected_steps, const char *name)
{
    Cpu cpu;
    StepInfo info;
    CpuStatus status = CPU_OK;
    int steps = 0;
    int reset = cpu_reset(&cpu, &CPU_LAYOUT);
    expect_value(reset, 0, "execution reset");
    if (reset != 0)
        return;
    while (status == CPU_OK && steps < MAX_STEPS) {
        status = cpu_step(&cpu, memory, &info);
        steps++;
    }
    expect_value(status, CPU_HALT, name);
    expect_value(steps, expected_steps, "execution step count");
    expect_value(word_at(memory, return_address), result, name);
    expect_value(cpu.r[REG_SP], 0x100, "factorial leaves stack unused");
}

/* Checks that the compiled factorial matches the hand translation and runs. */
static void test_factorial(void)
{
    Memory compiled, hand;
    int line;
    if (!compile_image(FACT_C, &compiled, "factorial compiles"))
        return;
    line = assemble(FACT_ASM, &hand, &CPU_LAYOUT);
    expect_value(line, 0, "hand-written factorial assembles");
    if (line != 0)
        return;
    expect(same_memory(&compiled, &hand), "compiled and hand-written images match in all 256 bytes");
    check_execution(&compiled, 0x36, 40320, 93, "compiled factorial(8)");
    check_execution(&hand, 0x36, 40320, 93, "hand-written factorial(8)");
    expect(same_memory(&compiled, &hand), "both executions leave identical memory");
    expect_value(word_at(&compiled, 0x30), 8, "final n");
    expect_value(word_at(&compiled, 0x32), 40320, "final result variable");
    expect_value(word_at(&compiled, 0x34), 9, "final loop variable");
}

/* Compiles changed versions of the source and checks their results. */
static void test_variants(void)
{
    static const struct {
        const char *name, *old, *replacement;
        int result, steps;
    } cases[] = {
        { "factorial(5)", "n = 8", "n = 5", 120, 57 },
        { "factorial(1)", "n = 8", "n = 1", 1, 9 },
        { "factorial(0)", "n = 8", "n = 0", 1, 9 },
        { "addition", "result * i", "result + i", 36, 93 },
        { "subtraction wraps to 16 bits", "result * i", "result - i", 65502, 93 },
        { "return a different variable", "return result", "return i", 9, 93 },
        { "loop start 511", "i = 2", "i = 511", 1, 9 },
        { "maximum initial value", "n = 8, result = 1", "n = 1, result = 65535", 65535, 9 }
    };
    static const char *const separate_declarations =
        "unsigned short total(void) {\n"
        "    unsigned short sum = 0;\n"
        "    unsigned short k = 1, limit = 4;\n"
        "    for (k = 1; k <= limit; k++)\n"
        "        sum = sum + k;\n"
        "    return sum;\n"
        "}\n";
    static const char *const two_variables =
        "unsigned short difference(void) {\n"
        "    unsigned short i, limit = 3;\n"
        "    for (i = 1; i <= limit; i++)\n"
        "        limit = limit - i;\n"
        "    return limit;\n"
        "}\n";
    static const char *const distinct_loop_names =
        "unsigned short advance(void) {\n"
        "    unsigned short i = 0, limit = 3, scratch;\n"
        "    for (scratch = 2; i <= limit; i++)\n"
        "        scratch = scratch + i;\n"
        "    return scratch;\n"
        "}\n";
    char source[1024];
    Memory memory;
    unsigned i;
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int changed = change_source(cases[i].old, cases[i].replacement, source, sizeof source);
        expect(changed, "variant source prepared");
        if (changed && compile_image(source, &memory, cases[i].name))
            check_execution(&memory, 0x36, cases[i].result, cases[i].steps, cases[i].name);
    }
    if (compile_image(separate_declarations, &memory, "separate declarations and different variable order"))
        check_execution(&memory, 0x36, 10, 57, "sum from 1 through 4");
    if (compile_image(two_variables, &memory, "two variables"))
        check_execution(&memory, 0x34, 0, 33, "return slot follows two variables");
    if (compile_image(distinct_loop_names, &memory, "independent loop variable names"))
        check_execution(&memory, 0x36, 8, 57, "initializer and increment use their own variables");
}

/* Checks that rejected sources report the right line. */
static void test_errors(void)
{
    static const struct {
        const char *name, *old, *replacement;
        int line;
    } cases[] = {
        { "undeclared body name", "result * i", "missing * i", 4 },
        { "undeclared destination", "result = result * i", "missing = result * i", 4 },
        { "undeclared loop initializer", "i = 2", "missing = 2", 3 },
        { "undeclared condition name", "i <= n", "i <= missing", 3 },
        { "undeclared increment name", "i++", "missing++", 3 },
        { "undeclared return name", "return result", "return missing", 5 },
        { "duplicate name", "result = 1", "n = 1", 2 },
        { "four variables", "i;", "i, extra;", 2 },
        { "while loop", "for", "while", 3 },
        { "division", "result * i", "result / i", 4 },
        { "missing declaration semicolon", "i;", "i", 3 },
        { "missing body semicolon", "result * i;", "result * i", 5 },
        { "loop start 512", "i = 2", "i = 512", 3 },
        { "initial value too large", "n = 8", "n = 65536", 2 },
        { "huge number", "n = 8", "n = 999999999999999999999999999999", 2 },
        { "negative initial value", "n = 8", "n = -1", 2 },
        { "hexadecimal constant", "n = 8", "n = 0x08", 2 },
        { "number suffix", "n = 8", "n = 8u", 2 },
        { "long variable name", "n = 8", "abcdefghijklmnop = 8", 2 },
        { "long function name", "factorial", "abcdefghijklmnop", 1 },
        { "reserved variable name", "n = 8", "int = 8", 2 },
        { "unsupported comparison", "i <= n", "i < n", 3 },
        { "unsupported decrement", "i++", "i--", 3 },
        { "loop braces", "result = result * i;", "{ result = result * i; }", 4 },
        { "source comments", "unsigned short n", "/* variables */ unsigned short n", 2 },
        { "function arguments", "(void)", "(unsigned short n)", 1 },
        { "extra text", "}\n", "}\nextra\n", 7 },
        { "missing return", "    return result;\n", "", 5 },
        { "missing closing brace", "}\n", "", 6 }
    };
    char source[1024], assembly[ASM_CAP];
    unsigned i;
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int changed = change_source(cases[i].old, cases[i].replacement, source, sizeof source);
        expect(changed, "invalid source prepared");
        if (changed) {
            assembly[0] = 'X';
            expect_value(compile(source, "FACT 8! ", assembly, ASM_CAP), cases[i].line, cases[i].name);
            expect(assembly[0] == '\0', "invalid input leaves empty output");
        }
    }
    expect_value(compile("", "", assembly, ASM_CAP), 1, "empty source");
    expect_value(compile("\n\n", "", assembly, ASM_CAP), 3, "blank source line number");
}

/* Guard bytes detect writes outside the advertised output capacity. */
static void test_output_bounds(void)
{
    char expected[ASM_CAP], guarded[ASM_CAP + 2];
    int lengths[5], length, index, i;
    if (compile(FACT_C, "FACT 8! ", expected, ASM_CAP) != 0) {
        expect(0, "buffer reference compiles");
        return;
    }
    length = str_len(expected);
    lengths[0] = 1;
    lengths[1] = 10;
    lengths[2] = length;
    lengths[3] = length + 1;
    lengths[4] = ASM_CAP;
    for (index = 0; index < 5; index++) {
        int capacity = lengths[index];
        int line, untouched = 1;
        for (i = 0; i < ASM_CAP + 2; i++)
            guarded[i] = 'X';
        line = compile(FACT_C, "FACT 8! ", guarded + 1, capacity);
        if (capacity <= length) {
            expect(line > 0, "short buffer is rejected");
            expect(guarded[1] == '\0', "short buffer leaves empty output");
            if (capacity <= 10)
                expect_value(line, 1, "small buffer error belongs to opening assembly group");
        } else {
            expect_value(line, 0, "sufficient buffer is accepted");
            expect(str_eq(guarded + 1, expected), "output includes the terminating NUL");
        }
        for (i = capacity + 1; i < ASM_CAP + 2; i++)
            if (guarded[i] != 'X')
                untouched = 0;
        expect(guarded[0] == 'X' && untouched, "output stays within capacity");
    }
    guarded[0] = 'X';
    expect_value(compile(FACT_C, "", guarded, 0), 1, "zero capacity");
    expect(guarded[0] == 'X', "zero capacity writes nothing");
    expect_value(compile(FACT_C, "", guarded, -1), 1, "negative capacity");
    expect(guarded[0] == 'X', "negative capacity writes nothing");
    expect_value(compile(FACT_C, "", 0, ASM_CAP), 1, "null output");
}

/* Checks source layout variations and tag handling. */
static void test_text_and_tags(void)
{
    char source[1024], assembly[ASM_CAP];
    Memory memory;
    int from, to = 0, i, line;
    for (from = 0; FACT_C[from] != '\0'; from++) {
        if (FACT_C[from] == '\n')
            source[to++] = '\r';
        source[to++] = FACT_C[from] == ' ' ? '\t' : FACT_C[from];
    }
    source[to] = '\0';
    if (compile_image(source, &memory, "tabs and Windows line endings"))
        check_execution(&memory, 0x36, 40320, 93, "whitespace preserves execution");
    expect(change_source("factorial", "abcdefghijklmno", source, sizeof source), "15-character name prepared");
    expect_value(compile(source, "", assembly, ASM_CAP), 0, "15-character function name");
    expect_value(compile(FACT_C, "123456789", assembly, ASM_CAP), 1, "tag exceeds eight bytes");
    expect_value(compile(FACT_C, "bad\"tag", assembly, ASM_CAP), 1, "tag cannot close assembly quotes");
    expect_value(compile(FACT_C, "bad\ntag", assembly, ASM_CAP), 1, "tag cannot insert assembly lines");
    line = compile(FACT_C, "A;B", assembly, ASM_CAP);
    expect_value(line, 0, "short tag with semicolon");
    if (line == 0) {
        line = assemble(assembly, &memory, &CPU_LAYOUT);
        expect_value(line, 0, "tag assembles literally");
        if (line == 0) {
            expect(memory.byte[0x38] == 'A' && memory.byte[0x39] == ';' && memory.byte[0x3A] == 'B',
                   "semicolon remains part of tag");
            for (i = 0x3B; i < 0x40; i++)
                expect_value(memory.byte[i], 0, "unused tag bytes stay zero");
        }
    }
    expect_value(compile(FACT_C, "", assembly, ASM_CAP), 0, "empty tag");
    expect_value(compile(0, "", assembly, ASM_CAP), 1, "null source");
    expect_value(compile(FACT_C, 0, assembly, ASM_CAP), 1, "null tag");
}

/* Runs all compiler tests and returns 1 if any failed. */
int main(void)
{
    test_factorial();
    test_variants();
    test_errors();
    test_output_bounds();
    test_text_and_tags();
    printf("%d compiler checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
