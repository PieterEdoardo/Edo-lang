#include "emitter.hpp"

#include <optional>
#include <unordered_map>

#include "ast.hpp"
#include "token.hpp"

namespace {
    std::optional<PhysicalRegister> registerFromName(const std::string& name) {
        static const std::unordered_map<std::string, PhysicalRegister> registers = {
            {"rax", PhysicalRegister::Rax},
            {"rcx", PhysicalRegister::Rcx},
            {"rdx", PhysicalRegister::Rdx},
            {"rbx", PhysicalRegister::Rbx},
            {"rsp", PhysicalRegister::Rsp},
            {"rbp", PhysicalRegister::Rbp},
            {"rsi", PhysicalRegister::Rsi},
            {"rdi", PhysicalRegister::Rdi},
            {"r8",  PhysicalRegister::R8},
            {"r9",  PhysicalRegister::R9},
            {"r10", PhysicalRegister::R10},
            {"r11", PhysicalRegister::R11},
            {"r12", PhysicalRegister::R12},
            {"r13", PhysicalRegister::R13},
            {"r14", PhysicalRegister::R14},
            {"r15", PhysicalRegister::R15},
        };
        const auto found = registers.find(name);
        if (found == registers.end()) return std::nullopt;
        return found->second;
    }

    void generateExpression(Emitter& emitter, const Expression& expression, const PhysicalRegister destination) {
        if (const auto* number = std::get_if<NumberExpression>(&expression)) {
            emitter.emitMoveImmediate(destination, number->value);
            return;
        }

        if (const auto* text = std::get_if<StringExpression>(&expression)) {
            const std::size_t dataOffset = emitter.addString(text->value);
            emitter.emitLoadAddress(destination, dataOffset);
            return;
        }

        if (const auto* identifier = std::get_if<IdentifierExpression>(&expression)) {
            if (const std::optional<PhysicalRegister> source = registerFromName(identifier->name)) {
                if (*source != destination) {
                    emitter.emitMoveRegister(destination, *source);
                }
                return;
            }

            const auto stackFound = emitter.stackVariables.find(identifier->name);
            if (stackFound != emitter.stackVariables.end()) {
                if (stackFound->second.isArray) {
                    emitter.emitLoadStackAddress(destination, stackFound->second.offset);
                } else {
                    emitter.emitLoadFromStack(destination, stackFound->second.offset);
                }
                return;
            }

            throw std::runtime_error("Unknown identifier: " + identifier->name);
        }

        if (const auto* binary = std::get_if<BinaryExpression>(&expression)) {
            constexpr auto primaryScratch = PhysicalRegister::R11;
            const PhysicalRegister rightOperandRegister = (destination == primaryScratch) ? PhysicalRegister::R10 : primaryScratch;

            generateExpression(emitter, *binary->right, rightOperandRegister);
            emitter.emitPush(rightOperandRegister);

            generateExpression(emitter, *binary->left, destination);

            emitter.emitPop(rightOperandRegister);

            if (binary->operatorSymbol == "+") {
                emitter.emitAddRegisters(destination, rightOperandRegister);
            } else if (binary->operatorSymbol == "-") {
                emitter.emitSubtractRegisters(destination, rightOperandRegister);
            } else {
                static const std::unordered_map<std::string, Condition> conditions = {
                    {"==", Condition::Equal},
                    {"!=", Condition::NotEqual},
                    {"<", Condition::Less},
                    {">=", Condition::GreaterOrEqual},
                    {"<=", Condition::LessOrEqual},
                    {">", Condition::Greater},
                };

                const auto found = conditions.find(binary->operatorSymbol);
                if (found == conditions.end()) {
                    throw std::runtime_error("Operator not implemented yet: " + binary->operatorSymbol);
                }

                emitter.emitCompareRegisters(destination, rightOperandRegister);
                emitter.emitSetCondition(found->second, destination);
                emitter.emitZeroExtendedByte(destination);
            }
            return;
        }
        throw std::runtime_error("Unsupported expression for now.");
    }

