#include "cmd.h"

#define LOCATE_PLACES 8

typedef struct Place  Place;
typedef struct Locate Locate;

// Where the host binds a binding.
struct Place {
	SKDIRBind      kind;
	SKDUint32      number;
	SKDBool        sampler;
	SKDGenLocation location;
};

// The places a locator gives and how many times the generator asked for each.
struct Locate {
	Place     places[LOCATE_PLACES];
	SKDLength asked[LOCATE_PLACES];
	SKDLength count;
	SKDBool   compute; // whether every request came from a compute entry point
};

static const SKDString LOCATE_TARGETS[] = {
	SKD_STRING_INIT("glsl"), SKD_STRING_INIT("spirv"), SKD_STRING_INIT("air"),
	SKD_STRING_INIT("dxil")
};

// The bindings of 'every', none where the target would put it. Constant(0) is first and the sampler
// of texture(0) last, to leave either out.
static const Place LOCATE_EVERY[] = {
	{ SKD_IR_BIND_CONSTANT, 0, false, { 0, 5 } },
	{ SKD_IR_BIND_CONSTANT, 1, false, { 0, 6 } },
	{ SKD_IR_BIND_STORAGE,  0, false, { 2, 7 } },
	{ SKD_IR_BIND_STORAGE,  1, false, { 2, 8 } },
	{ SKD_IR_BIND_TEXTURE,  0, false, { 1, 3 } },
	{ SKD_IR_BIND_TEXTURE,  1, false, { 1, 4 } },
	{ SKD_IR_BIND_IMAGE,    0, false, { 1, 9 } },
	{ SKD_IR_BIND_TEXTURE,  0, true,  { 3, 7 } }
};

static const Place LOCATE_JOINED[] = {
	{ SKD_IR_BIND_STORAGE, 0, false, { 4, 2 } },
	{ SKD_IR_BIND_TEXTURE, 0, false, { 1, 2 } },
	{ SKD_IR_BIND_SAMPLER, 0, false, { 3, 5 } }
};

// GLSL has no spaces, so only the index of each place of 'every' is in its declaration.
static const SKDString LOCATE_GLSL[] = {
	SKD_STRING_INIT("layout(std140, binding = 5) uniform Constant_0 {"),
	SKD_STRING_INIT("layout(std140, binding = 6) uniform Constant_1 {"),
	SKD_STRING_INIT("layout(std430, binding = 7) buffer Storage_0 {"),
	SKD_STRING_INIT("layout(std430, binding = 8) buffer Storage_1 {"),
	SKD_STRING_INIT("layout(binding = 3) uniform sampler2D texture_0;"),
	SKD_STRING_INIT("layout(binding = 4) uniform sampler2D texture_1;"),
	SKD_STRING_INIT("layout(binding = 9) uniform writeonly image2D image_0;")
};

static void locate_init(Locate* locate, const Place* places, SKDLength count) {
	skd_memory_fill(locate, 0, sizeof *locate);
	skd_memory_copy(locate->places, places, count * sizeof *places);
	locate->count = count;
	locate->compute = true;
}

// Give the place of the binding and count the request, or reject a binding with no place.
static SKDBool locate_place(void* udata, const SKDGenBindingInfo* info, SKDGenLocation* location) {
	Locate* const locate = (Locate*)udata;
	locate->compute = locate->compute && info->stage == SKD_IR_STAGE_COMPUTE;
	for (SKDLength i = 0; i < locate->count; i++) {
		const Place* const place = &locate->places[i];
		if (place->kind == (SKDIRBind)info->binding.kind && place->number == info->binding.number
		 && place->sampler == info->sampler)
		{
			locate->asked[i]++;
			*location = place->location;
			return true;
		}
	}
	return false;
}

static SKDGenOptions locate_options(Locate* locate) {
	SKDGenOptions options = skd_gen_default_options();
	options.locator.kind = SKD_GEN_LOCATOR_KIND_CALLBACK;
	options.locator.as.callback = skd_agg(SKDGenLocateCallback){ locate_place, locate };
	return options;
}

