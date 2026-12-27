// Bytecode format: one u32 per instruction, opcode in the low byte, a signed 24-bit operand above.
#pragma once

#include "base/base.h"

enum opcode : u8 {
    OP_RET,    // return the top of the stack (0 when empty)
    OP_PUSH,   // operand
    OP_PUSH32, // next word
    OP_PUSH64, // next two words, low first
    OP_POP,
    OP_DUP,
    OP_LDL,    // local[operand]
    OP_STL,
    OP_LDV,    // effect / zone variable
    OP_STV,
    OP_FIELD,  // context field
    OP_PROP,   // reference -> property
    OP_NEG,
    OP_NOT,
    OP_BOOL,   // normalize to 0/1
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,    // rounds down; division by zero yields 0
    OP_MOD,
    OP_EQ,
    OP_NE,
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,
    OP_DICE,   // count -> dice with `operand` sides
    OP_DADD,   // dice + dice
    OP_DNEG,
    OP_TYPE,   // dice, damage type -> typed dice
    OP_JMP,    // relative to the next instruction
    OP_JZ,     // pops
    OP_JNZ,
    OP_AND,    // short circuit: if top is false jump and keep it, else pop
    OP_OR,
    OP_LIST,   // pop `operand` values into a new list
    OP_LEN,
    OP_AT,     // list, index -> element (0 out of range)
    OP_HAS,    // value, list -> bool
    OP_CALL,   // builtin: operand = id << 8 | argc
    OP_HOST,   // host function: operand = id << 8 | argc
    OP_FN,     // script function: operand = definition id
    OP_LNEW,   // list -> empty list with the same capacity
    OP_LADD,   // list, value -> list with the value appended in place
    OP_VS,     // the next save is about effects [operand >> 12, operand & 0xFFF) of the code's header
    OP_COUNT_
};

constexpr u32 VM_STACK = 48;
constexpr u32 VM_LOCALS = 32;

[[nodiscard]] static inline u32 ins_make(enum opcode op, i32 operand) PURE_FN
{
    return (u32)op | (u32)operand << 8;
}
[[nodiscard]] static inline enum opcode ins_op(u32 ins) PURE_FN { return (enum opcode)(ins & 0xFF); }
[[nodiscard]] static inline i32 ins_arg(u32 ins) PURE_FN { return (i32)ins >> 8; }