    void emitAssignment(Emitter& emitter, const AssignmentStatement& assignment) {
        const auto* target = std::get_if<IdentifierExpression>(assignment.target.get());
        if (!target) {
            throw std::runtime_error("assignment target must be a plain identifier for now");
        }

        const std::optional<PhysicalRegister> destination = registerFromName(target->name);
        if (!destination) {
            throw std::runtime_error("Unknown register: " + target->name);
        }

        generateExpression(emitter, *assignment.value, *destination);
    }

    Condition invertCondition(const Condition& condition) {
        switch (condition) {
            case Condition::Equal:          return Condition::NotEqual;
            case Condition::NotEqual:       return Condition::Equal;
            case Condition::Less:           return Condition::GreaterOrEqual;
            case Condition::GreaterOrEqual: return Condition::Less;
            case Condition::LessOrEqual:  return Condition::Greater;
            case Condition::Greater:        return Condition::LessOrEqual;
        }
        throw std::runtime_error("Unknown condition");
    }

}

void Emitter::emitStatement(const Statement& statement) {
    if (std::get_if<SyscallStatement>(&statement)) {
        emitSyscall();
        return;
    }

    if (const auto* assignment = std::get_if<AssignmentStatement>(&statement)) {
        emitAssignment(*this, *assignment);
        return;
    }

    if (const auto* declaration = std::get_if<VariableDeclaration>(&statement)) {
        std::size_t elementCount = 1;
        if (declaration->arraySize) {
            const auto* sizeNumber = std::get_if<NumberExpression>(declaration->arraySize.get());
            if (!sizeNumber) {
                throw std::runtime_error("Array size must be a constant number for now");
            }
            elementCount = static_cast<std::size_t>(sizeNumber->value);
        }

        const std::size_t totalBytes = elementCount * declaration->type.byteSize;
        const std::int32_t offset = reserveStackVariable(totalBytes);
        const bool isArray = declaration->arraySize != nullptr;
        stackVariables[declaration->identifier] = StackVariable{.offset = offset, .isArray = isArray};
        emitSubtractImmediate(PhysicalRegister::Rsp, static_cast<std::int32_t>(totalBytes));

        if (declaration->initializer) {
            generateExpression(*this, *declaration->initializer, PhysicalRegister::R11);
            emitStoreToStack(PhysicalRegister::R11, offset);
        }
        return;
    }

    if (const auto* ifStatement = std::get_if<IfStatement>(&statement)) {
        static const std::unordered_map<std::string, Condition> conditions = {
            {"==", Condition::Equal},
            {"!=", Condition::NotEqual},
            {"<", Condition::Less},
            {">=", Condition::GreaterOrEqual},
            {"<=", Condition::LessOrEqual},
            {"==", Condition::Equal},
        };

        std::size_t skipThenJump;

        const auto* comparison = std::get_if<BinaryExpression>(ifStatement->condition.get());
        const auto conditionFound = comparison ? conditions.find(comparison->operatorSymbol) : conditions.end();

        if (comparison && conditionFound != conditions.end()) {
            // Compare then jump
            generateExpression(*this, *comparison->right, PhysicalRegister::R10);
            emitPush(PhysicalRegister::R10);
            generateExpression(*this, *comparison->left, PhysicalRegister::R11);
            emitPop(PhysicalRegister::R10);
            emitCompareRegisters(PhysicalRegister::R11, PhysicalRegister::R10);
            skipThenJump = emitConditionalJump(conditionFound->second, true);
        } else {
            // Emit compare, test against zero
            generateExpression(*this, *ifStatement->condition, PhysicalRegister::R11);
            emitCompareImmediate(PhysicalRegister::R11, 0);
            skipThenJump = emitConditionalJump(Condition::NotEqual, true);
        }

        for (const auto& bodyStatement : ifStatement->thenBranch->statements) {
            emitStatement(*bodyStatement);
        }

        // If there is an else-statement
        if (ifStatement->elseBranch) {
            const std::size_t skipElseJump = emitJump();
            patchJump(skipThenJump);
            emitStatement(*ifStatement->elseBranch);
            patchJump(skipElseJump);
        } else {
            patchJump(skipThenJump);
        }
        return;
    }

    if (const auto* block = std::get_if<BlockStatement>(&statement)) {
        for (const auto& innerStatement : block->statements) {
            emitStatement(*innerStatement);
        }
        return;
    }

    throw std::runtime_error("Code generation not implemented for this statement yet");
}