// Whether 'target' declares the binding of 'place'. Only AIR and DXIL bind the sampler of a sampled
// texture apart, and DXIL only declares the samplers it samples with, which 'every' and 'joined'
// don't: they only fetch.
static SKDBool locate_declared(SKDString target, const Place* place) {
	if (skd_string_equal(target, SKD_STRING("dxil"))) {
		return !place->sampler && place->kind != SKD_IR_BIND_SAMPLER;
	}
	return !place->sampler || skd_string_equal(target, SKD_STRING("air"));
}

// Each place the target declares is asked for once, and no other.
static SKDBool locate_asked(Suite* suite, const Locate* locate, SKDString target) {
	for (SKDLength i = 0; i < locate->count; i++) {
		const Place* const place = &locate->places[i];
		const SKDLength want = locate_declared(target, place) ? 1 : 0;
		if (locate->asked[i] != want) {
			return suite_fail(suite, "{} asked for {}{}({}) {} times, not {}", target,
				place->sampler ? SKD_STRING("the sampler of ") : SKD_STRING(""),
				skd_ir_bind_row(place->kind)->name, (SKDUint64)place->number, locate->asked[i], want);
		}
	}
	return locate->compute || suite_fail(suite, "{} asked for a stage other than compute", target);
}

static SKDUint32 locate_word(SKDString code, SKDLength at) {
	SKDUint32 word = 0;
	skd_memory_copy(&word, skd_slice_data(code) + at * sizeof word, sizeof word);
	return word;
}

// The descriptor set and binding of each resource of the SPIR-V are a different place of 'locate',
// and every place but a sampler of a sampled texture has a resource.
static SKDBool locate_spirv(Suite* suite, const Locate* locate, SKDString code) {
	SKDUint32 ids[LOCATE_PLACES];
	SKDGenLocation found[LOCATE_PLACES];
	SKDBool used[LOCATE_PLACES] = { false };
	SKDLength count = 0;
	SKDLength want = 0;
	const SKDLength words = skd_string_length(code) / sizeof(SKDUint32);
	// Each OpDecorate (71) with Binding (33) or DescriptorSet (34) gives half of a location.
	for (SKDLength at = 5, size = 1; size != 0 && at < words; at += size) {
		const SKDUint32 head = locate_word(code, at);
		size = head >> 16;
		const SKDUint32 decoration = (head & 0xffffu) == 71 && size == 4 && at + size <= words
			? locate_word(code, at + 2)
			: 0;
		if (decoration != 33 && decoration != 34) {
			continue;
		}
		const SKDUint32 id = locate_word(code, at + 1);
		SKDLength i = 0;
		while (i < count && ids[i] != id) {
			i++;
		}
		if (i == LOCATE_PLACES) {
			return suite_fail(suite, "the SPIR-V has more than {} resources", i);
		} else if (i == count) {
			ids[count++] = id;
			found[i] = skd_agg(SKDGenLocation){ ~0u, ~0u };
		}
		if (decoration == 33) {
			found[i].index = locate_word(code, at + 3);
		} else {
			found[i].space = locate_word(code, at + 3);
		}
	}
	for (SKDLength i = 0; i < count; i++) {
		SKDLength j = 0;
		while (j < locate->count && (locate->places[j].sampler
		    || locate->places[j].location.space != found[i].space
		    || locate->places[j].location.index != found[i].index))
		{
			j++;
		}
		if (j == locate->count || used[j]) {
			return suite_fail(suite, "a SPIR-V resource is in set {} binding {}, not in a place",
				(SKDUint64)found[i].space, (SKDUint64)found[i].index);
		}
		used[j] = true;
	}
	for (SKDLength i = 0; i < locate->count; i++) {
		want += locate->places[i].sampler ? 0 : 1;
	}
	return count == want || suite_fail(suite, "the SPIR-V has {} resources, not {}", count, want);
}

static SKDBool locate_glsl(Suite* suite, SKDString code) {
	SKDLength at = 0;
	for (SKDLength n = SKD_COUNTOF(LOCATE_GLSL), i = 0; i < n; i++) {
		if (!skd_string_find(code, LOCATE_GLSL[i], &at)) {
			return suite_fail(suite, "the GLSL has no '{}'", LOCATE_GLSL[i]);
		}
	}
	return true;
}

