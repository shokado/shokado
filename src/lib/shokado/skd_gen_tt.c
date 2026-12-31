#include "skd_gen.h"
#include "skd_context.h"
#include "skd_stream.h"
#include "skd_type.h"
#include "skd_ir.h"

typedef struct SKDTT      SKDTT;
typedef struct SKDTTValue SKDTTValue;

enum SKDTTOp {
#define SKD(name, opcode, funct3, funct7) \
	SKD_TT_OP_##name = (opcode) | (funct3) << 12 | (funct7) << 25,
#include "tab/tt_op.inl"
};
typedef enum SKDTTOp SKDTTOp;

enum SKDTTRegister {
	SKD_TT_ZERO = 0,
	SKD_TT_RA   = 1,
	SKD_TT_A0   = 10,
	SKD_TT_T5   = 30,
	SKD_TT_T6   = 31
};

struct SKDTTValue {
	const SKDIRInst* last;
	SKDUint32        reg;
	SKDUint32        offset;
};

struct SKDTT {
	SKDGenerator       base;
	SKDVec(SKDTTValue) values;
	SKDUint32          available;
	SKDUint32          literals[2];
};

#define skd_tt_fail(tt, ...) skd_fail((tt)->base.ctx, SKD_STATUS_GEN, __VA_ARGS__)

static void skd_tt_emit(SKDTT* tt, SKDUint32 word) {
	skd_stream_write_u32(tt->base.stream, word);
}

static void skd_tt_emit_r(SKDTT* tt, SKDTTOp op, SKDUint32 rd, SKDUint32 rs1, SKDUint32 rs2) {
	skd_tt_emit(tt, op | rd << 7 | rs1 << 15 | rs2 << 20);
}

static void skd_tt_emit_i(SKDTT* tt, SKDTTOp op, SKDUint32 rd, SKDUint32 rs1, SKDUint32 imm) {
	skd_tt_emit(tt, op | rd << 7 | rs1 << 15 | (imm & 0xfff) << 20);
}

static void skd_tt_emit_s(SKDTT* tt, SKDTTOp op, SKDUint32 rs1, SKDUint32 rs2, SKDUint32 imm) {
	skd_tt_emit(tt, op | (imm & 31) << 7 | rs1 << 15 | rs2 << 20 | (imm & 0xfe0) << 20);
}

static SKDUint32 skd_tt_imm(SKDTT* tt, SKDUint32 rd, SKDUint32 imm) {
	if (!imm) {
		return SKD_TT_ZERO;
	}
	// Only this function writes t5 and t6. Zero denotes an unused scratch register.
	if (tt->literals[rd - SKD_TT_T5] == imm) {
		return rd;
	}
	tt->literals[rd - SKD_TT_T5] = imm;
	// ADDI sign-extends bit 11, so round the upper part up when that bit is set.
	const SKDUint32 upper = (imm + 0x800u) & 0xfffff000u;
	if (upper) {
		skd_tt_emit(tt, SKD_TT_OP_LUI | rd << 7 | upper);
	}
	if (imm & 0xfff) {
		skd_tt_emit_i(tt, SKD_TT_OP_ADDI, rd, upper ? rd : SKD_TT_ZERO, imm);
	}
	return rd;
}

static void skd_tt_check_word(SKDTT* tt, const SKDType* type) {
	if (!skd_gen_is_word(type) || !skd_type_is_int(type)) {
		skd_tt_fail(tt, "TT requires a 32-bit integer, got '{}'", type);
	}
}

static SKDUint32 skd_tt_alloc(SKDTT* tt, const SKDIRInst* inst) {
	const SKDIRValue result = skd_ir_result(inst);
	skd_tt_check_word(tt, skd_gen_type_of(&tt->base, result));
	if (!tt->available) {
		skd_tt_fail(tt, "TT ran out of temporary registers");
	}
	const SKDUint32 reg = skd_ctz(tt->available);
	if (tt->values[result].last) {
		tt->available &= ~(1u << reg);
	}
	tt->values[result].reg = reg;
	return reg;
}

static SKDUint32 skd_tt_operand(SKDTT* tt, const SKDIRInst* inst, SKDLength index,
                                SKDUint32 scratch)
{
	const SKDIROperand operand = skd_ir_operand(inst, index);
	if (operand.literal) {
		return skd_tt_imm(tt, scratch, operand.word);
	}
	const SKDTTValue* const value = &tt->values[operand.word];
	if (!value->reg) {
		skd_tt_fail(tt, "TT does not support entry point arguments");
	}
	// RV32 reads both operands before writing the destination.
	if (value->last == inst) {
		tt->available |= 1u << value->reg;
	}
	return value->reg;
}