void Emitter::emitByte(const uint8_t value) {
    bytes.push_back(value);
}

void Emitter::emitUnsigned32(const uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        emitByte(static_cast<uint8_t>((value >> shift) & 0xFF));
    }
}

void Emitter::emitMoveImmediate(const PhysicalRegister destination, const std::int32_t value) {
    const auto registerNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | (registerNumber >> 3));
    emitByte(0xC7);
    emitByte(0xC0  | (registerNumber & 0b111));
    emitUnsigned32(static_cast<std::uint32_t>(value));
}

void Emitter::emitMoveRegister(const PhysicalRegister destination, const PhysicalRegister source) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    const auto sourceNumber = static_cast<std::uint8_t>(source);
    emitByte(0x48 | ((sourceNumber >> 3) << 2) | destinationNumber >> 3);
    emitByte(0x89);
    emitByte(0xC0  | (sourceNumber & 0b111) << 3 | (destinationNumber & 0b111));

}

void Emitter::emitSyscall() {
    emitByte(0x0F);
    emitByte(0x05);
}

void Emitter::emitLoadAddress(PhysicalRegister destination, const std::size_t dataOffset) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | ((destinationNumber >> 3) << 2));
    emitByte(0x8D);
    emitByte(0b00000101 | ((destinationNumber & 0b111) << 3));
    fixups.push_back(DataFixup{
        .displacementOffset = bytes.size(),
        .dataOffset = dataOffset
    });
    emitUnsigned32(0);
}

void Emitter::emitSubtractImmediate(PhysicalRegister destination, const std::int32_t value) {
    const auto registerNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | (registerNumber >> 3));
    emitByte(0x81);
    emitByte(0xE8 | (registerNumber & 0b111));
    emitUnsigned32(static_cast<std::uint32_t>(value));
}

void Emitter::emitPush(PhysicalRegister source) {
    const auto registerNumber = static_cast<std::uint8_t>(source);
    if (registerNumber >= 8) {
        emitByte(0x41);
    }
    emitByte(0x50 | (registerNumber & 0b111));
}

void Emitter::emitPop(PhysicalRegister destination) {
    const auto registerNumber = static_cast<std::uint8_t>(destination);
    if (registerNumber >= 8) {
        emitByte(0x41);
    }
    emitByte(0x58 | (registerNumber & 0b111));
}

void Emitter::emitAddRegisters(PhysicalRegister destination, PhysicalRegister source) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    const auto sourceNumber = static_cast<std::uint8_t>(source);
    emitByte(0x48 | ((sourceNumber >> 3) << 2) | (destinationNumber >> 3));
    emitByte(0x01);
    emitByte(0xC0 | ((sourceNumber & 0b111) << 3) | (destinationNumber & 0b111));
}

void Emitter::emitSubtractRegisters(PhysicalRegister destination, PhysicalRegister source) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    const auto sourceNumber = static_cast<std::uint8_t>(source);
    emitByte(0x48 | ((sourceNumber >> 3) << 2) | (destinationNumber >> 3));
    emitByte(0x29);
    emitByte(0xC0 | ((sourceNumber & 0b111) << 3) | (destinationNumber & 0b111));
}

void Emitter::emitCompareRegisters(PhysicalRegister left, PhysicalRegister right) {
    const auto leftNumber = static_cast<std::uint8_t>(left);
    const auto rightNumber = static_cast<std::uint8_t>(right);
    emitByte(0x48 | ((rightNumber >> 3) << 2) | (leftNumber >> 3));
    emitByte(0x39);
    emitByte(0xC0 | ((rightNumber & 0b111) << 3) | (leftNumber & 0b111));
}

void Emitter::emitCompareImmediate(PhysicalRegister target, std::int32_t value) {
    const auto targetNumber = static_cast<std::uint8_t>(target);
    emitByte(0x48 | (targetNumber >> 3));
    emitByte(0x81);
    emitByte(0xF8 | (targetNumber & 0b111)); // mod=11, reg=111 (/7, the "cmp" selector), rm=target
    emitUnsigned32(static_cast<std::uint32_t>(value));
}

