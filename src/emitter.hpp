#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "ast.hpp"

enum class PhysicalRegister : std::uint8_t {
    Rax = 0, Rcx = 1, Rdx = 2, Rbx = 3, Rsp = 4, Rbp = 5, Rsi = 6, Rdi = 7,
    R8 = 8, R9 = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

struct DataFixup {
    std::size_t displacementOffset;
    std::size_t dataOffset;
};

struct StackVariable {
    std::int32_t offset;
    bool isArray;
};

enum class Condition : std::uint8_t {
    Equal = 0x94,
    NotEqual = 0x95,
    Less = 0x9C,
    GreaterOrEqual = 0x9D,
    LessOrEqual = 0x9E,
    Greater = 0x9F,
};

class Emitter {
public:
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint8_t> data;
    std::vector<DataFixup> fixups;

    std::unordered_map<std::string, StackVariable> stackVariables;

    std::size_t stackSize = 0;

    std::size_t addString(const std::string& text);
    std::int32_t reserveStackVariable(std::size_t byteCount);

    void patchJump(std::size_t placeholderOffset);

    std::size_t emitConditionalJump(Condition condition, bool invert);
    std::size_t emitJump();

    void emitByte(uint8_t value);
    void emitUnsigned32(std::uint32_t value);
    void emitMoveImmediate(PhysicalRegister destination, std::int32_t value);
    void emitMoveRegister(PhysicalRegister destination, PhysicalRegister source);
    void emitStatement(const Statement& statement);
    void emitSyscall();
    void emitLoadAddress(PhysicalRegister destination, std::size_t dataOffset);
    void emitSubtractImmediate(PhysicalRegister destination, std::int32_t value);
    void emitPush(PhysicalRegister source);
    void emitPop(PhysicalRegister destination);
    void emitAddRegisters(PhysicalRegister destination, PhysicalRegister source);
    void emitSubtractRegisters(PhysicalRegister destination, PhysicalRegister source);

    void emitCompareRegisters(PhysicalRegister left, PhysicalRegister right);
    void emitCompareImmediate(PhysicalRegister target, std::int32_t value);
    void emitSetCondition(Condition condition, PhysicalRegister destination);
    void emitZeroExtendedByte(PhysicalRegister destination);

    void emitStoreToStack(PhysicalRegister source, std::int32_t offset);
    void emitLoadFromStack(PhysicalRegister destination, std::int32_t offset);
    void emitLoadStackAddress(PhysicalRegister destination, std::int32_t offset);

    void emitPrologue();
    std::vector<std::uint8_t> finish() const;
};