static void skd_tt_binary(SKDTT* tt, const SKDIRInst* inst, SKDTTOp op) {
	const SKDUint32 lhs = skd_tt_operand(tt, inst, 0, SKD_TT_T5);
	const SKDUint32 rhs = skd_tt_operand(tt, inst, 1, SKD_TT_T6);
	skd_tt_emit_r(tt, op, skd_tt_alloc(tt, inst), lhs, rhs);
}

static void skd_tt_alu(SKDTT* tt, const SKDIRInst* inst, SKDTTOp op, SKDTTOp immediate) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDBool swap = skd_ir_is_literal_at(inst, 0) && SKD_IR_OPCODES[opcode].commutes;
	const SKDIROperand rhs = skd_ir_operand(inst, swap ? 0 : 1);
	if (rhs.literal) {
		// RV32 shifts use only the low five bits. Other immediates are sign-extended.
		SKDUint32 imm = rhs.word;
		if (op == SKD_TT_OP_SLL || op == SKD_TT_OP_SRL || op == SKD_TT_OP_SRA) {
			imm &= 31;
		} else if (op == SKD_TT_OP_MUL) {
			if (imm == 0 || (imm & (imm - 1)) != 0) {
				skd_tt_binary(tt, inst, op);
				return;
			}
			imm = skd_ctz(imm);
		} else if (op == SKD_TT_OP_SUB) {
			imm = 0u - imm;
		}
		if (imm + 0x800u <= 0xfffu) {
			const SKDUint32 lhs = skd_tt_operand(tt, inst, swap ? 1 : 0, SKD_TT_T5);
			skd_tt_emit_i(tt, immediate, skd_tt_alloc(tt, inst), lhs, imm);
			return;
		}
	}
	skd_tt_binary(tt, inst, op);
}

// The caller passes the base of storage binding 0 in a0. Fold constant indices into LW and SW.
static void skd_tt_global(SKDTT* tt, const SKDIRInst* inst) {
	const SKDIRGlobal* const global = skd_slice_load(tt->base.module->globals, skd_ir_index(inst, 0));
	if (global->storage != SKD_IR_STORAGE_BOUND || global->binding.kind != SKD_IR_BIND_STORAGE
	    || global->binding.number != 0)
	{
		skd_tt_fail(tt, "TT only supports storage binding 0");
	}
	const SKDType* const type = global->symbol.type;
	skd_tt_check_word(tt, type->kind == SKD_TYPE_KIND_ARRAY ? skd_type_member(type, 0) : type);
	tt->values[skd_ir_result(inst)].reg = SKD_TT_A0;
}

static const SKDTTValue* skd_tt_address(SKDTT* tt, const SKDIRInst* inst) {
	const SKDTTValue* const address = &tt->values[skd_ir_index(inst, 0)];
	if (address->reg != SKD_TT_A0) {
		skd_tt_fail(tt, "TT requires a storage buffer address");
	}
	return address;
}

static void skd_tt_access(SKDTT* tt, const SKDIRInst* inst) {
	const SKDTTValue* const base  = skd_tt_address(tt, inst);
	const SKDIROperand      index = skd_ir_operand(inst, 1);
	if (!index.literal || index.high || index.word > 2047 / 4) {
		skd_tt_fail(tt, "TT requires a constant storage index in 0..511");
	}
	SKDTTValue* const result = &tt->values[skd_ir_result(inst)];
	result->reg    = base->reg;
	result->offset = index.word * 4;
}

