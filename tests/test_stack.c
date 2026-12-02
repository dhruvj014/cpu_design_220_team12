/* test_stack.c - Tests recursive factorial, stack frames, and stack and heap access limits.
   CPU tests load fixed machine words independently of the assembler;
   a separate check compares rec.inc with the same reference image. Owner: Mokshit */
#include <stdio.h>
#include "assembler.h"
#include "cpu.h"
#include "cpu_layout.h"
#include "util.h"

static const Layout REC_LAYOUT = {
    0x00, 0x40, 0x40, 0x40, 0x00, 0x00, NO_ADDR, 0x40, 0x100, 0x00
};
static const Layout HEAP_LAYOUT = {
    0x00, 0x30, 0x30, 0x40, 0x40, 0x100, 0x30, 0x40, 0x100, 0x00
};
static const char *const REC_ASM =
#include "rec.inc"
;

/* Fixed expected instruction words keep these tests independent of the assembler. */
static const u16 REC_WORDS[28] = {
    0x1205, 0xAFFE, 0x33C0, 0x800C, 0xAFC2, 0x0000, 0xAFFE,
    0x3DC0, 0xAFFE, 0x4DC0, 0x2386, 0x1402, 0xB050, 0xF02C,
    0xA27F, 0xAFFE, 0x33C0, 0x800C, 0xAFC2, 0x2586, 0x6288,
    0xC02E, 0x1201, 0x3380, 0x4F80, 0x2DC2, 0xAFC4, 0x9000
};

typedef struct {
    Cpu cpu;
    Memory memory;
} Snapshot;

static int checks = 0;
static int failures = 0;

/* Reports the case and failed property without stopping the remaining tests. */
static void expect(int condition, const char *name, const char *property)
{
    checks++;
    if (!condition) {
        failures++;
        printf("FAIL: %s: %s\n", name, property);
    }
}

/* Includes actual and expected values in numeric failure reports. */
static void expect_value(unsigned long actual, unsigned long expected,
                         const char *name, const char *property)
{
    checks++;
    if (actual != expected) {
        failures++;
        printf("FAIL: %s: %s: got %lu, expected %lu\n", name, property, actual, expected);
    }
}

/* Checks a word directly so a broken memory-read helper cannot hide a bad write. */
static void expect_word(const Memory *memory, u16 address, u16 expected, const char *name)
{
    u16 actual = (u16)((memory->byte[address] << 8) | memory->byte[address + 1]);
    checks++;
    if (actual != expected) {
        failures++;
        printf("FAIL: %s: memory[0x%02X]: got 0x%04X, expected 0x%04X\n",
               name, (unsigned)address, (unsigned)actual, (unsigned)expected);
    }
}

/* Saves registers, flags, layout and memory for comparison after a fault. */
static void take_snapshot(Snapshot *snapshot, const Cpu *cpu, const Memory *memory)
{
    int i;
    for (i = 0; i < NUM_REGS; i++)
        snapshot->cpu.r[i] = cpu->r[i];
    snapshot->cpu.pc = cpu->pc;
    snapshot->cpu.ir = cpu->ir;
    snapshot->cpu.z = cpu->z;
    snapshot->cpu.c = cpu->c;
    snapshot->cpu.layout = cpu->layout;
    for (i = 0; i < MEM_SIZE; i++)
        snapshot->memory.byte[i] = memory->byte[i];
}

/* Compares observable state, excluding structure padding and step diagnostics. */
static int state_unchanged(const Snapshot *snapshot, const Cpu *cpu, const Memory *memory)
{
    int i;
    for (i = 0; i < NUM_REGS; i++)
        if (snapshot->cpu.r[i] != cpu->r[i])
            return 0;
    if (snapshot->cpu.pc != cpu->pc || snapshot->cpu.ir != cpu->ir ||
        snapshot->cpu.z != cpu->z || snapshot->cpu.c != cpu->c ||
        snapshot->cpu.layout != cpu->layout)
        return 0;
    for (i = 0; i < MEM_SIZE; i++)
        if (snapshot->memory.byte[i] != memory->byte[i])
            return 0;
    return 1;
}

/* Loads reference words directly, keeping CPU execution independent of assembly. */
static void load_words(Memory *memory, const u16 *words, int count)
{
    int i;
    mem_clear(memory);
    for (i = 0; i < count; i++) {
        memory->byte[2 * i] = (u8)(words[i] >> 8);
        memory->byte[2 * i + 1] = (u8)(words[i] & 0xFF);
    }
}