void Emitter::emitSetCondition(Condition condition, PhysicalRegister destination) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x40 | (destinationNumber >> 3));
    emitByte(0x0F);
    emitByte(static_cast<std::uint8_t>(condition));
    emitByte(0xC0 | ((destinationNumber & 0b111) << 3) | (destinationNumber & 0b111));
}

void Emitter::emitZeroExtendedByte(PhysicalRegister destination) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | ((destinationNumber >> 3) << 2) | (destinationNumber >> 3));  // REX.W + R + B, same register both roles
    emitByte(0x0F);
    emitByte(0xB6);
    emitByte(0xC0 | ((destinationNumber & 0b111) << 3) | (destinationNumber & 0b111));
}


void Emitter::emitStoreToStack(PhysicalRegister source, const std::int32_t offset) {
    const auto sourceNumber = static_cast<std::uint8_t>(source);
    emitByte(0x48 | ((sourceNumber >> 3) << 2));
    emitByte(0x89);
    emitByte(0x80 | ((sourceNumber & 0b111) << 3) | 0b101);
    emitUnsigned32(static_cast<std::uint32_t>(-offset));
}

void Emitter::emitLoadFromStack(PhysicalRegister destination, const std::int32_t offset) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | ((destinationNumber >> 3) << 2));
    emitByte(0x8B);
    emitByte(0x80 | ((destinationNumber & 0b111) << 3) | 0b101);
    emitUnsigned32(static_cast<std::uint32_t>(-offset));
}

void Emitter::emitLoadStackAddress(PhysicalRegister destination, const std::int32_t offset) {
    const auto destinationNumber = static_cast<std::uint8_t>(destination);
    emitByte(0x48 | ((destinationNumber >> 3) << 2));
    emitByte(0x8D);
    emitByte(0x80 | ((destinationNumber & 0b111) << 3) | 0b101);
    emitUnsigned32(static_cast<std::uint32_t>(-offset));
}

std::size_t Emitter::addString(const std::string &text) {
    const std::size_t offset = data.size();
    for (const char character : text) {
        data.push_back(static_cast<std::uint8_t>(character));
    }
    data.push_back(0);
    return offset;
}

void Emitter::emitPrologue() {
    emitMoveRegister(PhysicalRegister::Rbp, PhysicalRegister::Rsp);
}

std::int32_t Emitter::reserveStackVariable(const std::size_t byteCount) {
    stackSize += byteCount;
    return static_cast<std::int32_t>(stackSize);
}


std::size_t Emitter::emitConditionalJump(const Condition condition, const bool invert) {
    const Condition actual = invert ? invertCondition(condition) : condition;
    const std::uint8_t jccByte = (static_cast<std::uint8_t>(actual) & 0x0F) | 0x80;

    emitByte(0x0F);
    emitByte(jccByte);
    const std::size_t placeholderOffset = bytes.size();
    emitUnsigned32(0);
    return placeholderOffset;
}

std::size_t Emitter::emitJump() {
    emitByte(0xE9);
    const std::size_t placeholderOffset = bytes.size();
    emitUnsigned32(0);
    return placeholderOffset;
}

void Emitter::patchJump(const std::size_t placeholderOffset) {
    const auto displacement = static_cast<std::int32_t>(bytes.size() - (placeholderOffset + 4));
    for (int index = 0; index < 4; ++index) {
        bytes[placeholderOffset + index] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(displacement) >> (index * 8)) & 0xFF);
    }
}

std::vector<std::uint8_t> Emitter::finish() const {
    std::vector<std::uint8_t> image = bytes;
    const std::size_t codeSize = bytes.size();

    for (const DataFixup& fixup : fixups) {
        const std::size_t instructionEnd = fixup.displacementOffset + 4;
        const auto displacement = static_cast<std::int32_t>(static_cast<std::int64_t>(codeSize + fixup.dataOffset) - static_cast<std::int64_t>(instructionEnd));

        for (int index = 0; index < 4; index++) {
            image[fixup.displacementOffset + index] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(displacement) >> (index * 8)) & 0xFF);
        }
    }

    image.insert(image.end(), data.begin(), data.end());
    return image;
}



