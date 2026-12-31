// Fixed fields of RV32IM instructions. Unused fields are zero.
// SKD(name, opcode, funct3, funct7)
#ifndef SKD
#define SKD(...)
#endif

SKD(LUI,  0x37, 0, 0)
SKD(JALR, 0x67, 0, 0)
SKD(LW,   0x03, 2, 0)
SKD(SW,   0x23, 2, 0)
SKD(ADDI, 0x13, 0, 0)
SKD(SLLI, 0x13, 1, 0)
SKD(XORI, 0x13, 4, 0)
SKD(SRLI, 0x13, 5, 0)
SKD(SRAI, 0x13, 5, 0x20)
SKD(ORI,  0x13, 6, 0)
SKD(ANDI, 0x13, 7, 0)
SKD(ADD,  0x33, 0, 0)
SKD(SUB,  0x33, 0, 0x20)
SKD(SLL,  0x33, 1, 0)
SKD(XOR,  0x33, 4, 0)
SKD(SRL,  0x33, 5, 0)
SKD(SRA,  0x33, 5, 0x20)
SKD(OR,   0x33, 6, 0)
SKD(AND,  0x33, 7, 0)
SKD(MUL,  0x33, 0, 1)
SKD(DIV,  0x33, 4, 1)
SKD(DIVU, 0x33, 5, 1)
SKD(REM,  0x33, 6, 1)
SKD(REMU, 0x33, 7, 1)

#undef SKD
