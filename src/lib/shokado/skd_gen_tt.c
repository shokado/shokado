#include "skd_gen.h"
#include "skd_context.h"

typedef struct SKDTT SKDTT;

struct SKDTT {
	SKDGenerator base;
};

static void skd_tt_execute(SKDStack* stack, void* udata) {
	(void)stack;
	SKDTT* const tt = (SKDTT*)udata;
	skd_fail(tt->base.ctx, SKD_STATUS_GEN, "TT code generation is not implemented");
}

SKDStatus skd_gen_tt(SKDGenerator base) {
	SKDTT tt;
	return skd_gen_execute(&tt.base, sizeof tt, base, skd_tt_execute);
}