static void skd_tt_inst(SKDTT* tt, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	switch (opcode) {
	case SKD_IR_NOP: break;
	case SKD_IR_GLOBAL: skd_tt_global(tt, inst); break;
	case SKD_IR_ACCESS: skd_tt_access(tt, inst); break;
	case SKD_IR_LOAD: {
		const SKDTTValue* const address = skd_tt_address(tt, inst);
		skd_tt_emit_i(tt, SKD_TT_OP_LW, skd_tt_alloc(tt, inst), address->reg, address->offset);
		break;
	}
	case SKD_IR_STORE: {
		const SKDTTValue* const address = skd_tt_address(tt, inst);
		skd_tt_check_word(tt, skd_gen_operand_type(&tt->base, inst, 1));
		const SKDUint32 value = skd_tt_operand(tt, inst, 1, SKD_TT_T5);
		skd_tt_emit_s(tt, SKD_TT_OP_SW, address->reg, value, address->offset);
		break;
	}
	case SKD_IR_IADD: skd_tt_alu(tt, inst, SKD_TT_OP_ADD, SKD_TT_OP_ADDI); break;
	case SKD_IR_ISUB: skd_tt_alu(tt, inst, SKD_TT_OP_SUB, SKD_TT_OP_ADDI); break;
	case SKD_IR_IMUL: skd_tt_alu(tt, inst, SKD_TT_OP_MUL, SKD_TT_OP_SLLI); break;
	case SKD_IR_IDIV: skd_tt_binary(tt, inst, SKD_TT_OP_DIV); break;
	case SKD_IR_UDIV: skd_tt_binary(tt, inst, SKD_TT_OP_DIVU); break;
	case SKD_IR_IREM: skd_tt_binary(tt, inst, SKD_TT_OP_REM); break;
	case SKD_IR_UREM: skd_tt_binary(tt, inst, SKD_TT_OP_REMU); break;
	case SKD_IR_BAND: skd_tt_alu(tt, inst, SKD_TT_OP_AND, SKD_TT_OP_ANDI); break;
	case SKD_IR_BOR: skd_tt_alu(tt, inst, SKD_TT_OP_OR, SKD_TT_OP_ORI); break;
	case SKD_IR_BXOR: skd_tt_alu(tt, inst, SKD_TT_OP_XOR, SKD_TT_OP_XORI); break;
	case SKD_IR_BNOT: {
		const SKDUint32 value = skd_tt_operand(tt, inst, 0, SKD_TT_T5);
		skd_tt_emit_i(tt, SKD_TT_OP_XORI, skd_tt_alloc(tt, inst), value, 0xfff);
		break;
	}
	case SKD_IR_ISHL: skd_tt_alu(tt, inst, SKD_TT_OP_SLL, SKD_TT_OP_SLLI); break;
	case SKD_IR_ISHR: skd_tt_alu(tt, inst, SKD_TT_OP_SRA, SKD_TT_OP_SRAI); break;
	case SKD_IR_USHR: skd_tt_alu(tt, inst, SKD_TT_OP_SRL, SKD_TT_OP_SRLI); break;
	case SKD_IR_RETURN:
		if (skd_slice_length(skd_ir_operands(inst)) != 0) {
			skd_tt_fail(tt, "TT does not support return values");
		}
		// The caller supplies the return address in ra.
		skd_tt_emit_i(tt, SKD_TT_OP_JALR, SKD_TT_ZERO, SKD_TT_RA, 0);
		break;
	default: skd_tt_fail(tt, "TT does not support '{}'", SKD_IR_OPCODES[opcode].name);
	}
}

static void skd_tt_execute(SKDStack* stack, void* udata) {
	(void)stack;
	SKDTT* const tt = (SKDTT*)udata;
	skd_generator_find_entry(&tt->base, SKD_STRING("TT"), SKD_STATUS_GEN);
	tt->base.function = tt->base.entry;
	const SKDIRBlock* const body  = skd_ir_body(tt->base.entry);
	const SKDLength         count = skd_slice_length(tt->base.entry->values);
	tt->values = skd_acquire_scratch_vec(tt->base.ctx, SKDTTValue, count);
	skd_vec_resize(tt->base.ctx, tt->values, count);
	// Leaf kernels use t0..t4 and a1..a7. Reserve a0 for storage and t5..t6 for literals.
	tt->available = (7u << 5) | (127u << 11) | (3u << 28);
	for skd_slice_each(const SKDIRSlot, slot, body->insts) {
		const SKDIRInst* const inst = slot->inst;
		for skd_slice_enumerate(i, skd_ir_operands(inst)) {
			if (!skd_ir_is_literal_at(inst, i)) {
				tt->values[skd_ir_index(inst, i)].last = inst;
			}
		}
	}
	for skd_slice_each(const SKDIRSlot, slot, body->insts) {
		skd_tt_inst(tt, slot->inst);
	}
	skd_release_scratch_vec(tt->base.ctx, tt->values);
}

SKDStatus skd_gen_tt(SKDGenerator base) {
	SKDTT tt;
	return skd_gen_execute(&tt.base, sizeof tt, base, skd_tt_execute);
}