/* Checks all five frames after the deepest call stores its local result. */
static void check_deepest_frames(const Cpu *cpu, const Memory *memory)
{
    static const u16 frames[5][4] = {
        { 5, 0x0008, 0x0000, 0 },
        { 4, 0x0024, 0x00F8, 0 },
        { 3, 0x0024, 0x00F0, 0 },
        { 2, 0x0024, 0x00E8, 0 },
        { 1, 0x0024, 0x00E0, 1 }
    };
    int frame, slot;
    expect_value(cpu->r[REG_FP], 0xD8, "rec(5)", "deepest FP");
    expect_value(cpu->r[REG_SP], 0xD8, "rec(5)", "deepest SP");
    for (frame = 0; frame < 5; frame++)
        for (slot = 0; slot < 4; slot++)
            expect_word(memory, (u16)(0xFE - frame * 8 - slot * 2),
                        frames[frame][slot], "rec(5) frames");
}

/* Checks recursive results, stack positions at calls and returns, and stack overflow. */
static void test_recursion(u16 first_word, const char *name, int expected_steps,
                           u16 expected_result, u16 expected_lowest, int overflow)
{
    static const int call_steps[5] = { 4, 16, 28, 40, 52 };
    static const u16 call_sp[5] = { 0xFC, 0xF4, 0xEC, 0xE4, 0xDC };
    static const int return_steps[5] = { 66, 75, 84, 93, 102 };
    static const u16 return_sp[5] = { 0xDE, 0xE6, 0xEE, 0xF6, 0xFE };
    static const u16 return_values[5] = { 1, 2, 6, 24, 120 };
    Memory memory;
    Cpu cpu;
    StepInfo info;
    Snapshot before;
    CpuStatus status = CPU_OK;
    int steps = 0, calls = 0, returns = 0, frame_checks = 0;
    int detailed = first_word == 0x1205;
    u16 lowest = REC_LAYOUT.stack_top;

    load_words(&memory, REC_WORDS, 28);
    memory.byte[0] = (u8)(first_word >> 8);
    memory.byte[1] = (u8)(first_word & 0xFF);
    if (cpu_reset(&cpu, &REC_LAYOUT) != 0) {
        expect(0, name, "reset rejected recursion layout");
        return;
    }
    while (status == CPU_OK && steps < MAX_STEPS) {
        take_snapshot(&before, &cpu, &memory);
        status = cpu_step(&cpu, &memory, &info);
        steps++;
        if (cpu.r[REG_SP] < lowest)
            lowest = cpu.r[REG_SP];
        if (status == CPU_FAULT) {
            expect(state_unchanged(&before, &cpu, &memory), name, "fault preserves all state");
            break;
        }
        if (detailed && (info.ir >> 12) == OP_CALL) {
            if (calls < 5) {
                expect_value(steps, call_steps[calls], name, "CALL step");
                expect_value(cpu.r[REG_SP], call_sp[calls], name, "SP after CALL");
            }
            calls++;
        }
        if (detailed && (info.ir >> 12) == OP_RET) {
            if (returns < 5) {
                expect_value(steps, return_steps[returns], name, "RET step");
                expect_value(cpu.r[REG_SP], return_sp[returns], name, "SP after RET");
                expect_value(cpu.r[1], return_values[returns], name, "result after RET");
            }
            returns++;
        }
        if (detailed && info.addr == 0x2E && cpu.r[REG_FP] == 0xD8) {
            check_deepest_frames(&cpu, &memory);
            frame_checks++;
        }
    }
    expect_value(steps, expected_steps, name, "step count");
    expect_value(lowest, expected_lowest, name, "lowest SP");
    if (overflow) {
        expect(status == CPU_FAULT, name, "stack overflow must fault");
        expect(info.fault != 0 && str_eq(info.fault, FAULT_OVERFLOW), name, "overflow message");
        expect_value(cpu.r[REG_SP], 0x40, name, "SP at overflow");
    } else {
        expect(status == CPU_HALT, name, "program halts");
        expect_value(cpu.r[1], expected_result, name, "final result");
        expect_value(cpu.r[REG_FP], 0, name, "restored FP");
        expect_value(cpu.r[REG_SP], 0x100, name, "restored SP");
    }
    if (detailed) {
        expect_value(calls, 5, name, "CALL count");
        expect_value(returns, 5, name, "RET count");
        expect_value(frame_checks, 1, name, "deepest frame checked exactly once");
    }
}

typedef struct {
    const char *name;
    const Layout *layout;
    u16 heap_top;
    u16 words[9];
    int word_count;
    const char *fault;          /* Null means the program must halt successfully. */
    int steps;
    u16 sp;
} StackCase;

