#include "skd_gen.h"
#include "skd_context.h"
#include "skd_stream.h"
#include "skd_ir.h"

typedef struct SKDTT SKDTT;

enum SKDTTOp {
#define SKD(name, number) SKD_TT_OP_##name = number,
#include "tab/tt_op.inl"
};
typedef enum SKDTTOp SKDTTOp;

enum SKDTTRegister {
	SKD_TT_ZERO = 0,
	SKD_TT_RA   = 1
};

struct SKDTT {
	SKDGenerator base;
};

#define skd_tt_fail(tt, ...) skd_fail((tt)->base.ctx, SKD_STATUS_GEN, __VA_ARGS__)

static void skd_tt_emit(SKDTT* tt, SKDUint32 word) {
	skd_stream_write_u32(tt->base.stream, word);
}

static void skd_tt_emit_i(SKDTT* tt, SKDTTOp opcode, SKDUint32 rd, SKDUint32 funct3, SKDUint32 rs1,
                          SKDUint32 imm)
{
	skd_tt_emit(tt, (imm & 0xfff) << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | opcode);
}

static void skd_tt_inst(SKDTT* tt, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	switch (opcode) {
	case SKD_IR_NOP: break;
	case SKD_IR_RETURN:
		if (skd_slice_length(skd_ir_operands(inst)) != 0) {
			skd_tt_fail(tt, "TT does not support return values");
		}
		// The caller supplies the return address in ra.
		skd_tt_emit_i(tt, SKD_TT_OP_JALR, SKD_TT_ZERO, 0, SKD_TT_RA, 0);
		break;
	default: skd_tt_fail(tt, "TT does not support '{}'", SKD_IR_OPCODES[opcode].name);
	}
}

static void skd_tt_execute(SKDStack* stack, void* udata) {
	(void)stack;
	SKDTT* const tt = (SKDTT*)udata;
	skd_generator_find_entry(&tt->base, SKD_STRING("TT"), SKD_STATUS_GEN);
	const SKDIRBlock* const body = skd_ir_body(tt->base.entry);
	for skd_slice_each(const SKDIRSlot, slot, body->insts) {
		skd_tt_inst(tt, slot->inst);
	}
}

SKDStatus skd_gen_tt(SKDGenerator base) {
	SKDTT tt;
	return skd_gen_execute(&tt.base, sizeof tt, base, skd_tt_execute);
}