// Generate 'entry' with its bindings in 'places', and check the requests and where the SPIR-V and
// GLSL put them. AIR and DXIL are only generated.
static SKDBool locate_entry(Suite* suite, const SKDIRModule* module, SKDString target,
                            SKDString entry, const Place* places, SKDLength count)
{
	Locate locate;
	SKDString code;
	locate_init(&locate, places, count);
	const SKDGenOptions options = locate_options(&locate);
	return (suite_generate(suite, module, target, entry, &options, &code) == SKD_STATUS_OK
	     || suite_fail(suite, "{} for {} failed with its bindings placed", target, entry))
	    && locate_asked(suite, &locate, target)
	    && (!skd_string_equal(target, SKD_STRING("spirv")) || locate_spirv(suite, &locate, code))
	    && (!skd_string_equal(target, SKD_STRING("glsl")) || locate_glsl(suite, code));
}

// Generating 'entry' with 'options' fails with 'message'.
static SKDBool locate_rejected(Suite* suite, const SKDIRModule* module, SKDString target,
                               SKDString entry, const SKDGenOptions* options, SKDString message)
{
	SKDString code;
	suite_clear_diagnostics(suite);
	const SKDBool ok = suite_generate(suite, module, target, entry, options, &code) != SKD_STATUS_OK
	                && suite_reported(suite, message);
	if (ok) {
		suite_clear_diagnostics(suite);
	}
	return ok || suite_fail(suite, "{} for {}: wanted '{}'", target, entry, message);
}

static SKDBool locate_test(Suite* suite) {
	static const SKDString PATH = SKD_STRING_INIT("cases/spirv-bindings.bento");
	static const SKDString EVERY = SKD_STRING_INIT("every");
	static const SKDString JOINED = SKD_STRING_INIT("joined");
	const SKDLength n_every = SKD_COUNTOF(LOCATE_EVERY);
	const SKDLength n_joined = SKD_COUNTOF(LOCATE_JOINED);
	SuiteModules modules;
	Locate locate;
	SKDGenOptions options;
	suite_modules_init(&modules, &suite->host.context);
	const SKDIRModule* const module = &modules.linked;
	SKDBool ok = suite_load(suite, &modules, PATH) == SKD_STATUS_OK
	          && locate_entry(suite, module, LOCATE_TARGETS[0], EVERY, LOCATE_EVERY, n_every);
	// 'joined' is for Vulkan only, not GLSL, which has no samplers apart from textures.
	for (SKDLength n = SKD_COUNTOF(LOCATE_TARGETS), i = 1; ok && i < n; i++) {
		ok = locate_entry(suite, module, LOCATE_TARGETS[i], EVERY, LOCATE_EVERY, n_every)
		  && locate_entry(suite, module, LOCATE_TARGETS[i], JOINED, LOCATE_JOINED, n_joined);
	}
	for (SKDLength n = SKD_COUNTOF(LOCATE_TARGETS), i = 0; ok && i < n; i++) {
		locate_init(&locate, LOCATE_EVERY + 1, n_every - 1);
		options = locate_options(&locate);
		ok = locate_rejected(suite, module, LOCATE_TARGETS[i], EVERY, &options,
			SKD_STRING("the host has no location for constant(0)"));
	}
	if (ok) {
		locate_init(&locate, LOCATE_EVERY, n_every - 1);
		options = locate_options(&locate);
		ok = locate_rejected(suite, module, SKD_STRING("air"), EVERY, &options,
			SKD_STRING("the host has no location for the sampler of texture(0)"));
	}
	if (ok) {
		locate_init(&locate, LOCATE_JOINED, n_joined);
		locate.places[0].location.space = 256;
		options = locate_options(&locate);
		ok = locate_rejected(suite, module, SKD_STRING("dxil"), JOINED, &options,
			SKD_STRING("register spaces in 0..<256, not 256"));
	}
	if (ok) {
		options = skd_gen_default_options();
		options.locator.kind = SKD_GEN_LOCATOR_KIND_FUNCTION;
		options.locator.as.function = SKD_STRING("place");
		ok = locate_rejected(suite, module, SKD_STRING("spirv"), EVERY, &options,
			SKD_STRING("placing bindings with a function of the module is not implemented"));
	}
	suite_modules_fini(&modules);
	return ok;
}

const Cmd CMD_LOCATE = { SKD_STRING_INIT("locate"), locate_test };