/* Checks invalid stack operations, heap collisions, and permitted stores. */
static void test_stack_cases(void)
{
    static const StackCase cases[] = {
        { "self-call overflow", &CPU_LAYOUT, 0, { 0x8000 }, 1, FAULT_OVERFLOW, 97, 0x40 },
        { "SP below limit", &CPU_LAYOUT, 0, { 0x1E3E }, 1, FAULT_OVERFLOW, 1, 0x100 },
        { "odd SP", &CPU_LAYOUT, 0, { 0x1EFF }, 1, FAULT_SP_ODD, 1, 0x100 },
        { "empty RET", &CPU_LAYOUT, 0, { 0x9000 }, 1, FAULT_UNDERFLOW, 1, 0x100 },
        { "SP above top", &CPU_LAYOUT, 0, { 0xAFC2 }, 1, FAULT_UNDERFLOW, 1, 0x100 },
        { "odd return address", &CPU_LAYOUT, 0, { 0xAFFE, 0x1201, 0x33C0, 0x9000 },
          4, FAULT_RETURN, 4, 0xFE },
        { "live stack store", &CPU_LAYOUT, 0, { 0xAFFE, 0x31C0, 0x0000 }, 3, 0, 3, 0xFE },
        { "stack meets heap", &HEAP_LAYOUT, 0xF0,
          { 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE, 0xAFFE },
          9, FAULT_STACK_HEAP, 9, 0xF0 },
        { "heap meets stack", &HEAP_LAYOUT, 0x40, { 0xAFFE, 0x1300, 0x3230 },
          3, FAULT_HEAP_STACK, 3, 0xFE },
        { "heap below range", &HEAP_LAYOUT, 0x40, { 0x123E, 0x3230 },
          2, FAULT_HEAP_RANGE, 2, 0x100 },
        { "unallocated heap store", &HEAP_LAYOUT, 0x40, { 0x1280, 0x3040 },
          2, FAULT_STORE_REGION, 2, 0x100 },
        { "allocated heap store", &HEAP_LAYOUT, 0x40, { 0x124A, 0x3230, 0x1440, 0x3288, 0x0000 },
          5, 0, 5, 0x100 }
    };
    unsigned index;
    for (index = 0; index < sizeof cases / sizeof cases[0]; index++) {
        const StackCase *test = &cases[index];
        Memory memory;
        Cpu cpu;
        StepInfo info;
        Snapshot before;
        CpuStatus status = CPU_OK;
        int steps = 0;

        load_words(&memory, test->words, test->word_count);
        if (test->layout->heap_ptr_addr != NO_ADDR) {
            memory.byte[0x30] = (u8)(test->heap_top >> 8);
            memory.byte[0x31] = (u8)(test->heap_top & 0xFF);
        }
        /* A nonzero sentinel proves that the permitted zero store really occurred. */
        if (test->fault == 0 && test->layout == &CPU_LAYOUT) {
            memory.byte[0xFE] = 0xA5;
            memory.byte[0xFF] = 0x5A;
        }
        if (cpu_reset(&cpu, test->layout) != 0) {
            expect(0, test->name, "reset rejected layout");
            continue;
        }
        while (status == CPU_OK && steps < MAX_STEPS) {
            take_snapshot(&before, &cpu, &memory);
            status = cpu_step(&cpu, &memory, &info);
            steps++;
            if (status == CPU_FAULT)
                expect(state_unchanged(&before, &cpu, &memory), test->name, "fault preserves all state");
        }
        expect_value(steps, test->steps, test->name, "step count");
        expect_value(cpu.r[REG_SP], test->sp, test->name, "final SP");
        if (test->fault != 0) {
            expect(status == CPU_FAULT, test->name, "instruction must fault");
            expect(info.fault != 0 && str_eq(info.fault, test->fault), test->name, "fault message");
        } else {
            expect(status == CPU_HALT, test->name, "program halts");
            if (test->layout == &HEAP_LAYOUT) {
                expect_word(&memory, 0x30, 0x4A, test->name);
                expect_word(&memory, 0x48, 0x4A, test->name);
            } else {
                expect_word(&memory, 0xFE, 0, test->name);
            }
        }
    }
}

/* Compares every byte, including zero-filled memory beyond the 28 instructions. */
static void test_rec_assembly(void)
{
    Memory assembled, reference;
    int line, i, same = 1;
    load_words(&reference, REC_WORDS, 28);
    line = assemble(REC_ASM, &assembled, &REC_LAYOUT);
    expect_value(line, 0, "rec.inc", "assembly error line");
    if (line != 0)
        return;
    for (i = 0; i < 28; i++)
        expect_word(&assembled, (u16)(2 * i), REC_WORDS[i], "rec.inc");
    for (i = 0; i < MEM_SIZE; i++)
        if (assembled.byte[i] != reference.byte[i])
            same = 0;
    expect(same, "rec.inc", "all 256 bytes match the reference image");
}

/* Returns failure if any conformance check fails. */
int main(void)
{
    test_recursion(0x1205, "rec(5)", 104, 120, 0xD8, 0);
    test_recursion(0x1201, "rec(1)", 20, 1, 0xF8, 0);
    test_recursion(0x1208, "rec(8)", 167, 40320, 0xC0, 0);
    test_recursion(0x1264, "rec(100)", 290, 0, 0x40, 1);
    test_stack_cases();
    test_rec_assembly();
    printf("%d stack checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
