#include "skd_gen.h"
#include "skd_context.h"
#include "skd_stream.h"
#include "skd_table.h"
#include "skd_fmt.h"
#include "skd_type.h"
#include "skd_math.h"
#include "skd_ir.h"

typedef struct SKDWGSLIndex       SKDWGSLIndex;
typedef struct SKDWGSLAccessChain SKDWGSLAccessChain;
typedef struct SKDWGSLFrame       SKDWGSLFrame;
typedef struct SKDWGSLStructKey   SKDWGSLStructKey;
typedef struct SKDWGSLAtomicField SKDWGSLAtomicField;
typedef struct SKDWGSLWrapKey     SKDWGSLWrapKey;
typedef struct SKDWGSLInline      SKDWGSLInline;
typedef struct SKDWGSL            SKDWGSL;

enum SKDWGSLIndexKind {
	SKD_WGSL_INDEX_LITERAL,
	SKD_WGSL_INDEX_VALUE
};

enum SKDWGSLBase {
	SKD_WGSL_BASE_LOCAL,
	SKD_WGSL_BASE_GLOBAL,
	SKD_WGSL_BASE_PARAM
};

enum SKDWGSLStructKind {
	SKD_WGSL_STRUCT_VALUE   = 0,
	SKD_WGSL_STRUCT_STORAGE = 1,
	SKD_WGSL_STRUCT_UNIFORM = 2
};

struct SKDWGSLIndex {
	SKDUint32 kind;
	SKDUint32 value;
};

struct SKDWGSLAccessChain {
	SKDUint32      base_kind;
	SKDUint32      base;
	SKDLength      first;
	SKDLength      count;
	SKDBool        is_atomic;
	SKDUint32      struct_kind;
	SKDBool        wrapped_last;
	const SKDType* result_type;
};

struct SKDWGSLStructKey {
	const SKDType* type;
	SKDUint32      kind;
	SKDString      name;
};

struct SKDWGSLAtomicField {
	const SKDType* type;
	SKDUint32      field;
};

struct SKDWGSLWrapKey {
	const SKDType* elem;
	SKDUint64      stride;
	SKDString      name;
};

struct SKDWGSLFrame {
	const SKDIRFunction* function;
	const SKDIRInst*     loop;
	SKDIRInsts           exits;
	SKDIRInsts           joins;
	SKDLength            arm;
	SKDUint32            depth;
	SKDUint32            fn_id;
	SKDBool              main;
};

struct SKDWGSL {
	SKDGenerator                 base;
	SKDArena*                    text;
	SKDVec(SKDWGSLIndex)         indexes;
	SKDVec(SKDString)            fn_names;
	SKDVec(SKDUint32)            fn_order;
	SKDVec(SKDUint64)            fn_contexts;
	SKDVec(SKDBool)              fn_reached;
	SKDVec(SKDString)            global_names;
	SKDVec(SKDUint8)             global_uses;
	SKDVec(SKDUint8)             global_atomic;
	SKDVec(SKDUint8)             samples;
	SKDVec(SKDWGSLStructKey)     structs;
	SKDVec(SKDWGSLAtomicField)   atomic_fields;
	SKDVec(SKDWGSLWrapKey)       wrappers;
	SKDVec(SKDString)            conv_helpers;
	SKDSet(SKDString)            names;
	SKDMap(SKDString, SKDUint64) prefixes;
	SKDSet(SKDString)            reserved;
	SKDTable                     global_map;
	const SKDIRInst**            inlined;
	SKDUint32*                   stamps;
	SKDLength*                   places;
	SKDUint32                    stamp;
	SKDUint32                    temp_id;
	SKDIRBindCounts              counts;
	SKDBool                      immediates;
	SKDBool                      uses_f16;
	SKDBool                      uses_subgroups;
	SKDBool                      uses_clip_distances;
	SKDBool                      uses_dual_source;
	SKDBool                      uses_primitive_index;
	SKDBool                      needs_mul_ext_u;
	SKDBool                      needs_mul_ext_i;
	SKDBool                      needs_isnan_f16;
	SKDBool                      needs_isinf_f16;
	SKDBool                      needs_entry_in;
	SKDBool                      needs_entry_out;
	SKDBufferStream              buffers[4];
	SKDStream*                   types;
	SKDStream*                   globals;
	SKDStream*                   helpers;
	SKDStream*                   bodies;
};

static const SKDString SKD_WGSL_RESERVED_WORDS = SKD_STRING_INIT(
	"alias break case const const_assert continue continuing default diagnostic discard else "
	"enable false fn for if let loop override requires return struct switch true var while "
	"abstract active alignas alignof as asm asm_fragment async attribute auto await become "
	"binding_array cast catch class co_await co_return co_yield coherent column_major common "
	"compile compile_fragment concept const_cast consteval constexpr constinit crate debugger "
	"decltype delete demote demote_to_helper do dynamic_cast enum explicit export extends "
	"extern external fallthrough filter final finally friend from fxgroup get goto groupshared "
	"highp impl implements import inline instanceof interface layout lowp macro macro_rules "
	"match mediump meta mod module move mut mutable namespace new nil noexcept noinline "
	"nointerpolation noperspective null nullptr of operator package packoffset partition pass "
	"patch pixelfragment precise precision premerge priv protected pub public readonly ref "
	"regardless register reinterpret_cast require resource restrict self set shared sizeof "
	"smooth snorm static static_assert static_cast std subroutine super target template this "
	"thread_local throw trait try type typedef typeid typename typeof union unless unorm "
	"unsafe unsized use using varying virtual volatile wgsl where with writeonly yield "
	"storage uniform workgroup private function read read_write write "
	"bool f16 f32 i32 u32 vec2 vec3 vec4 mat2x2 mat2x3 mat2x4 mat3x2 mat3x3 mat3x4 mat4x2 "
	"mat4x3 mat4x4 array atomic ptr sampler sampler_comparison texture_1d texture_2d "
	"texture_2d_array texture_3d texture_cube texture_cube_array texture_multisampled_2d "
	"texture_depth_2d texture_depth_2d_array texture_depth_cube texture_depth_cube_array "
	"texture_depth_multisampled_2d texture_storage_1d texture_storage_2d "
	"texture_storage_2d_array texture_storage_3d main EntryIn EntryOut _");

static const SKDString SKD_WGSL_SWIZZLE = SKD_STRING_INIT("xyzw");

static const SKDString SKD_WGSL_FORMATS[SKD_IR_FORMAT_COUNT] = {
	[SKD_IR_FORMAT_RGBA_F32]     = SKD_STRING_INIT("rgba32float"),
	[SKD_IR_FORMAT_RGBA_F16]     = SKD_STRING_INIT("rgba16float"),
	[SKD_IR_FORMAT_R_F32]        = SKD_STRING_INIT("r32float"),
	[SKD_IR_FORMAT_RGBA_UNORM8]  = SKD_STRING_INIT("rgba8unorm"),
	[SKD_IR_FORMAT_RGBA_SNORM8]  = SKD_STRING_INIT("rgba8snorm"),
	[SKD_IR_FORMAT_RG_F32]       = SKD_STRING_INIT("rg32float"),
	[SKD_IR_FORMAT_RG_F16]       = SKD_STRING_INIT("rg16float"),
	[SKD_IR_FORMAT_R11G11B10]    = SKD_STRING_INIT("rg11b10ufloat"),
	[SKD_IR_FORMAT_R_F16]        = SKD_STRING_INIT("r16float"),
	[SKD_IR_FORMAT_RGBA_UNORM16] = SKD_STRING_INIT("rgba16unorm"),
	[SKD_IR_FORMAT_RGB10A2]      = SKD_STRING_INIT("rgb10a2unorm"),
	[SKD_IR_FORMAT_RG_UNORM16]   = SKD_STRING_INIT("rg16unorm"),
	[SKD_IR_FORMAT_RG_UNORM8]    = SKD_STRING_INIT("rg8unorm"),
	[SKD_IR_FORMAT_R_UNORM16]    = SKD_STRING_INIT("r16unorm"),
	[SKD_IR_FORMAT_R_UNORM8]     = SKD_STRING_INIT("r8unorm"),
	[SKD_IR_FORMAT_RGBA_SNORM16] = SKD_STRING_INIT("rgba16snorm"),
	[SKD_IR_FORMAT_RG_SNORM16]   = SKD_STRING_INIT("rg16snorm"),
	[SKD_IR_FORMAT_RG_SNORM8]    = SKD_STRING_INIT("rg8snorm"),
	[SKD_IR_FORMAT_R_SNORM16]    = SKD_STRING_INIT("r16snorm"),
	[SKD_IR_FORMAT_R_SNORM8]     = SKD_STRING_INIT("r8snorm"),
	[SKD_IR_FORMAT_RGBA_I32]     = SKD_STRING_INIT("rgba32sint"),
	[SKD_IR_FORMAT_RGBA_I16]     = SKD_STRING_INIT("rgba16sint"),
	[SKD_IR_FORMAT_RGBA_I8]      = SKD_STRING_INIT("rgba8sint"),
	[SKD_IR_FORMAT_R_I32]        = SKD_STRING_INIT("r32sint"),
	[SKD_IR_FORMAT_RG_I32]       = SKD_STRING_INIT("rg32sint"),
	[SKD_IR_FORMAT_RG_I16]       = SKD_STRING_INIT("rg16sint"),
	[SKD_IR_FORMAT_RG_I8]        = SKD_STRING_INIT("rg8sint"),
	[SKD_IR_FORMAT_R_I16]        = SKD_STRING_INIT("r16sint"),
	[SKD_IR_FORMAT_R_I8]         = SKD_STRING_INIT("r8sint"),
	[SKD_IR_FORMAT_RGBA_U32]     = SKD_STRING_INIT("rgba32uint"),
	[SKD_IR_FORMAT_RGBA_U16]     = SKD_STRING_INIT("rgba16uint"),
	[SKD_IR_FORMAT_RGBA_U8]      = SKD_STRING_INIT("rgba8uint"),
	[SKD_IR_FORMAT_R_U32]        = SKD_STRING_INIT("r32uint"),
	[SKD_IR_FORMAT_RGB10A2UI]    = SKD_STRING_INIT("rgb10a2uint"),
	[SKD_IR_FORMAT_RG_U32]       = SKD_STRING_INIT("rg32uint"),
	[SKD_IR_FORMAT_RG_U16]       = SKD_STRING_INIT("rg16uint"),
	[SKD_IR_FORMAT_RG_U8]        = SKD_STRING_INIT("rg8uint"),
	[SKD_IR_FORMAT_R_U16]        = SKD_STRING_INIT("r16uint"),
	[SKD_IR_FORMAT_R_U8]         = SKD_STRING_INIT("r8uint")
};

static const SKDString SKD_WGSL_BUILTINS[] = {
	[SKD_IR_BUILTIN_POSITION]     = SKD_STRING_INIT("position"),
	[SKD_IR_BUILTIN_POINTSIZE]    = SKD_STRING_INIT(""),
	[SKD_IR_BUILTIN_CLIPDISTANCE] = SKD_STRING_INIT("clip_distances"),
	[SKD_IR_BUILTIN_CULLDISTANCE] = SKD_STRING_INIT(""),
	[SKD_IR_BUILTIN_VIEWPORTID]   = SKD_STRING_INIT(""),
	[SKD_IR_BUILTIN_LAYER]        = SKD_STRING_INIT(""),
	[SKD_IR_BUILTIN_DEPTH]        = SKD_STRING_INIT("frag_depth"),
	[SKD_IR_BUILTIN_SAMPLEMASK]   = SKD_STRING_INIT("sample_mask")
};

static const struct {
	SKDString name;
	SKDBool   to_i32;
	SKDBool   subgroup;
	SKDBool   primitive_index;
} SKD_WGSL_CONTEXTS[] = {
	[SKD_IR_CONTEXT_VERTEXID]             = { SKD_STRING_INIT("vertex_index"), true, false, false },
	[SKD_IR_CONTEXT_INSTANCEID]           = { SKD_STRING_INIT("instance_index"), true, false, false },
	[SKD_IR_CONTEXT_BASEVERTEX]           = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_BASEINSTANCE]         = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_DRAWVERTEXID]         = { SKD_STRING_INIT("vertex_index"), true, false, false },
	[SKD_IR_CONTEXT_DRAWINSTANCEID]       = { SKD_STRING_INIT("instance_index"), true, false, false },
	[SKD_IR_CONTEXT_FRAGCOORD]            = { SKD_STRING_INIT("position"), false, false, false },
	[SKD_IR_CONTEXT_FRONTFACING]          = { SKD_STRING_INIT("front_facing"), false, false, false },
	[SKD_IR_CONTEXT_POINTCOORD]           = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_PRIMITIVEID]          = { SKD_STRING_INIT("primitive_index"), true, false, true },
	[SKD_IR_CONTEXT_VIEWPORTID]           = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SAMPLEID]             = { SKD_STRING_INIT("sample_index"), true, false, false },
	[SKD_IR_CONTEXT_SAMPLEMASK]           = { SKD_STRING_INIT("sample_mask"), false, false, false },
	[SKD_IR_CONTEXT_DISPATCHTHREADID]     = {
		SKD_STRING_INIT("global_invocation_id"), false, false, false
	},
	[SKD_IR_CONTEXT_WORKGROUPTHREADID]    = {
		SKD_STRING_INIT("local_invocation_id"), false, false, false
	},
	[SKD_IR_CONTEXT_WORKGROUPTHREADINDEX] = {
		SKD_STRING_INIT("local_invocation_index"), false, false, false
	},
	[SKD_IR_CONTEXT_WORKGROUPID]          = { SKD_STRING_INIT("workgroup_id"), false, false, false },
	[SKD_IR_CONTEXT_WORKGROUPCOUNT]       = {
		SKD_STRING_INIT("num_workgroups"), false, false, false
	},
	[SKD_IR_CONTEXT_WORKGROUPSIZE]        = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_LANEID]               = {
		SKD_STRING_INIT("subgroup_invocation_id"), false, true, false
	},
	[SKD_IR_CONTEXT_SIMDGROUPSIZE]        = { SKD_STRING_INIT("subgroup_size"), false, true, false },
	[SKD_IR_CONTEXT_SIMDGROUPID]          = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPCOUNT]       = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPEQMASK]      = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPGEMASK]      = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPGTMASK]      = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPLEMASK]      = { SKD_STRING_INIT(""), false, false, false },
	[SKD_IR_CONTEXT_SIMDGROUPLTMASK]      = { SKD_STRING_INIT(""), false, false, false }
};

#define skd_wgsl_fail(wgsl, ...) \
	skd_fail((wgsl)->base.ctx, SKD_STATUS_GEN, __VA_ARGS__)

#define skd_wgsl_type_of(wgsl, value) skd_gen_type_of(&(wgsl)->base, (value))
#define skd_wgsl_operand_type(wgsl, inst, index) \
	skd_gen_operand_type(&(wgsl)->base, (inst), (index))
#define skd_wgsl_line(stream, frame, ...) \
	(skd_stream_print_repeat((stream), '\t', (frame)->depth), skd_fmt((stream), __VA_ARGS__))

static SKDString skd_wgsl_lane(SKDUint32 index) {
	return skd_string_slice(SKD_WGSL_SWIZZLE, index, 1);
}

static void skd_wgsl_separate(SKDStream* stream, SKDLength index) {
	skd_stream_print(stream, index != 0 ? SKD_STRING(", ") : SKD_STRING(""));
}

static SKDBool skd_wgsl_is_reserved(const SKDWGSL* wgsl, SKDString name) {
	SKDUint32 found = 0;
	if (skd_string_length(name) == 0) {
		return true;
	}
	if (skd_string_length(name) == 1 && skd_string_at(name, 0) == '_') {
		return true;
	}
	if (skd_string_begins(name, SKD_STRING("__"))) {
		return true;
	}
	return skd_set_find(skd_string, &wgsl->reserved, name, &found);
}

static void skd_wgsl_add_reserved(SKDWGSL* wgsl, SKDString list) {
	SKDContext* const ctx = wgsl->base.ctx;
	const SKDLength n = skd_string_length(list);
	SKDLength start = 0;
	while (start < n) {
		while (start < n && skd_slice_load(list, start) == ' ') {
			start++;
		}
		SKDLength end = start;
		while (end < n && skd_slice_load(list, end) != ' ') {
			end++;
		}
		if (end > start) {
			skd_set_insert(ctx, skd_string, &wgsl->reserved,
				skd_string_slice(list, start, end - start));
		}
		start = end;
	}
}

static void skd_wgsl_print_ident(SKDStream* stream, SKDString name) {
	const SKDLength n = skd_string_length(name);
	SKDUint8 prev = 0;
	for (SKDLength i = 0; i < n; i++) {
		SKDUint8 c = skd_slice_load(name, i);
		if (c == ':' || c == '.' || c == '-' || c == ' ') {
			c = '_';
		} else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
		          || (c >= '0' && c <= '9') || c == '_'))
		{
			c = '_';
		}
		if (c == '_' && prev == '_') {
			continue;
		}
		if (i == 0 && c >= '0' && c <= '9') {
			skd_stream_print_char(stream, 'n');
		}
		skd_stream_print_char(stream, c);
		prev = c;
	}
}

static SKDString skd_wgsl_choose_name(SKDWGSL* wgsl, SKDString base, SKDString suffix) {
	SKDContext* const ctx = wgsl->base.ctx;
	const SKDAllocator* const allocator = &wgsl->text->allocator;
	SKDBufferStream buffer;
	SKDString text;
	SKDStream* const stream = skd_acquire_scratch_stream(ctx, &buffer);
	skd_wgsl_print_ident(stream, base);
	if (skd_string_length(suffix) != 0) {
		skd_stream_print(stream, suffix);
	}
	skd_buffer_stream_result(&buffer, &text);
	if (skd_string_length(text) == 0) {
		text = SKD_STRING("sym");
	}
	SKDString stem = text;
	if (skd_wgsl_is_reserved(wgsl, text) || skd_string_begins(text, SKD_STRING("r"))) {
		SKDBufferStream esc;
		SKDStream* const es = skd_acquire_scratch_stream(ctx, &esc);
		skd_fmt(es, "w_{}", text);
		skd_buffer_stream_result(&esc, &text);
		skd_slice_clone(ctx, &stem, allocator, text);
		skd_release_scratch_stream(ctx, &esc);
	} else {
		skd_slice_clone(ctx, &stem, allocator, text);
	}
	skd_release_scratch_stream(ctx, &buffer);

	SKDUint32 prefix = (SKDUint32)skd_vec_length(wgsl->prefixes.keys);
	if (!skd_map_find(skd_string, &wgsl->prefixes, stem, &prefix)) {
		skd_map_insert(ctx, skd_string, &wgsl->prefixes, stem, (SKDUint64)0);
	}
	for (SKDUint64 attempt = wgsl->prefixes.values[prefix];; attempt++) {
		SKDStream* const s = skd_acquire_scratch_stream(ctx, &buffer);
		SKDString candidate = stem;
		if (attempt != 0) {
			skd_fmt(s, "{}_{}", stem, attempt);
			skd_buffer_stream_result(&buffer, &candidate);
		}
		SKDUint32 found = 0;
		const SKDBool unused = !skd_wgsl_is_reserved(wgsl, candidate)
		                    && !skd_set_find(skd_string, &wgsl->names, candidate, &found);
		SKDString chosen = candidate;
		if (unused && skd_slice_data(candidate) != skd_slice_data(stem)) {
			skd_slice_clone(ctx, &chosen, allocator, candidate);
		}
		skd_release_scratch_stream(ctx, &buffer);
		if (unused) {
			wgsl->prefixes.values[prefix] = attempt + 1;
			skd_set_insert(ctx, skd_string, &wgsl->names, chosen);
			return chosen;
		}
	}
}

static void skd_wgsl_print_field(SKDStream* stream, SKDLength index) {
	skd_fmt(stream, "f_{}", index);
}

static SKDBool skd_wgsl_is_atomic_field(const SKDWGSL* wgsl, const SKDType* type, SKDUint32 field) {
	for skd_vec_each(const SKDWGSLAtomicField, af, wgsl->atomic_fields) {
		if (af->type == type && af->field == field) {
			return true;
		}
	}
	return false;
}

static void skd_wgsl_mark_atomic_field(SKDWGSL* wgsl, const SKDType* type, SKDUint32 field) {
	if (!skd_wgsl_is_atomic_field(wgsl, type, field)) {
		const SKDWGSLAtomicField af = { type, field };
		skd_vec_push(wgsl->base.ctx, wgsl->atomic_fields, af);
	}
}

static SKDBool skd_wgsl_struct_has_atomic(const SKDWGSL* wgsl, const SKDType* type) {
	for (SKDLength n = skd_type_length(type), i = 0; i < n; i++) {
		if (skd_wgsl_is_atomic_field(wgsl, type, (SKDUint32)i)) {
			return true;
		}
		const SKDType* const elem = skd_type_unarray(skd_type_member(type, i));
		if (elem->kind == SKD_TYPE_KIND_STRUCT && skd_wgsl_struct_has_atomic(wgsl, elem)) {
			return true;
		}
	}
	return false;
}

static SKDBool skd_wgsl_type_has_bool(const SKDType* type) {
	const SKDType* const base = skd_type_unarray(type);
	if (base->kind == SKD_TYPE_KIND_SCALAR || base->kind == SKD_TYPE_KIND_VECTOR) {
		return skd_type_scalar_of(base).kind == SKD_SCALAR_KIND_BOOL;
	}
	if (base->kind == SKD_TYPE_KIND_STRUCT) {
		for (SKDLength n = skd_type_length(base), i = 0; i < n; i++) {
			if (skd_wgsl_type_has_bool(skd_type_member(base, i))) {
				return true;
			}
		}
	}
	return false;
}

static SKDUint64 skd_wgsl_uniform_stride(const SKDType* arr) {
	const SKDUint64 raw = skd_layout_stride(arr);
	return SKD_ALIGN(raw, 16);
}

static SKDBool skd_wgsl_is_array_like(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_TABLE;
}

static SKDUint64 skd_wgsl_pow2_align(SKDUint64 a) {
	SKDUint64 p = 1;
	while (p < a) {
		p <<= 1;
	}
	return p;
}

static SKDBool skd_wgsl_needs_wrap(const SKDType* type, SKDUint32 struct_kind) {
	if (struct_kind != SKD_WGSL_STRUCT_UNIFORM || !skd_wgsl_is_array_like(type)) {
		return false;
	}
	const SKDType* const elem = skd_type_elem(type);
	return (skd_layout_stride(type) % 16) != 0 || (elem->size % 16) != 0 || skd_type_is_bool(elem)
	    || (elem->kind == SKD_TYPE_KIND_MATRIX && skd_type_rows(elem) == 2);
}

static SKDBool skd_wgsl_is_uniform_mat2r(const SKDType* type, SKDUint32 kind) {
	return kind == SKD_WGSL_STRUCT_UNIFORM && type->kind == SKD_TYPE_KIND_MATRIX
	    && skd_type_rows(type) == 2;
}

static SKDUint64 skd_wgsl_wgsl_natural_size(const SKDType* type) {
	return type->size;
}

static SKDUint64 skd_wgsl_wgsl_natural_align(const SKDType* type) {
	return skd_type_align(type);
}

static SKDBool skd_wgsl_struct_needs_kind(const SKDWGSL* wgsl, const SKDType* type, SKDUint32 kind)
{
	if (kind == SKD_WGSL_STRUCT_VALUE) {
		return true;
	}
	if (kind == SKD_WGSL_STRUCT_STORAGE) {
		if (skd_wgsl_type_has_bool(type) || skd_wgsl_struct_has_atomic(wgsl, type)) {
			return true;
		}
	} else {
		if (skd_wgsl_type_has_bool(type)) {
			return true;
		}
	}
	SKDUint64 nat_off = 0;
	SKDUint64 max_align = 1;
	for (SKDLength n = skd_type_length(type), i = 0; i < n; i++) {
		const SKDType* const member = skd_type_member(type, i);
		if (skd_wgsl_needs_wrap(member, kind) || skd_wgsl_is_uniform_mat2r(member, kind)) {
			return true;
		}
		const SKDType* const base = skd_type_unarray(member);
		if (base->kind == SKD_TYPE_KIND_STRUCT
		 && skd_wgsl_struct_needs_kind(wgsl, base, kind))
		{
			return true;
		}
		const SKDUint64 ma = skd_wgsl_wgsl_natural_align(member);
		const SKDUint64 aligned = ma > 0 ? SKD_ALIGN(nat_off, ma) : nat_off;
		if (aligned != skd_layout_offset(type, i)) {
			return true;
		}
		if (ma > max_align) {
			max_align = ma;
		}
		nat_off = aligned + skd_wgsl_wgsl_natural_size(member);
	}
	if (SKD_ALIGN(nat_off, max_align) != type->size) {
		return true;
	}
	return false;
}

static void skd_wgsl_check_scalar(SKDWGSL* wgsl, SKDScalarType scalar) {
	if (scalar.kind == SKD_SCALAR_KIND_FLOAT && scalar.bits == 16) {
		wgsl->uses_f16 = true;
		return;
	}
	if (scalar.bits != 32) {
		skd_wgsl_fail(wgsl, "WGSL does not support {}-bit scalar type", (SKDUint64)scalar.bits);
	}
}

static void skd_wgsl_print_scalar(SKDWGSL* wgsl, SKDStream* stream, SKDScalarType scalar,
                                  SKDBool host_bool)
{
	skd_wgsl_check_scalar(wgsl, scalar);
	if (scalar.kind == SKD_SCALAR_KIND_BOOL) {
		skd_stream_print(stream, host_bool ? SKD_STRING("u32") : SKD_STRING("bool"));
	} else if (scalar.kind == SKD_SCALAR_KIND_SINT) {
		skd_stream_print(stream, SKD_STRING("i32"));
	} else if (scalar.kind == SKD_SCALAR_KIND_UINT) {
		skd_stream_print(stream, SKD_STRING("u32"));
	} else if (scalar.bits == 16) {
		skd_stream_print(stream, SKD_STRING("f16"));
	} else {
		skd_stream_print(stream, SKD_STRING("f32"));
	}
}

static SKDString skd_wgsl_ensure_struct(SKDWGSL* wgsl, const SKDType* type, SKDUint32 kind);
static SKDString skd_wgsl_ensure_wrapper(SKDWGSL* wgsl, const SKDType* elem, SKDUint64 stride);
static void skd_wgsl_type(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type, SKDUint32 kind);

static void skd_wgsl_array_type(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type,
                                SKDUint32 kind)
{
	const SKDType* const elem = skd_type_elem(type);
	const SKDLength len = skd_type_length(type);
	skd_stream_print(stream, SKD_STRING("array<"));
	if (skd_wgsl_needs_wrap(type, kind)) {
		const SKDUint64 stride = skd_wgsl_uniform_stride(type);
		skd_stream_print(stream, skd_wgsl_ensure_wrapper(wgsl, elem, stride));
	} else {
		skd_wgsl_type(wgsl, stream, elem, kind);
	}
	if (len != 0) {
		skd_fmt(stream, ", {}", len);
	}
	skd_stream_print_char(stream, '>');
}

static void skd_wgsl_type(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type, SKDUint32 kind) {
	const SKDBool host = kind != SKD_WGSL_STRUCT_VALUE;
	if (type->kind == SKD_TYPE_KIND_SCALAR) {
		skd_wgsl_print_scalar(wgsl, stream, skd_type_scalar_of(type), host);
	} else if (type->kind == SKD_TYPE_KIND_VECTOR) {
		skd_fmt(stream, "vec{}<", skd_type_lanes(type));
		skd_wgsl_print_scalar(wgsl, stream, skd_type_scalar_of(type), host);
		skd_stream_print_char(stream, '>');
	} else if (type->kind == SKD_TYPE_KIND_MATRIX) {
		if (skd_wgsl_is_uniform_mat2r(type, kind)) {
			const SKDScalarType sc = skd_type_scalar_of(type);
			const SKDType* col = SKD_NULLPTR;
			skd_type_intern_vector(&wgsl->base.module->types, wgsl->base.ctx, sc, 2, &col);
			skd_fmt(stream, "array<{}, {}>", skd_wgsl_ensure_wrapper(wgsl, col, 16),
				skd_type_cols(type));
		} else {
			skd_fmt(stream, "mat{}x{}<", skd_type_cols(type), skd_type_rows(type));
			skd_wgsl_print_scalar(wgsl, stream, skd_type_scalar_of(type), false);
			skd_stream_print_char(stream, '>');
		}
	} else if (skd_wgsl_is_array_like(type)) {
		skd_wgsl_array_type(wgsl, stream, type, kind);
	} else if (type->kind == SKD_TYPE_KIND_ENUM) {
		skd_stream_print(stream, SKD_STRING("i32"));
	} else if (type->kind == SKD_TYPE_KIND_DOMAIN) {
		skd_wgsl_type(wgsl, stream, skd_type_underlying(type), kind);
	} else if (type->kind == SKD_TYPE_KIND_STRUCT) {
		skd_stream_print(stream, skd_wgsl_ensure_struct(wgsl, type, kind));
	} else if (type->kind == SKD_TYPE_KIND_REF) {
		skd_wgsl_type(wgsl, stream, skd_type_nonref(type), kind);
	} else if (skd_type_is_handle(type)) {
		skd_wgsl_fail(wgsl, "WGSL does not support bindless handle type '{}'", type);
	} else {
		skd_wgsl_fail(wgsl, "WGSL cannot emit type '{}'", type);
	}
}

static void skd_wgsl_touch_type(SKDWGSL* wgsl, const SKDType* type) {
	if (type->kind == SKD_TYPE_KIND_SCALAR || type->kind == SKD_TYPE_KIND_VECTOR
	    || type->kind == SKD_TYPE_KIND_MATRIX)
	{
		skd_wgsl_check_scalar(wgsl, skd_type_scalar_of(type));
	} else if (skd_wgsl_is_array_like(type)) {
		skd_wgsl_touch_type(wgsl, skd_type_elem(type));
	} else if (type->kind == SKD_TYPE_KIND_ENUM) {
		return;
	} else if (type->kind == SKD_TYPE_KIND_DOMAIN) {
		skd_wgsl_touch_type(wgsl, skd_type_underlying(type));
	} else if (type->kind == SKD_TYPE_KIND_STRUCT) {
		skd_wgsl_ensure_struct(wgsl, type, SKD_WGSL_STRUCT_VALUE);
	} else if (type->kind == SKD_TYPE_KIND_REF) {
		skd_wgsl_touch_type(wgsl, skd_type_nonref(type));
	} else if (skd_type_is_handle(type)) {
		skd_wgsl_fail(wgsl, "WGSL does not support bindless handle type '{}'", type);
	} else {
		skd_wgsl_fail(wgsl, "WGSL cannot emit type '{}'", type);
	}
}

static SKDString skd_wgsl_ensure_wrapper(SKDWGSL* wgsl, const SKDType* elem, SKDUint64 stride) {
	for skd_vec_each(const SKDWGSLWrapKey, w, wgsl->wrappers) {
		if (w->elem == elem && w->stride == stride) {
			return w->name;
		}
	}
	SKDString name = skd_wgsl_choose_name(wgsl, SKD_STRING("UniformElem"), SKD_STRING(""));
	const SKDWGSLWrapKey entry = { elem, stride, name };
	skd_vec_push(wgsl->base.ctx, wgsl->wrappers, entry);
	SKDBufferStream body;
	SKDStream* const bs = skd_acquire_scratch_stream(wgsl->base.ctx, &body);
	skd_fmt(bs, "struct {} {{\n\t@size({}) v: ", name, stride);
	skd_wgsl_type(wgsl, bs, elem, SKD_WGSL_STRUCT_UNIFORM);
	skd_stream_print(bs, SKD_STRING(",\n};\n\n"));
	SKDString text;
	skd_buffer_stream_result(&body, &text);
	skd_stream_print(wgsl->types, text);
	skd_release_scratch_stream(wgsl->base.ctx, &body);
	return name;
}

static SKDUint64 skd_wgsl_member_size(const SKDType* type, SKDUint32 kind) {
	if (kind == SKD_WGSL_STRUCT_UNIFORM && skd_wgsl_is_array_like(type)) {
		return skd_wgsl_uniform_stride(type) * skd_type_length(type);
	}
	if (skd_wgsl_is_uniform_mat2r(type, kind)) {
		return (SKDUint64)skd_type_cols(type) * 16;
	}
	return type->size;
}

static SKDUint64 skd_wgsl_member_align(const SKDType* type, SKDUint32 kind) {
	const SKDUint64 a = skd_type_align(type);
	if (kind == SKD_WGSL_STRUCT_UNIFORM
	 && (skd_wgsl_is_array_like(type) || type->kind == SKD_TYPE_KIND_STRUCT
	  || type->kind == SKD_TYPE_KIND_MATRIX))
	{
		return skd_wgsl_pow2_align(SKD_ALIGN(a, 16));
	}
	return skd_wgsl_pow2_align(a);
}

static SKDString skd_wgsl_ensure_struct(SKDWGSL* wgsl, const SKDType* type, SKDUint32 kind) {
	if (kind != SKD_WGSL_STRUCT_VALUE && !skd_wgsl_struct_needs_kind(wgsl, type, kind)) {
		kind = SKD_WGSL_STRUCT_VALUE;
	}
	for skd_vec_each(const SKDWGSLStructKey, sk, wgsl->structs) {
		if (sk->type == type && sk->kind == kind) {
			return sk->name;
		}
	}
	const SKDString suffix = kind == SKD_WGSL_STRUCT_UNIFORM
		? SKD_STRING("_u")
		: (kind == SKD_WGSL_STRUCT_STORAGE ? SKD_STRING("_s") : SKD_STRING(""));
	const SKDString name = skd_wgsl_choose_name(wgsl, skd_type_nominal_name(type), suffix);
	const SKDWGSLStructKey entry = { type, kind, name };
	skd_vec_push(wgsl->base.ctx, wgsl->structs, entry);

	SKDBufferStream body;
	SKDStream* const bs = skd_acquire_scratch_stream(wgsl->base.ctx, &body);
	skd_fmt(bs, "struct {} {{\n", name);
	const SKDLength n = skd_type_length(type);
	for (SKDLength i = 0; i < n; i++) {
		const SKDType* const member = skd_type_member(type, i);
		const SKDBool is_atomic = kind == SKD_WGSL_STRUCT_STORAGE
		                       && skd_wgsl_is_atomic_field(wgsl, type, (SKDUint32)i);
		const SKDBool unsized = skd_type_is_unsized(member);
		const SKDUint64 offset = skd_layout_offset(type, i);
		skd_stream_print_char(bs, '\t');
		if (kind != SKD_WGSL_STRUCT_VALUE && !unsized) {
			const SKDUint64 align = skd_wgsl_member_align(member, kind);
			if (align > 0 && (offset % align) == 0 && align > 4) {
				skd_fmt(bs, "@align({}) ", align);
			}
			const SKDUint64 msize = skd_wgsl_member_size(member, kind);
			SKDUint64 target = 0;
			if (i + 1 < n) {
				target = skd_layout_offset(type, i + 1) - offset;
			} else if (type->size > offset) {
				target = type->size - offset;
			}
			if (target > msize && msize > 0 && !is_atomic) {
				skd_fmt(bs, "@size({}) ", target);
			}
		}
		skd_wgsl_print_field(bs, i);
		skd_stream_print(bs, SKD_STRING(": "));
		if (is_atomic) {
			const SKDScalarType scalar = skd_type_scalar_of(member);
			if (scalar.bits != 32 || scalar.kind == SKD_SCALAR_KIND_FLOAT) {
				skd_wgsl_fail(wgsl, "WGSL only supports 32-bit integer atomics");
			}
			skd_fmt(bs, "atomic<{}>",
				scalar.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"));
		} else {
			skd_wgsl_type(wgsl, bs, member, kind);
		}
		skd_stream_print(bs, SKD_STRING(",\n"));
	}
	skd_stream_print(bs, SKD_STRING("};\n\n"));
	SKDString text;
	skd_buffer_stream_result(&body, &text);
	skd_stream_print(wgsl->types, text);
	skd_release_scratch_stream(wgsl->base.ctx, &body);
	return name;
}

static void skd_wgsl_texture_type(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type,
                                  SKDBool sampled, SKDBool shadow, SKDUint8 access,
                                  SKDIRFormat format)
{
	const SKDTypeImage* const image = skd_type_as_image(type);
	const SKDBool layered = skd_type_is_layered(image);
	const SKDBool ms = skd_type_is_multisampled(image);
	const SKDScalarType texel = skd_type_texel(type);
	const SKDUint32 dim = image->dimensions;
	if (!sampled) {
		if (dim == 6) {
			skd_wgsl_fail(wgsl, "WGSL has no cube storage textures");
		}
		if (ms) {
			skd_wgsl_fail(wgsl, "WGSL has no multisampled storage textures");
		}
		if (format == SKD_IR_FORMAT_NONE) {
			skd_wgsl_fail(wgsl, "WGSL requires an explicit format on storage textures");
		}
		const SKDString fmt_name = SKD_WGSL_FORMATS[format];
		if (skd_string_length(fmt_name) == 0) {
			skd_wgsl_fail(wgsl, "WGSL does not support storage texture format '{}'",
				skd_ir_format_row(format)->name);
		}
		skd_gen_check_format(&wgsl->base, format, SKD_IR_FORMAT_WGSL, SKD_STRING("WGSL"), false,
			SKD_STATUS_GEN);
		const SKDString acc = (access & 3) == 3
			? SKD_STRING("read_write")
			: ((access & 2) ? SKD_STRING("write") : SKD_STRING("read"));
		if (dim == 1 && !layered) {
			skd_fmt(stream, "texture_storage_1d<{}, {}>", fmt_name, acc);
		} else if (dim == 2 && !layered) {
			skd_fmt(stream, "texture_storage_2d<{}, {}>", fmt_name, acc);
		} else if (dim == 2 && layered) {
			skd_fmt(stream, "texture_storage_2d_array<{}, {}>", fmt_name, acc);
		} else if (dim == 3) {
			skd_fmt(stream, "texture_storage_3d<{}, {}>", fmt_name, acc);
		} else {
			skd_wgsl_fail(wgsl, "WGSL does not support this storage texture dimension");
		}
		return;
	}
	if (shadow) {
		if (dim == 2 && !layered && !ms) {
			skd_stream_print(stream, SKD_STRING("texture_depth_2d"));
		} else if (dim == 2 && layered && !ms) {
			skd_stream_print(stream, SKD_STRING("texture_depth_2d_array"));
		} else if (dim == 2 && !layered && ms) {
			skd_stream_print(stream, SKD_STRING("texture_depth_multisampled_2d"));
		} else if (dim == 6 && !layered) {
			skd_stream_print(stream, SKD_STRING("texture_depth_cube"));
		} else if (dim == 6 && layered) {
			skd_stream_print(stream, SKD_STRING("texture_depth_cube_array"));
		} else {
			skd_wgsl_fail(wgsl, "WGSL does not support this depth texture dimension");
		}
		return;
	}
	if (dim == 1 && !layered) {
		skd_stream_print(stream, SKD_STRING("texture_1d<"));
	} else if (dim == 2 && !layered && !ms) {
		skd_stream_print(stream, SKD_STRING("texture_2d<"));
	} else if (dim == 2 && layered && !ms) {
		skd_stream_print(stream, SKD_STRING("texture_2d_array<"));
	} else if (dim == 2 && !layered && ms) {
		skd_stream_print(stream, SKD_STRING("texture_multisampled_2d<"));
	} else if (dim == 3) {
		skd_stream_print(stream, SKD_STRING("texture_3d<"));
	} else if (dim == 6 && !layered) {
		skd_stream_print(stream, SKD_STRING("texture_cube<"));
	} else if (dim == 6 && layered) {
		skd_stream_print(stream, SKD_STRING("texture_cube_array<"));
	} else {
		skd_wgsl_fail(wgsl, "WGSL does not support this texture dimension");
	}
	skd_wgsl_print_scalar(wgsl, stream, texel, false);
	skd_stream_print_char(stream, '>');
}

static void skd_wgsl_print_float(SKDWGSL* wgsl, SKDStream* stream, SKDUint32 bits, SKDBool half) {
	const SKDFloat32 value = skd_f32_from_bits(bits);
	if (skd_f32_is_nan(bits)) {
		if (half) {
			skd_stream_print(stream, SKD_STRING("unpack2x16float(0x7e00u).x"));
		} else {
			skd_stream_print(stream, SKD_STRING("bitcast<f32>(0x7fc00000u)"));
		}
		return;
	}
	if (!skd_f32_is_finite(bits)) {
		if (half) {
			skd_fmt(stream, "unpack2x16float({}u).x", value < 0 ? 0xfc00u : 0x7c00u);
		} else {
			skd_fmt(stream, "bitcast<f32>({}u)", value < 0 ? 0xff800000u : 0x7f800000u);
		}
		return;
	}
	if (!half && (bits == 0x7f7fffffu || bits == 0xff7fffffu)) {
		skd_fmt(stream, "bitcast<f32>({}u)", bits);
		return;
	}
	SKDBufferStream tmp;
	SKDStream* const ts = skd_acquire_scratch_stream(wgsl->base.ctx, &tmp);
	if (half) {
		skd_fmt(ts, "{:h}", value);
	} else {
		skd_fmt(ts, "{}", value);
	}
	SKDString text;
	skd_buffer_stream_result(&tmp, &text);
	SKDBool has_dot_or_exp = false;
	for (SKDLength n = skd_string_length(text), i = 0; i < n; i++) {
		const SKDUint8 c = skd_slice_load(text, i);
		if (c == '.' || c == 'e' || c == 'E') {
			has_dot_or_exp = true;
			break;
		}
	}
	skd_stream_print(stream, text);
	if (!has_dot_or_exp) {
		skd_stream_print(stream, SKD_STRING(".0"));
	}
	skd_stream_print_char(stream, half ? 'h' : 'f');
	skd_release_scratch_stream(wgsl->base.ctx, &tmp);
}

static void skd_wgsl_literal(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type, SKDUint64 imm) {
	if (type->kind == SKD_TYPE_KIND_ENUM) {
		const SKDSint64 v = (SKDSint64)imm;
		if (v == -2147483647 - 1) {
			skd_stream_print(stream, SKD_STRING("(-2147483647i - 1i)"));
		} else {
			skd_stream_print_s64(stream, v);
			skd_stream_print_char(stream, 'i');
		}
		return;
	}
	const SKDScalarType scalar = skd_type_scalar_of(type);
	skd_wgsl_check_scalar(wgsl, scalar);
	if (scalar.kind == SKD_SCALAR_KIND_BOOL) {
		skd_stream_print(stream, imm ? SKD_STRING("true") : SKD_STRING("false"));
	} else if (scalar.kind == SKD_SCALAR_KIND_FLOAT) {
		skd_wgsl_print_float(wgsl, stream, (SKDUint32)imm, scalar.bits == 16);
	} else if (scalar.kind == SKD_SCALAR_KIND_UINT) {
		skd_fmt(stream, "{}u", (SKDUint32)imm);
	} else {
		const SKDSint64 v = (SKDSint32)imm;
		if (v == -2147483647 - 1) {
			skd_stream_print(stream, SKD_STRING("(-2147483647i - 1i)"));
		} else {
			skd_stream_print_s64(stream, v);
			skd_stream_print_char(stream, 'i');
		}
	}
}

static void skd_wgsl_expression(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst);

static void skd_wgsl_value(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type,
                           SKDIROperand operand)
{
	if (operand.literal) {
		skd_wgsl_literal(wgsl, stream, type, skd_ir_literal_imm(type, operand));
		return;
	}
	if (wgsl->inlined && operand.word < skd_slice_length(wgsl->base.function->values)) {
		const SKDIRInst* const def = wgsl->inlined[operand.word];
		if (def) {
			skd_wgsl_touch_type(wgsl, skd_wgsl_type_of(wgsl, operand.word));
			skd_wgsl_expression(wgsl, stream, def);
			return;
		}
	}
	skd_fmt(stream, "r{}", operand.word);
}

static void skd_wgsl_operand(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                             SKDLength index)
{
	skd_wgsl_value(wgsl, stream, skd_wgsl_operand_type(wgsl, inst, index),
		skd_ir_operand(inst, index));
}

static void skd_wgsl_operand_end(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                 SKDLength index)
{
	skd_wgsl_operand(wgsl, stream, inst, index);
	skd_stream_print(stream, SKD_STRING(";\n"));
}

static void skd_wgsl_operands(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
	for (SKDLength n = skd_slice_length(skd_ir_operands(inst)), i = first; i < n; i++) {
		skd_wgsl_separate(stream, i - first);
		skd_wgsl_operand(wgsl, stream, inst, i);
	}
}

// Writes a constant operand in place: a texture offset must be a const-expression, which the name
// of a let is not.
static void skd_wgsl_operand_const(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                   SKDLength index)
{
	const SKDIRInst* const vector = skd_ir_operand_def(wgsl->base.function, inst, index);
	if (!vector) {
		skd_wgsl_operand(wgsl, stream, inst, index);
		return;
	}
	SKDBool constant = skd_ir_opcode(vector) == SKD_IR_CONSTRUCT;
	for (SKDLength i = 0; constant && i < skd_slice_length(skd_ir_operands(vector)); i++) {
		constant = skd_ir_is_literal_at(vector, i);
	}
	if (!constant) {
		skd_wgsl_fail(wgsl, "WGSL requires a constant texture offset");
	}
	skd_wgsl_type(wgsl, stream, skd_wgsl_operand_type(wgsl, inst, index), SKD_WGSL_STRUCT_VALUE);
	skd_stream_print_char(stream, '(');
	skd_wgsl_operands(wgsl, stream, vector);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_constant(SKDWGSL* wgsl, SKDStream* stream, const SKDType* type,
                              const SKDUint64* data, SKDLength* offset)
{
	const SKDType* const elem = skd_wgsl_is_array_like(type) ? skd_type_elem(type) : SKD_NULLPTR;
	if (type->kind == SKD_TYPE_KIND_VECTOR) {
		const SKDScalarType sc = skd_type_scalar_of(type);
		const SKDType* const scalar = skd_type_scalar(sc.kind, sc.bits);
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		for (SKDLength i = 0; i < skd_type_lanes(type); i++) {
			skd_wgsl_separate(stream, i);
			skd_wgsl_constant(wgsl, stream, scalar, data, offset);
		}
		skd_stream_print_char(stream, ')');
	} else if (type->kind == SKD_TYPE_KIND_MATRIX) {
		const SKDScalarType sc = skd_type_scalar_of(type);
		const SKDType* const scalar = skd_type_scalar(sc.kind, sc.bits);
		const SKDLength count = (SKDLength)skd_type_cols(type) * skd_type_rows(type);
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		for (SKDLength i = 0; i < count; i++) {
			skd_wgsl_separate(stream, i);
			skd_wgsl_constant(wgsl, stream, scalar, data, offset);
		}
		skd_stream_print_char(stream, ')');
	} else if (elem) {
		const SKDLength count = skd_type_length(type);
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		for (SKDLength i = 0; i < count; i++) {
			skd_wgsl_separate(stream, i);
			skd_wgsl_constant(wgsl, stream, elem, data, offset);
		}
		skd_stream_print_char(stream, ')');
	} else if (type->kind == SKD_TYPE_KIND_STRUCT) {
		const SKDLength count = skd_type_length(type);
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		for (SKDLength i = 0; i < count; i++) {
			skd_wgsl_separate(stream, i);
			skd_wgsl_constant(wgsl, stream, skd_type_member(type, i), data, offset);
		}
		skd_stream_print_char(stream, ')');
	} else {
		skd_wgsl_literal(wgsl, stream, type, data[(*offset)++]);
	}
}

static void skd_wgsl_trace_chain(SKDWGSL* wgsl, SKDIRValue value, SKDWGSLAccessChain* chain) {
	const SKDIRInst* const source = skd_slice_addr(wgsl->base.function->values, value)->def;
	const SKDIROpcode opcode = source ? skd_ir_opcode(source) : SKD_IR_NOP;
	if (opcode == SKD_IR_GLOBAL) {
		const SKDUint32 gid = skd_ir_index(source, 0);
		const SKDIRGlobal* const global = skd_slice_load(wgsl->base.module->globals, gid);
		SKDUint32 skind = SKD_WGSL_STRUCT_VALUE;
		if (global->storage == SKD_IR_STORAGE_BOUND) {
			skind = global->binding.kind == SKD_IR_BIND_STORAGE
				? SKD_WGSL_STRUCT_STORAGE
				: SKD_WGSL_STRUCT_UNIFORM;
		} else if (global->storage == SKD_IR_STORAGE_WORKGROUP) {
			skind = SKD_WGSL_STRUCT_STORAGE;
		}
		*chain = skd_agg(SKDWGSLAccessChain){
			SKD_WGSL_BASE_GLOBAL, gid, skd_vec_length(wgsl->indexes), 0,
			wgsl->global_atomic[gid] != 0, skind, false, global->symbol.type
		};
		return;
	}
	if (source && opcode == SKD_IR_ACCESS) {
		skd_wgsl_trace_chain(wgsl, skd_ir_index(source, 0), chain);
		const SKDLength last = skd_slice_length(skd_ir_operands(source)) - 1;
		const SKDWGSLIndex idx = {
			skd_ir_is_literal_at(source, last) ? SKD_WGSL_INDEX_LITERAL : SKD_WGSL_INDEX_VALUE,
			skd_ir_index(source, last)
		};
		const SKDType* const prev = chain->result_type;
		chain->wrapped_last = false;
		if (prev->kind == SKD_TYPE_KIND_STRUCT && idx.kind == SKD_WGSL_INDEX_LITERAL) {
			chain->is_atomic = chain->struct_kind == SKD_WGSL_STRUCT_STORAGE
			                && skd_wgsl_is_atomic_field(wgsl, prev, idx.value);
		} else if (prev->kind == SKD_TYPE_KIND_ARRAY) {
			chain->wrapped_last = skd_wgsl_needs_wrap(prev, chain->struct_kind);
		}
		chain->result_type = skd_type_member(prev, idx.value);
		chain->count++;
		skd_vec_push(wgsl->base.ctx, wgsl->indexes, idx);
		return;
	}
	*chain = skd_agg(SKDWGSLAccessChain){
		SKD_WGSL_BASE_LOCAL, value, skd_vec_length(wgsl->indexes), 0,
		false, SKD_WGSL_STRUCT_VALUE, false, skd_type_nonref(skd_wgsl_type_of(wgsl, value))
	};
}

static void skd_wgsl_print_chain_base(SKDWGSL* wgsl, SKDStream* stream,
                                      const SKDWGSLAccessChain* chain, const SKDType** type)
{
	if (chain->base_kind == SKD_WGSL_BASE_LOCAL) {
		const SKDType* const bt = skd_wgsl_type_of(wgsl, chain->base);
		if (!skd_slice_addr(wgsl->base.function->values, chain->base)->def
		 && bt->kind == SKD_TYPE_KIND_REF)
		{
			skd_fmt(stream, "(*r{})", chain->base);
		} else {
			skd_fmt(stream, "r{}", chain->base);
		}
		*type = skd_type_nonref(bt);
		return;
	}
	const SKDIRGlobal* const global = skd_slice_load(wgsl->base.module->globals, chain->base);
	*type = global->symbol.type;
	skd_stream_print(stream, wgsl->global_names[chain->base]);
}

static void skd_wgsl_print_chain(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLAccessChain* chain)
{
	const SKDType* type = SKD_NULLPTR;
	skd_wgsl_print_chain_base(wgsl, stream, chain, &type);
	for (SKDLength i = 0; i < chain->count; i++) {
		const SKDWGSLIndex idx = wgsl->indexes[chain->first + i];
		if (type->kind == SKD_TYPE_KIND_STRUCT) {
			skd_stream_print_char(stream, '.');
			skd_wgsl_print_field(stream, idx.value);
		} else if (type->kind == SKD_TYPE_KIND_VECTOR && idx.kind == SKD_WGSL_INDEX_LITERAL) {
			skd_fmt(stream, ".{}", skd_wgsl_lane(idx.value));
		} else if (idx.kind == SKD_WGSL_INDEX_LITERAL) {
			skd_fmt(stream, "[{}]", idx.value);
		} else {
			skd_fmt(stream, "[r{}]", idx.value);
		}
		if ((skd_wgsl_is_array_like(type) && skd_wgsl_needs_wrap(type, chain->struct_kind))
		 || skd_wgsl_is_uniform_mat2r(type, chain->struct_kind))
		{
			skd_stream_print(stream, SKD_STRING(".v"));
		}
		type = skd_type_member(type, idx.value);
	}
}

static void skd_wgsl_reference(SKDWGSL* wgsl, SKDStream* stream, SKDIRValue value) {
	const SKDLength mark = skd_vec_length(wgsl->indexes);
	SKDWGSLAccessChain chain;
	skd_wgsl_trace_chain(wgsl, value, &chain);
	skd_wgsl_print_chain(wgsl, stream, &chain);
	skd_vec_resize(wgsl->base.ctx, wgsl->indexes, mark);
}

static SKDBool skd_wgsl_is_handle_param(const SKDIRFunction* fn, SKDIRValue value,
                                        SKDUint32* param_index)
{
	for skd_slice_enumerate(i, fn->args) {
		if (skd_slice_load(fn->args, i) == value) {
			const SKDType* const t = skd_slice_load(skd_type_params(fn->symbol.type), i);
			if (t->kind == SKD_TYPE_KIND_IMAGE && !skd_type_is_image(t)) {
				*param_index = (SKDUint32)i;
				return true;
			}
		}
	}
	return false;
}

static void skd_wgsl_print_image_pair(SKDWGSL* wgsl, SKDStream* stream, SKDIRValue value,
                                      SKDBool want_sampler)
{
	const SKDIRInst* const def = skd_slice_addr(wgsl->base.function->values, value)->def;
	if (def && skd_ir_opcode(def) == SKD_IR_SAMPLED) {
		skd_wgsl_print_image_pair(wgsl, stream, skd_ir_index(def, want_sampler ? 1 : 0),
			want_sampler);
		return;
	}
	if (def && skd_ir_opcode(def) == SKD_IR_GLOBAL) {
		const SKDUint32 gid = skd_ir_index(def, 0);
		const SKDIRGlobal* const global = skd_slice_load(wgsl->base.module->globals, gid);
		if (want_sampler && global->binding.kind != SKD_IR_BIND_SAMPLER) {
			skd_fmt(stream, "{}_smp", wgsl->global_names[gid]);
		} else {
			skd_stream_print(stream, wgsl->global_names[gid]);
		}
		return;
	}
	SKDUint32 pi = 0;
	if (skd_wgsl_is_handle_param(wgsl->base.function, value, &pi)) {
		if (want_sampler) {
			skd_fmt(stream, "r{}_smp", value);
		} else {
			skd_fmt(stream, "r{}", value);
		}
		return;
	}
	if (want_sampler) {
		skd_fmt(stream, "r{}_smp", value);
	} else {
		skd_fmt(stream, "r{}", value);
	}
}

static SKDBool skd_wgsl_image_is_compared(const SKDWGSL* wgsl, SKDIRValue value) {
	const SKDIRInst* const def = skd_slice_addr(wgsl->base.function->values, value)->def;
	if (def && skd_ir_opcode(def) == SKD_IR_SAMPLED) {
		return skd_wgsl_image_is_compared(wgsl, skd_ir_index(def, 0))
		    || skd_wgsl_image_is_compared(wgsl, skd_ir_index(def, 1));
	}
	if (def && skd_ir_opcode(def) == SKD_IR_GLOBAL) {
		const SKDUint32 gid = skd_ir_index(def, 0);
		return (wgsl->samples[gid] & SKD_IR_SAMPLE_COMPARED) != 0;
	}
	return false;
}

static SKDString skd_wgsl_struct_conv_name(SKDWGSL* wgsl, const SKDType* type, SKDUint32 from_kind,
                                           SKDUint32 to_kind)
{
	const SKDString from_name = skd_wgsl_ensure_struct(wgsl, type, from_kind);
	const SKDString to_name = skd_wgsl_ensure_struct(wgsl, type, to_kind);
	if (skd_string_equal(from_name, to_name)) {
		return SKD_STRING("");
	}
	SKDBufferStream kb;
	SKDStream* const ks = skd_acquire_scratch_stream(wgsl->base.ctx, &kb);
	skd_fmt(ks, "conv_{}_to_{}", from_name, to_name);
	SKDString key;
	skd_buffer_stream_result(&kb, &key);
	for skd_vec_each(const SKDString, existing, wgsl->conv_helpers) {
		if (skd_string_equal(*existing, key)) {
			skd_release_scratch_stream(wgsl->base.ctx, &kb);
			return *existing;
		}
	}
	SKDString fname;
	skd_slice_clone(wgsl->base.ctx, &fname, &wgsl->text->allocator, key);
	skd_release_scratch_stream(wgsl->base.ctx, &kb);
	skd_vec_push(wgsl->base.ctx, wgsl->conv_helpers, fname);

	SKDBufferStream body;
	SKDStream* const bs = skd_acquire_scratch_stream(wgsl->base.ctx, &body);
	skd_fmt(bs, "fn {}(v: {}) -> {} {{\n\treturn {}(\n", fname, from_name, to_name, to_name);
	const SKDLength n = skd_type_length(type);
	for (SKDLength i = 0; i < n; i++) {
		const SKDType* const member = skd_type_member(type, i);
		skd_stream_print(bs, SKD_STRING("\t\t"));
		if (member->kind == SKD_TYPE_KIND_STRUCT) {
			const SKDString sub = skd_wgsl_struct_conv_name(wgsl, member, from_kind, to_kind);
			if (skd_string_length(sub) != 0) {
				skd_fmt(bs, "{}(v.f_{})", sub, i);
			} else {
				skd_fmt(bs, "v.f_{}", i);
			}
		} else if (skd_wgsl_is_array_like(member)) {
			const SKDType* const elem = skd_type_elem(member);
			const SKDLength len = skd_type_length(member);
			const SKDBool from_wrap = skd_wgsl_needs_wrap(member, from_kind);
			const SKDBool to_wrap = skd_wgsl_needs_wrap(member, to_kind);
			skd_wgsl_type(wgsl, bs, member, to_kind);
			skd_stream_print_char(bs, '(');
			for (SKDLength j = 0; j < len; j++) {
				skd_wgsl_separate(bs, j);
				const SKDString vdot = from_wrap ? SKD_STRING(".v") : SKD_STRING("");
				if (to_wrap) {
					const SKDUint64 stride = skd_wgsl_uniform_stride(member);
					skd_fmt(bs, "{}(", skd_wgsl_ensure_wrapper(wgsl, elem, stride));
				}
				if (elem->kind == SKD_TYPE_KIND_STRUCT) {
					const SKDString sub = skd_wgsl_struct_conv_name(wgsl, elem, from_kind, to_kind);
					if (skd_string_length(sub) != 0) {
						skd_fmt(bs, "{}(v.f_{}[{}]{})", sub, i, j, vdot);
					} else {
						skd_fmt(bs, "v.f_{}[{}]{}", i, j, vdot);
					}
				} else if (skd_type_is_bool(elem) && from_kind != to_kind) {
					if (to_kind == SKD_WGSL_STRUCT_VALUE) {
						skd_fmt(bs, "(v.f_{}[{}]{} != 0u)", i, j, vdot);
					} else {
						skd_fmt(bs, "select(0u, 1u, v.f_{}[{}]{})", i, j, vdot);
					}
				} else {
					skd_fmt(bs, "v.f_{}[{}]{}", i, j, vdot);
				}
				if (to_wrap) {
					skd_stream_print_char(bs, ')');
				}
			}
			skd_stream_print_char(bs, ')');
		} else if (skd_type_is_bool(member) && from_kind != to_kind) {
			if (to_kind == SKD_WGSL_STRUCT_VALUE) {
				if (member->kind == SKD_TYPE_KIND_VECTOR) {
					skd_fmt(bs, "(v.f_{} != vec{}<u32>(0u))", i, skd_type_lanes(member));
				} else {
					skd_fmt(bs, "(v.f_{} != 0u)", i);
				}
			} else if (member->kind == SKD_TYPE_KIND_VECTOR) {
				const SKDUint32 lanes = skd_type_lanes(member);
				skd_fmt(bs, "select(vec{}<u32>(0u), vec{}<u32>(1u), v.f_{})", lanes, lanes, i);
			} else {
				skd_fmt(bs, "select(0u, 1u, v.f_{})", i);
			}
		} else {
			skd_fmt(bs, "v.f_{}", i);
		}
		skd_stream_print(bs, SKD_STRING(",\n"));
	}
	skd_stream_print(bs, SKD_STRING("\t);\n}\n\n"));
	SKDString text;
	skd_buffer_stream_result(&body, &text);
	skd_stream_print(wgsl->helpers, text);
	skd_release_scratch_stream(wgsl->base.ctx, &body);
	return fname;
}

static void skd_wgsl_print_bool_from_u32(SKDStream* stream, const SKDType* type) {
	if (type->kind == SKD_TYPE_KIND_VECTOR) {
		skd_fmt(stream, " != vec{}<u32>(0u)", skd_type_lanes(type));
	} else {
		skd_stream_print(stream, SKD_STRING(" != 0u"));
	}
}

static void skd_wgsl_print_unpack_mat2r(SKDWGSL* wgsl, SKDStream* stream, const SKDType* mat,
                                        SKDStream* expr_buf, SKDString expr)
{
	(void)wgsl;
	(void)expr_buf;
	const SKDUint32 cols = skd_type_cols(mat);
	const SKDScalarType sc = skd_type_scalar_of(mat);
	skd_fmt(stream, "mat{}x2<{}>(", cols, sc.bits == 16 ? SKD_STRING("f16") : SKD_STRING("f32"));
	for (SKDUint32 c = 0; c < cols; c++) {
		skd_wgsl_separate(stream, c);
		skd_fmt(stream, "{}[{}].v", expr, c);
	}
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_emit_load(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDLength mark = skd_vec_length(wgsl->indexes);
	SKDWGSLAccessChain chain;
	skd_wgsl_trace_chain(wgsl, skd_ir_index(inst, 0), &chain);
	const SKDType* const res_type = skd_wgsl_type_of(wgsl, skd_ir_result(inst));
	const SKDBool host = chain.struct_kind != SKD_WGSL_STRUCT_VALUE;
	if (chain.is_atomic) {
		skd_stream_print(stream, SKD_STRING("atomicLoad(&"));
		skd_wgsl_print_chain(wgsl, stream, &chain);
		skd_stream_print_char(stream, ')');
	} else if (host && res_type->kind == SKD_TYPE_KIND_STRUCT) {
		if (skd_wgsl_struct_has_atomic(wgsl, res_type)) {
			skd_wgsl_fail(wgsl, "WGSL cannot load a struct containing atomic fields");
		}
		const SKDString conv = skd_wgsl_struct_conv_name(wgsl, res_type, chain.struct_kind,
			SKD_WGSL_STRUCT_VALUE);
		if (skd_string_length(conv) != 0) {
			skd_fmt(stream, "{}(", conv);
			skd_wgsl_print_chain(wgsl, stream, &chain);
			skd_stream_print_char(stream, ')');
		} else {
			skd_wgsl_print_chain(wgsl, stream, &chain);
		}
	} else if (host && skd_wgsl_is_uniform_mat2r(res_type, chain.struct_kind)) {
		SKDBufferStream eb;
		SKDStream* const es = skd_acquire_scratch_stream(wgsl->base.ctx, &eb);
		skd_wgsl_print_chain(wgsl, es, &chain);
		SKDString expr;
		skd_buffer_stream_result(&eb, &expr);
		skd_wgsl_print_unpack_mat2r(wgsl, stream, res_type, es, expr);
		skd_release_scratch_stream(wgsl->base.ctx, &eb);
	} else if (host && res_type->kind == SKD_TYPE_KIND_ARRAY
	        && (skd_wgsl_needs_wrap(res_type, chain.struct_kind)
	         || skd_wgsl_type_has_bool(res_type)
	         || skd_wgsl_is_uniform_mat2r(skd_type_elem(res_type), chain.struct_kind)
	         || (skd_type_elem(res_type)->kind == SKD_TYPE_KIND_STRUCT
	          && skd_wgsl_struct_needs_kind(wgsl, skd_type_elem(res_type), chain.struct_kind))))
	{
		SKDBufferStream eb;
		SKDStream* const es = skd_acquire_scratch_stream(wgsl->base.ctx, &eb);
		skd_wgsl_print_chain(wgsl, es, &chain);
		SKDString expr;
		skd_buffer_stream_result(&eb, &expr);
		const SKDType* const elem = skd_type_elem(res_type);
		const SKDLength len = skd_type_length(res_type);
		const SKDBool wrapped = skd_wgsl_needs_wrap(res_type, chain.struct_kind);
		const SKDString vdot = wrapped ? SKD_STRING(".v") : SKD_STRING("");
		skd_wgsl_type(wgsl, stream, res_type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		for (SKDLength j = 0; j < len; j++) {
			skd_wgsl_separate(stream, j);
			if (elem->kind == SKD_TYPE_KIND_STRUCT) {
				const SKDString conv = skd_wgsl_struct_conv_name(wgsl, elem, chain.struct_kind,
					SKD_WGSL_STRUCT_VALUE);
				if (skd_string_length(conv) != 0) {
					skd_fmt(stream, "{}({}[{}]{})", conv, expr, j, vdot);
				} else {
					skd_fmt(stream, "{}[{}]{}", expr, j, vdot);
				}
			} else if (skd_wgsl_is_uniform_mat2r(elem, chain.struct_kind)) {
				SKDBufferStream mb;
				SKDStream* const ms = skd_acquire_scratch_stream(wgsl->base.ctx, &mb);
				skd_fmt(ms, "{}[{}]{}", expr, j, vdot);
				SKDString me;
				skd_buffer_stream_result(&mb, &me);
				skd_wgsl_print_unpack_mat2r(wgsl, stream, elem, ms, me);
				skd_release_scratch_stream(wgsl->base.ctx, &mb);
			} else if (skd_type_is_bool(elem)) {
				skd_fmt(stream, "({}[{}]{}", expr, j, vdot);
				skd_wgsl_print_bool_from_u32(stream, elem);
				skd_stream_print_char(stream, ')');
			} else {
				skd_fmt(stream, "{}[{}]{}", expr, j, vdot);
			}
		}
		skd_stream_print_char(stream, ')');
		skd_release_scratch_stream(wgsl->base.ctx, &eb);
	} else if (host && skd_type_is_bool(res_type)) {
		skd_stream_print_char(stream, '(');
		skd_wgsl_print_chain(wgsl, stream, &chain);
		skd_wgsl_print_bool_from_u32(stream, res_type);
		skd_stream_print_char(stream, ')');
	} else {
		skd_wgsl_print_chain(wgsl, stream, &chain);
	}
	skd_vec_resize(wgsl->base.ctx, wgsl->indexes, mark);
}

static void skd_wgsl_emit_store(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                                const SKDIRInst* inst)
{
	const SKDLength mark = skd_vec_length(wgsl->indexes);
	SKDWGSLAccessChain chain;
	skd_wgsl_trace_chain(wgsl, skd_ir_index(inst, 0), &chain);
	const SKDType* const val_type = skd_wgsl_operand_type(wgsl, inst, 1);
	const SKDBool host = chain.struct_kind != SKD_WGSL_STRUCT_VALUE;
	skd_stream_print_repeat(stream, '\t', frame->depth);
	if (chain.is_atomic) {
		skd_stream_print(stream, SKD_STRING("atomicStore(&"));
		skd_wgsl_print_chain(wgsl, stream, &chain);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print(stream, SKD_STRING(");\n"));
	} else {
		skd_wgsl_print_chain(wgsl, stream, &chain);
		skd_stream_print(stream, SKD_STRING(" = "));
		if (host && val_type->kind == SKD_TYPE_KIND_STRUCT) {
			if (skd_wgsl_struct_has_atomic(wgsl, val_type)) {
				skd_wgsl_fail(wgsl, "WGSL cannot store a struct containing atomic fields");
			}
			const SKDString conv = skd_wgsl_struct_conv_name(wgsl, val_type,
				SKD_WGSL_STRUCT_VALUE, chain.struct_kind);
			if (skd_string_length(conv) != 0) {
				skd_fmt(stream, "{}(", conv);
				skd_wgsl_operand(wgsl, stream, inst, 1);
				skd_stream_print(stream, SKD_STRING(");\n"));
			} else {
				skd_wgsl_operand_end(wgsl, stream, inst, 1);
			}
		} else if (host && skd_type_is_bool(val_type)) {
			if (val_type->kind == SKD_TYPE_KIND_VECTOR) {
				const SKDUint32 lanes = skd_type_lanes(val_type);
				skd_fmt(stream, "select(vec{}<u32>(0u), vec{}<u32>(1u), ", lanes, lanes);
			} else {
				skd_stream_print(stream, SKD_STRING("select(0u, 1u, "));
			}
			skd_wgsl_operand(wgsl, stream, inst, 1);
			skd_stream_print(stream, SKD_STRING(");\n"));
		} else {
			skd_wgsl_operand_end(wgsl, stream, inst, 1);
		}
	}
	skd_vec_resize(wgsl->base.ctx, wgsl->indexes, mark);
}

static void skd_wgsl_cast_int(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                              SKDLength index, SKDBool to_unsigned)
{
	const SKDType* const t = skd_wgsl_operand_type(wgsl, inst, index);
	const SKDScalarType sc = skd_type_scalar_of(t);
	const SKDBool want = to_unsigned
		? sc.kind == SKD_SCALAR_KIND_UINT
		: sc.kind == SKD_SCALAR_KIND_SINT;
	if (want && sc.bits == 32) {
		skd_wgsl_operand(wgsl, stream, inst, index);
		return;
	}
	const SKDString sname = to_unsigned ? SKD_STRING("u32") : SKD_STRING("i32");
	if (t->kind == SKD_TYPE_KIND_VECTOR) {
		skd_fmt(stream, "vec{}<{}>(", skd_type_lanes(t), sname);
	} else {
		skd_fmt(stream, "{}(", sname);
	}
	skd_wgsl_operand(wgsl, stream, inst, index);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_cast_type(SKDWGSL* wgsl, SKDStream* stream, const SKDType* to,
                               const SKDType* from, SKDIROperand op)
{
	if (to == from) {
		skd_wgsl_value(wgsl, stream, from, op);
		return;
	}
	const SKDScalarType dst = skd_type_scalar_of(to);
	const SKDScalarType src = skd_type_scalar_of(from);
	if (dst.kind == SKD_SCALAR_KIND_BOOL && src.kind != SKD_SCALAR_KIND_BOOL) {
		skd_wgsl_type(wgsl, stream, to, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		skd_wgsl_value(wgsl, stream, from, op);
		skd_stream_print_char(stream, ')');
		return;
	}
	if (src.kind == SKD_SCALAR_KIND_BOOL && dst.kind != SKD_SCALAR_KIND_BOOL) {
		skd_wgsl_type(wgsl, stream, to, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		skd_wgsl_value(wgsl, stream, from, op);
		skd_stream_print_char(stream, ')');
		return;
	}
	skd_wgsl_type(wgsl, stream, to, SKD_WGSL_STRUCT_VALUE);
	skd_stream_print_char(stream, '(');
	skd_wgsl_value(wgsl, stream, from, op);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_splat(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst, SKDLength index,
                           const SKDType* like)
{
	const SKDType* const t = skd_wgsl_operand_type(wgsl, inst, index);
	if (like->kind == SKD_TYPE_KIND_VECTOR && t->kind != SKD_TYPE_KIND_VECTOR) {
		skd_wgsl_type(wgsl, stream, like, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		skd_wgsl_operand(wgsl, stream, inst, index);
		skd_stream_print_char(stream, ')');
	} else {
		skd_wgsl_operand(wgsl, stream, inst, index);
	}
}

static void skd_wgsl_print_coord(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                 SKDLength coord_idx, const SKDType* image_type,
                                 SKDBool split_layer, SKDBool to_int)
{
	const SKDTypeImage* const img = skd_type_as_image(image_type);
	const SKDUint32 base_lanes = skd_type_coordinates(image_type);
	const SKDBool layered = skd_type_is_layered(img);
	const SKDType* const ctype = skd_wgsl_operand_type(wgsl, inst, coord_idx);
	if (!split_layer || !layered) {
		if (to_int) {
			skd_wgsl_cast_int(wgsl, stream, inst, coord_idx, false);
		} else {
			skd_wgsl_operand(wgsl, stream, inst, coord_idx);
		}
		return;
	}
	if (base_lanes == 1) {
		if (to_int) {
			skd_stream_print(stream, SKD_STRING("i32("));
		}
		skd_wgsl_operand(wgsl, stream, inst, coord_idx);
		skd_stream_print(stream, SKD_STRING(".x"));
		if (to_int) {
			skd_stream_print_char(stream, ')');
		}
	} else {
		if (to_int) {
			skd_fmt(stream, "vec{}<i32>(", base_lanes);
		}
		skd_wgsl_operand(wgsl, stream, inst, coord_idx);
		skd_stream_print(stream, base_lanes == 2 ? SKD_STRING(".xy") : SKD_STRING(".xyz"));
		if (to_int) {
			skd_stream_print_char(stream, ')');
		}
	}
	skd_stream_print(stream, SKD_STRING(", "));
	const SKDString layer_swiz = base_lanes == 2 ? SKD_STRING(".z") : SKD_STRING(".w");
	if (skd_type_scalar_of(ctype).kind == SKD_SCALAR_KIND_FLOAT) {
		skd_stream_print(stream, SKD_STRING("i32("));
		skd_wgsl_operand(wgsl, stream, inst, coord_idx);
		skd_fmt(stream, "{})", layer_swiz);
	} else {
		skd_wgsl_operand(wgsl, stream, inst, coord_idx);
		skd_stream_print(stream, layer_swiz);
	}
}

static void skd_wgsl_sample(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDIROpcode uncompared = skd_ir_uncompared(opcode);
	const SKDBool compared = uncompared != opcode;
	const SKDLength mask = skd_ir_image_mask(opcode);
	const SKDUint32 bits = skd_ir_index(inst, mask);
	const SKDLength bias_i = skd_ir_image_operand(inst, SKD_IR_IMAGE_BIAS);
	const SKDLength level_i = skd_ir_image_operand(inst, SKD_IR_IMAGE_LEVEL);
	const SKDLength grad_i = skd_ir_image_operand(inst, SKD_IR_IMAGE_GRAD);
	const SKDLength offset_i = skd_ir_image_operand(inst, SKD_IR_IMAGE_OFFSET);
	const SKDLength count = skd_slice_length(skd_ir_operands(inst));
	const SKDIRValue tex = skd_ir_index(inst, 0);
	const SKDType* const image = skd_wgsl_type_of(wgsl, tex);
	const SKDType* const result = skd_wgsl_type_of(wgsl, skd_ir_result(inst));
	const SKDBool is_depth = skd_wgsl_image_is_compared(wgsl, tex);
	const SKDBool wrap_vec4 = (compared || is_depth) && uncompared != SKD_IR_GATHER
	                       && result->kind == SKD_TYPE_KIND_VECTOR;
	if ((bits & SKD_IR_IMAGE_CLAMP) != 0) {
		skd_wgsl_fail(wgsl, "WGSL does not support LOD clamp on texture sampling");
	}
	if ((bits & SKD_IR_IMAGE_OFFSETS) != 0) {
		skd_wgsl_fail(wgsl, "WGSL does not support gather with 4 offsets");
	}
	if (compared && (bits & (SKD_IR_IMAGE_BIAS | SKD_IR_IMAGE_GRAD)) != 0) {
		skd_wgsl_fail(wgsl, "WGSL does not support depth comparison sampling with bias or grad");
	}
	if (wrap_vec4) {
		skd_stream_print(stream, SKD_STRING("vec4<f32>("));
	}
	if (uncompared == SKD_IR_GATHER) {
		if (compared) {
			skd_stream_print(stream, SKD_STRING("textureGatherCompare("));
		} else {
			skd_stream_print(stream, SKD_STRING("textureGather("));
			if (!is_depth) {
				skd_wgsl_operand(wgsl, stream, inst, 2);
				skd_stream_print(stream, SKD_STRING(", "));
			}
		}
	} else if (compared) {
		if ((bits & SKD_IR_IMAGE_LEVEL) != 0) {
			skd_stream_print(stream, SKD_STRING("textureSampleCompareLevel("));
		} else {
			skd_stream_print(stream, SKD_STRING("textureSampleCompare("));
		}
	} else if ((bits & SKD_IR_IMAGE_GRAD) != 0) {
		skd_stream_print(stream, SKD_STRING("textureSampleGrad("));
	} else if ((bits & SKD_IR_IMAGE_LEVEL) != 0) {
		skd_stream_print(stream, SKD_STRING("textureSampleLevel("));
	} else if ((bits & SKD_IR_IMAGE_BIAS) != 0) {
		skd_stream_print(stream, SKD_STRING("textureSampleBias("));
	} else {
		skd_stream_print(stream, SKD_STRING("textureSample("));
	}
	skd_wgsl_print_image_pair(wgsl, stream, tex, false);
	skd_stream_print(stream, SKD_STRING(", "));
	skd_wgsl_print_image_pair(wgsl, stream, tex, true);
	skd_stream_print(stream, SKD_STRING(", "));
	skd_wgsl_print_coord(wgsl, stream, inst, 1, image, true, false);
	if (compared) {
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 2);
	}
	if (uncompared != SKD_IR_GATHER) {
		if (bias_i < count) {
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, bias_i);
		} else if (level_i < count && !compared) {
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, level_i);
		} else if (grad_i < count) {
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, grad_i);
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, grad_i + 1);
		}
	}
	if (offset_i < count) {
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand_const(wgsl, stream, inst, offset_i);
	}
	skd_stream_print_char(stream, ')');
	if (wrap_vec4) {
		skd_stream_print(stream, SKD_STRING(", 0.0f, 0.0f, 0.0f)"));
	}
}

static void skd_wgsl_query(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDIRValue tex = skd_ir_index(inst, 0);
	const SKDType* const image = skd_wgsl_type_of(wgsl, tex);
	const SKDTypeImage* const img = skd_type_as_image(image);
	const SKDType* const result = skd_wgsl_type_of(wgsl, skd_ir_result(inst));
	const SKDBool storage = skd_type_is_image(image);
	const SKDBool layered = skd_type_is_layered(img);
	const SKDBool mipmapped = skd_type_is_mipmapped(image);
	if (opcode == SKD_IR_QUERYLEVELS) {
		skd_wgsl_type(wgsl, stream, result, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print(stream, SKD_STRING("(textureNumLevels("));
		skd_wgsl_print_image_pair(wgsl, stream, tex, false);
		skd_stream_print(stream, SKD_STRING("))"));
	} else if (opcode == SKD_IR_QUERYSAMPLES) {
		skd_wgsl_type(wgsl, stream, result, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print(stream, SKD_STRING("(textureNumSamples("));
		skd_wgsl_print_image_pair(wgsl, stream, tex, false);
		skd_stream_print(stream, SKD_STRING("))"));
	} else {
		const SKDBool need_layers = layered && result->kind == SKD_TYPE_KIND_VECTOR;
		skd_wgsl_type(wgsl, stream, result, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		if (need_layers) {
			skd_fmt(stream, "vec{}<u32>(", skd_type_lanes(result));
		}
		skd_stream_print(stream, SKD_STRING("textureDimensions("));
		skd_wgsl_print_image_pair(wgsl, stream, tex, false);
		if (!storage && mipmapped) {
			if (skd_slice_length(skd_ir_operands(inst)) == 2) {
				skd_stream_print(stream, SKD_STRING(", "));
				skd_wgsl_cast_int(wgsl, stream, inst, 1, false);
			} else {
				skd_stream_print(stream, SKD_STRING(", 0i"));
			}
		}
		skd_stream_print_char(stream, ')');
		if (need_layers) {
			skd_stream_print(stream, SKD_STRING(", textureNumLayers("));
			skd_wgsl_print_image_pair(wgsl, stream, tex, false);
			skd_stream_print(stream, SKD_STRING("))"));
		}
		skd_stream_print_char(stream, ')');
	}
}

static void skd_wgsl_imgload(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDIRValue tex = skd_ir_index(inst, 0);
	const SKDType* const image = skd_wgsl_type_of(wgsl, tex);
	const SKDType* const result = skd_wgsl_type_of(wgsl, skd_ir_result(inst));
	const SKDBool storage = skd_type_is_image(image);
	const SKDBool is_depth = !storage && skd_wgsl_image_is_compared(wgsl, tex);
	const SKDBool wrap_vec4 = is_depth && result->kind == SKD_TYPE_KIND_VECTOR;
	if (wrap_vec4) {
		skd_stream_print(stream, SKD_STRING("vec4<f32>("));
	}
	skd_stream_print(stream, SKD_STRING("textureLoad("));
	skd_wgsl_print_image_pair(wgsl, stream, tex, false);
	skd_stream_print(stream, SKD_STRING(", "));
	skd_wgsl_print_coord(wgsl, stream, inst, 1, image, true, true);
	if (!storage) {
		if (skd_slice_length(skd_ir_operands(inst)) == 3) {
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_cast_int(wgsl, stream, inst, 2, false);
		} else {
			skd_stream_print(stream, SKD_STRING(", 0i"));
		}
	}
	skd_stream_print_char(stream, ')');
	if (wrap_vec4) {
		skd_stream_print(stream, SKD_STRING(", 0.0f, 0.0f, 0.0f)"));
	}
}

static void skd_wgsl_subgroup(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	wgsl->uses_subgroups = true;
	const SKDBool scan = skd_ir_is_scan(opcode);
	SKDString base = SKD_STRING("");
	switch (opcode) {
	case SKD_IR_SIMDELECT: skd_stream_print(stream, SKD_STRING("subgroupElect()")); return;
	case SKD_IR_SIMDALL: base = SKD_STRING("subgroupAll"); break;
	case SKD_IR_SIMDANY: base = SKD_STRING("subgroupAny"); break;
	case SKD_IR_SIMDBALLOT: base = SKD_STRING("subgroupBallot"); break;
	case SKD_IR_SIMDBALLOTCOUNT:
		if (skd_ir_index(inst, 1) != 0) {
			skd_wgsl_fail(wgsl, "WGSL does not support inclusive/exclusive subgroup ballot count");
		}
		skd_stream_print(stream, SKD_STRING("dot(countOneBits("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING("), vec4<u32>(1u))"));
		return;
	case SKD_IR_SIMDBROADCAST: base = SKD_STRING("subgroupBroadcast"); break;
	case SKD_IR_SIMDBROADCASTFIRST: base = SKD_STRING("subgroupBroadcastFirst"); break;
	case SKD_IR_SIMDSHUFFLE: base = SKD_STRING("subgroupShuffle"); break;
	case SKD_IR_SIMDSHUFFLEXOR: base = SKD_STRING("subgroupShuffleXor"); break;
	case SKD_IR_SIMDSHUFFLEUP: base = SKD_STRING("subgroupShuffleUp"); break;
	case SKD_IR_SIMDSHUFFLEDOWN: base = SKD_STRING("subgroupShuffleDown"); break;
	case SKD_IR_QUADBROADCAST: base = SKD_STRING("quadBroadcast"); break;
	case SKD_IR_QUADSWAP: {
		static const SKDString SWAPS[3] = {
			SKD_STRING_INIT("quadSwapX"), SKD_STRING_INIT("quadSwapY"),
			SKD_STRING_INIT("quadSwapDiagonal")
		};
		skd_fmt(stream, "{}(", SWAPS[skd_ir_index(inst, 1)]);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print_char(stream, ')');
		return;
	}
	case SKD_IR_SIMDIADD: case SKD_IR_SIMDFADD: base = SKD_STRING("Add"); break;
	case SKD_IR_SIMDIMUL: case SKD_IR_SIMDFMUL: base = SKD_STRING("Mul"); break;
	case SKD_IR_SIMDIMIN: case SKD_IR_SIMDUMIN: case SKD_IR_SIMDFMIN: base = SKD_STRING("Min"); break;
	case SKD_IR_SIMDIMAX: case SKD_IR_SIMDUMAX: case SKD_IR_SIMDFMAX: base = SKD_STRING("Max"); break;
	case SKD_IR_SIMDBAND: base = SKD_STRING("And"); break;
	case SKD_IR_SIMDBOR: base = SKD_STRING("Or"); break;
	case SKD_IR_SIMDBXOR: base = SKD_STRING("Xor"); break;
	default:
		skd_wgsl_fail(wgsl, "WGSL does not support subgroup op '{}'", SKD_IR_OPCODES[opcode].name);
	}
	if (scan) {
		const SKDUint32 op = skd_ir_index(inst, 1);
		if (skd_slice_length(skd_ir_operands(inst)) == 3) {
			skd_wgsl_fail(wgsl, "WGSL does not support clustered subgroup ops");
		}
		const SKDString prefix = op == 1
			? SKD_STRING("subgroupInclusive")
			: (op == 2 ? SKD_STRING("subgroupExclusive") : SKD_STRING("subgroup"));
		skd_fmt(stream, "{}{}(", prefix, base);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print_char(stream, ')');
		return;
	}
	skd_fmt(stream, "{}(", base);
	skd_wgsl_operands(wgsl, stream, inst);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_binary(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst, SKDString op) {
	const SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
	const SKDType* const l = skd_wgsl_operand_type(wgsl, inst, first);
	const SKDType* const r = skd_wgsl_operand_type(wgsl, inst, first + 1);
	const SKDBool splat = l->kind != SKD_TYPE_KIND_MATRIX && r->kind != SKD_TYPE_KIND_MATRIX;
	const SKDType* const wide = l->kind == SKD_TYPE_KIND_VECTOR ? l : r;
	skd_stream_print_char(stream, '(');
	if (splat && wide->kind == SKD_TYPE_KIND_VECTOR && l->kind != SKD_TYPE_KIND_VECTOR) {
		skd_wgsl_splat(wgsl, stream, inst, first, wide);
	} else {
		skd_wgsl_operand(wgsl, stream, inst, first);
	}
	skd_fmt(stream, " {} ", op);
	if (splat && wide->kind == SKD_TYPE_KIND_VECTOR && r->kind != SKD_TYPE_KIND_VECTOR) {
		skd_wgsl_splat(wgsl, stream, inst, first + 1, wide);
	} else {
		skd_wgsl_operand(wgsl, stream, inst, first + 1);
	}
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_compare(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst, SKDString op)
{
	const SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
	const SKDType* const l = skd_wgsl_operand_type(wgsl, inst, first);
	const SKDType* const r = skd_wgsl_operand_type(wgsl, inst, first + 1);
	const SKDType* const wide = l->kind == SKD_TYPE_KIND_VECTOR ? l : r;
	skd_stream_print_char(stream, '(');
	skd_wgsl_splat(wgsl, stream, inst, first, wide);
	skd_fmt(stream, " {} ", op);
	skd_wgsl_splat(wgsl, stream, inst, first + 1, wide);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_call_builtin(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                  SKDString name)
{
	skd_fmt(stream, "{}(", name);
	skd_wgsl_operands(wgsl, stream, inst);
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_call_splat(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                SKDString name, const SKDType* like)
{
	const SKDLength first = skd_ir_names_type(skd_ir_opcode(inst));
	skd_fmt(stream, "{}(", name);
	for (SKDLength n = skd_slice_length(skd_ir_operands(inst)), i = first; i < n; i++) {
		skd_wgsl_separate(stream, i - first);
		skd_wgsl_splat(wgsl, stream, inst, i, like);
	}
	skd_stream_print_char(stream, ')');
}

static void skd_wgsl_classify(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                              SKDBool is_inf)
{
	const SKDType* const src = skd_wgsl_operand_type(wgsl, inst, 1);
	const SKDScalarType sc = skd_type_scalar_of(src);
	const SKDBool vec = src->kind == SKD_TYPE_KIND_VECTOR;
	const SKDUint32 lanes = skd_type_lanes(src);
	if (sc.bits == 16) {
		wgsl->uses_f16 = true;
		if (is_inf) {
			wgsl->needs_isinf_f16 = true;
		} else {
			wgsl->needs_isnan_f16 = true;
		}
		if (vec) {
			skd_fmt(stream, "vec{}<bool>(", lanes);
			for (SKDUint32 i = 0; i < lanes; i++) {
				skd_wgsl_separate(stream, i);
				skd_fmt(stream, "skd_{}_f16(", is_inf ? SKD_STRING("isinf") : SKD_STRING("isnan"));
				skd_wgsl_operand(wgsl, stream, inst, 1);
				skd_fmt(stream, ".{})", skd_wgsl_lane(i));
			}
			skd_stream_print_char(stream, ')');
		} else {
			skd_fmt(stream, "skd_{}_f16(", is_inf ? SKD_STRING("isinf") : SKD_STRING("isnan"));
			skd_wgsl_operand(wgsl, stream, inst, 1);
			skd_stream_print_char(stream, ')');
		}
		return;
	}
	if (vec) {
		skd_fmt(stream, "((bitcast<vec{}<u32>>(", lanes);
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_fmt(stream, ") & vec{}<u32>(0x7fffffffu)) {} vec{}<u32>(0x7f800000u))",
			lanes, is_inf ? SKD_STRING("==") : SKD_STRING(">"), lanes);
	} else {
		skd_stream_print(stream, SKD_STRING("((bitcast<u32>("));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_fmt(stream, ") & 0x7fffffffu) {} 0x7f800000u)",
			is_inf ? SKD_STRING("==") : SKD_STRING(">"));
	}
}

static void skd_wgsl_print_shift(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst,
                                 SKDString op)
{
	const SKDType* const lhs = skd_wgsl_operand_type(wgsl, inst, 0);
	const SKDType* const rhs = skd_wgsl_operand_type(wgsl, inst, 1);
	skd_stream_print_char(stream, '(');
	skd_wgsl_operand(wgsl, stream, inst, 0);
	skd_fmt(stream, " {} ", op);
	if (lhs->kind == SKD_TYPE_KIND_VECTOR && rhs->kind != SKD_TYPE_KIND_VECTOR) {
		skd_fmt(stream, "vec{}<u32>(", skd_type_lanes(lhs));
		skd_wgsl_cast_int(wgsl, stream, inst, 1, true);
		skd_stream_print_char(stream, ')');
	} else {
		skd_wgsl_cast_int(wgsl, stream, inst, 1, true);
	}
	skd_stream_print_char(stream, ')');
}

static SKDString skd_wgsl_ensure_select_helper(SKDWGSL* wgsl, const SKDType* type) {
	SKDBufferStream tb;
	SKDStream* const ts = skd_acquire_scratch_stream(wgsl->base.ctx, &tb);
	skd_wgsl_type(wgsl, ts, type, SKD_WGSL_STRUCT_VALUE);
	SKDString tname;
	skd_buffer_stream_result(&tb, &tname);

	SKDBufferStream nb;
	SKDStream* const ns = skd_acquire_scratch_stream(wgsl->base.ctx, &nb);
	skd_stream_print(ns, SKD_STRING("skd_select_"));
	skd_wgsl_print_ident(ns, tname);
	SKDString key;
	skd_buffer_stream_result(&nb, &key);
	for skd_vec_each(const SKDString, existing, wgsl->conv_helpers) {
		if (skd_string_equal(*existing, key)) {
			skd_release_scratch_stream(wgsl->base.ctx, &nb);
			skd_release_scratch_stream(wgsl->base.ctx, &tb);
			return *existing;
		}
	}
	SKDString fname;
	skd_slice_clone(wgsl->base.ctx, &fname, &wgsl->text->allocator, key);
	skd_vec_push(wgsl->base.ctx, wgsl->conv_helpers, fname);
	skd_fmt(wgsl->helpers,
		"fn {}(f: {}, t: {}, c: bool) -> {} {{\n"
		"\tif (c) {{ return t; }}\n"
		"\treturn f;\n"
		"}}\n\n",
		fname, tname, tname, tname);
	skd_release_scratch_stream(wgsl->base.ctx, &nb);
	skd_release_scratch_stream(wgsl->base.ctx, &tb);
	return fname;
}

static void skd_wgsl_expression(SKDWGSL* wgsl, SKDStream* stream, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDType* const type = skd_wgsl_type_of(wgsl, skd_ir_result(inst));
	switch (opcode) {
	case SKD_IR_IADD: case SKD_IR_FADD: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("+")); return;
	case SKD_IR_ISUB: case SKD_IR_FSUB: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("-")); return;
	case SKD_IR_IMUL: case SKD_IR_FMUL: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("*")); return;
	case SKD_IR_IDIV: case SKD_IR_UDIV: case SKD_IR_FDIV:
		skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("/"));
		return;
	case SKD_IR_IREM: case SKD_IR_UREM: case SKD_IR_FREM:
		skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("%"));
		return;
	case SKD_IR_BAND: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("&")); return;
	case SKD_IR_BOR:  skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("|")); return;
	case SKD_IR_BXOR: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("^")); return;
	case SKD_IR_ISHL:
		skd_wgsl_print_shift(wgsl, stream, inst, SKD_STRING("<<"));
		return;
	case SKD_IR_ISHR: case SKD_IR_USHR:
		skd_wgsl_print_shift(wgsl, stream, inst, SKD_STRING(">>"));
		return;
	case SKD_IR_INEG: case SKD_IR_FNEG:
		skd_stream_print(stream, SKD_STRING("(-("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING("))"));
		return;
	case SKD_IR_BNOT:
		skd_stream_print(stream, SKD_STRING("(~("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING("))"));
		return;
	case SKD_IR_LNOT:
		skd_stream_print(stream, SKD_STRING("(!("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING("))"));
		return;
	case SKD_IR_LAND: case SKD_IR_LOR:
		if (type->kind == SKD_TYPE_KIND_VECTOR) {
			const SKDUint32 lanes = skd_type_lanes(type);
			const SKDString op = opcode == SKD_IR_LAND ? SKD_STRING("&&") : SKD_STRING("||");
			skd_fmt(stream, "vec{}<bool>(", lanes);
			for (SKDUint32 i = 0; i < lanes; i++) {
				skd_wgsl_separate(stream, i);
				skd_stream_print_char(stream, '(');
				skd_wgsl_operand(wgsl, stream, inst, 0);
				if (skd_wgsl_operand_type(wgsl, inst, 0)->kind == SKD_TYPE_KIND_VECTOR) {
					skd_fmt(stream, ".{}", skd_wgsl_lane(i));
				}
				skd_fmt(stream, " {} ", op);
				skd_wgsl_operand(wgsl, stream, inst, 1);
				if (skd_wgsl_operand_type(wgsl, inst, 1)->kind == SKD_TYPE_KIND_VECTOR) {
					skd_fmt(stream, ".{}", skd_wgsl_lane(i));
				}
				skd_stream_print_char(stream, ')');
			}
			skd_stream_print_char(stream, ')');
		} else {
			skd_wgsl_binary(wgsl, stream, inst,
				opcode == SKD_IR_LAND ? SKD_STRING("&&") : SKD_STRING("||"));
		}
		return;
	case SKD_IR_IEQ: case SKD_IR_FEQ: case SKD_IR_BEQ:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING("=="));
		return;
	case SKD_IR_INE: case SKD_IR_FNE: case SKD_IR_BNE:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING("!="));
		return;
	case SKD_IR_ILT: case SKD_IR_ULT: case SKD_IR_FLT:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING("<"));
		return;
	case SKD_IR_ILEQ: case SKD_IR_ULEQ: case SKD_IR_FLEQ:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING("<="));
		return;
	case SKD_IR_IGT: case SKD_IR_UGT: case SKD_IR_FGT:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING(">"));
		return;
	case SKD_IR_IGEQ: case SKD_IR_UGEQ: case SKD_IR_FGEQ:
		skd_wgsl_compare(wgsl, stream, inst, SKD_STRING(">="));
		return;
	case SKD_IR_SELECT:
		if (type->kind != SKD_TYPE_KIND_SCALAR && type->kind != SKD_TYPE_KIND_VECTOR
		 && type->kind != SKD_TYPE_KIND_ENUM && type->kind != SKD_TYPE_KIND_DOMAIN)
		{
			const SKDString helper = skd_wgsl_ensure_select_helper(wgsl, type);
			skd_fmt(stream, "{}(", helper);
			skd_wgsl_operand(wgsl, stream, inst, 2);
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, 1);
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_operand(wgsl, stream, inst, 0);
			skd_stream_print_char(stream, ')');
			return;
		}
		// WGSL select(false_val, true_val, cond) reverses condition position.
		skd_stream_print(stream, SKD_STRING("select("));
		skd_wgsl_splat(wgsl, stream, inst, 2, type);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_splat(wgsl, stream, inst, 1, type);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print_char(stream, ')');
		return;
	case SKD_IR_FCANONICALIZE: skd_wgsl_operand(wgsl, stream, inst, 0); return;
	case SKD_IR_CONVERT:
		skd_wgsl_cast_type(wgsl, stream, type, skd_wgsl_operand_type(wgsl, inst, 1),
			skd_ir_operand(inst, 1));
		return;
	case SKD_IR_BITCAST:
		skd_stream_print(stream, SKD_STRING("bitcast<"));
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print(stream, SKD_STRING(">("));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print_char(stream, ')');
		return;
	case SKD_IR_CONSTRUCT:
		skd_wgsl_type(wgsl, stream, type, SKD_WGSL_STRUCT_VALUE);
		skd_stream_print_char(stream, '(');
		skd_wgsl_operands(wgsl, stream, inst);
		skd_stream_print_char(stream, ')');
		return;
	case SKD_IR_EXTRACT: {
		const SKDType* const from = skd_wgsl_operand_type(wgsl, inst, 0);
		const SKDBool lit = skd_ir_is_literal_at(inst, 1);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		if (from->kind == SKD_TYPE_KIND_STRUCT) {
			skd_stream_print_char(stream, '.');
			skd_wgsl_print_field(stream, skd_ir_index(inst, 1));
		} else if (from->kind == SKD_TYPE_KIND_VECTOR && lit) {
			skd_fmt(stream, ".{}", skd_wgsl_lane(skd_ir_index(inst, 1)));
		} else if (lit) {
			skd_fmt(stream, "[{}]", skd_ir_index(inst, 1));
		} else {
			skd_fmt(stream, "[r{}]", skd_ir_index(inst, 1));
		}
		return;
	}
	case SKD_IR_SHUFFLE:
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print_char(stream, '.');
		for (SKDUint32 n = skd_type_lanes(type), i = 0; i < n; i++) {
			skd_stream_print(stream, skd_wgsl_lane((skd_ir_index(inst, 1) >> (i * 2)) & 3));
		}
		return;
	case SKD_IR_LOAD: skd_wgsl_emit_load(wgsl, stream, inst); return;
	case SKD_IR_INPUT: {
		const SKDUint32 ctx_id = skd_ir_index(inst, 0);
		if (ctx_id == SKD_IR_CONTEXT_WORKGROUPSIZE) {
			const SKDUint32* const wg = wgsl->base.entry->workgroup;
			skd_fmt(stream, "vec3<u32>({}u, {}u, {}u)", wg[0], wg[1], wg[2]);
			return;
		}
		if (SKD_WGSL_CONTEXTS[ctx_id].subgroup) {
			wgsl->uses_subgroups = true;
		}
		if (SKD_WGSL_CONTEXTS[ctx_id].primitive_index) {
			wgsl->uses_primitive_index = true;
		}
		if (skd_string_length(SKD_WGSL_CONTEXTS[ctx_id].name) == 0) {
			skd_wgsl_fail(wgsl, "WGSL does not support context builtin '{}'",
				skd_ir_context_row((SKDIRContext)ctx_id)->name);
		}
		if (SKD_WGSL_CONTEXTS[ctx_id].to_i32) {
			skd_fmt(stream, "i32(skd_ctx_{})", ctx_id);
		} else {
			skd_fmt(stream, "skd_ctx_{}", ctx_id);
		}
		return;
	}
	case SKD_IR_ISNAN: skd_wgsl_classify(wgsl, stream, inst, false); return;
	case SKD_IR_ISINF: skd_wgsl_classify(wgsl, stream, inst, true); return;
	case SKD_IR_ISHELPERLANE:
		skd_wgsl_fail(wgsl, "WGSL does not support helper lane queries");
		return;
	case SKD_IR_IMIN: case SKD_IR_UMIN: case SKD_IR_FMIN:
		skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("min"), type);
		return;
	case SKD_IR_IMAX: case SKD_IR_UMAX: case SKD_IR_FMAX:
		skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("max"), type);
		return;
	case SKD_IR_FABS: case SKD_IR_IABS:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("abs"));
		return;
	case SKD_IR_FSIGN: case SKD_IR_ISIGN:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("sign"));
		return;
	case SKD_IR_FFLOOR: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("floor")); return;
	case SKD_IR_FTRUNC: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("trunc")); return;
	case SKD_IR_FROUND: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("round")); return;
	case SKD_IR_FCEIL: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("ceil")); return;
	case SKD_IR_FFRACT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("fract")); return;
	case SKD_IR_FMA: skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("fma"), type); return;
	case SKD_IR_FRADIANS: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("radians")); return;
	case SKD_IR_FDEGREES: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("degrees")); return;
	case SKD_IR_FSIN: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("sin")); return;
	case SKD_IR_FCOS: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("cos")); return;
	case SKD_IR_FTAN: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("tan")); return;
	case SKD_IR_FASIN: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("asin")); return;
	case SKD_IR_FACOS: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("acos")); return;
	case SKD_IR_FATAN: case SKD_IR_FATAN2:
		skd_wgsl_call_builtin(wgsl, stream, inst,
			opcode == SKD_IR_FATAN ? SKD_STRING("atan") : SKD_STRING("atan2"));
		return;
	case SKD_IR_FSINH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("sinh")); return;
	case SKD_IR_FCOSH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("cosh")); return;
	case SKD_IR_FTANH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("tanh")); return;
	case SKD_IR_FASINH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("asinh")); return;
	case SKD_IR_FACOSH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("acosh")); return;
	case SKD_IR_FATANH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("atanh")); return;
	case SKD_IR_FPOW: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pow")); return;
	case SKD_IR_FEXP: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("exp")); return;
	case SKD_IR_FLOG: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("log")); return;
	case SKD_IR_FEXP2: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("exp2")); return;
	case SKD_IR_FLOG2: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("log2")); return;
	case SKD_IR_FSQRT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("sqrt")); return;
	case SKD_IR_FRSQRT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("inverseSqrt")); return;
	case SKD_IR_FCLAMP: case SKD_IR_UCLAMP: case SKD_IR_ICLAMP:
		skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("clamp"), type);
		return;
	case SKD_IR_FSATURATE: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("saturate")); return;
	case SKD_IR_FMIX: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("mix")); return;
	case SKD_IR_FSTEP: skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("step"), type); return;
	case SKD_IR_FSMOOTHSTEP:
		skd_wgsl_call_splat(wgsl, stream, inst, SKD_STRING("smoothstep"), type);
		return;
	case SKD_IR_FLDEXP: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("ldexp")); return;
	case SKD_IR_FLENGTH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("length")); return;
	case SKD_IR_FDIST: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("distance")); return;
	case SKD_IR_FNORMALIZE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("normalize"));
		return;
	case SKD_IR_FFACEFORWARD:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("faceForward"));
		return;
	case SKD_IR_FREFLECT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("reflect")); return;
	case SKD_IR_FREFRACT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("refract")); return;
	case SKD_IR_FDOT: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dot")); return;
	case SKD_IR_FCROSS: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("cross")); return;
	case SKD_IR_MFDET: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("determinant")); return;
	case SKD_IR_MTRANSPOSE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("transpose"));
		return;
	case SKD_IR_MFMUL: skd_wgsl_binary(wgsl, stream, inst, SKD_STRING("*")); return;
	case SKD_IR_ANY: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("any")); return;
	case SKD_IR_ALL: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("all")); return;
	case SKD_IR_BCOUNT:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("countOneBits"));
		return;
	case SKD_IR_BREV:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("reverseBits"));
		return;
	case SKD_IR_ICLZ:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("countLeadingZeros"));
		return;
	case SKD_IR_ICTZ:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("countTrailingZeros"));
		return;
	case SKD_IR_ILSB:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("firstTrailingBit"));
		return;
	case SKD_IR_IMSB: case SKD_IR_UMSB:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("firstLeadingBit"));
		return;
	case SKD_IR_BFI:
		skd_stream_print(stream, SKD_STRING("insertBits("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_cast_int(wgsl, stream, inst, 2, true);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_cast_int(wgsl, stream, inst, 3, true);
		skd_stream_print_char(stream, ')');
		return;
	case SKD_IR_IBFE: case SKD_IR_UBFE:
		skd_stream_print(stream, SKD_STRING("extractBits("));
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_cast_int(wgsl, stream, inst, 1, true);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_cast_int(wgsl, stream, inst, 2, true);
		skd_stream_print_char(stream, ')');
		return;
	case SKD_IR_PACKSNORM4X8:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pack4x8snorm"));
		return;
	case SKD_IR_PACKUNORM4X8:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pack4x8unorm"));
		return;
	case SKD_IR_PACKSNORM2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pack2x16snorm"));
		return;
	case SKD_IR_PACKUNORM2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pack2x16unorm"));
		return;
	case SKD_IR_PACKHALF2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("pack2x16float"));
		return;
	case SKD_IR_UNPACKSNORM4X8:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("unpack4x8snorm"));
		return;
	case SKD_IR_UNPACKUNORM4X8:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("unpack4x8unorm"));
		return;
	case SKD_IR_UNPACKSNORM2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("unpack2x16snorm"));
		return;
	case SKD_IR_UNPACKUNORM2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("unpack2x16unorm"));
		return;
	case SKD_IR_UNPACKHALF2X16:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("unpack2x16float"));
		return;
	case SKD_IR_DPDX: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdx")); return;
	case SKD_IR_DPDY: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdy")); return;
	case SKD_IR_DPDXFINE: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdxFine")); return;
	case SKD_IR_DPDYFINE: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdyFine")); return;
	case SKD_IR_DPDXCOARSE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdxCoarse"));
		return;
	case SKD_IR_DPDYCOARSE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("dpdyCoarse"));
		return;
	case SKD_IR_FWIDTH: skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("fwidth")); return;
	case SKD_IR_FWIDTHFINE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("fwidthFine"));
		return;
	case SKD_IR_FWIDTHCOARSE:
		skd_wgsl_call_builtin(wgsl, stream, inst, SKD_STRING("fwidthCoarse"));
		return;
	case SKD_IR_SAMPLE: case SKD_IR_SAMPLELOD: case SKD_IR_GATHER:
	case SKD_IR_SAMPLECMP: case SKD_IR_SAMPLECMPLOD: case SKD_IR_GATHERCMP:
		skd_wgsl_sample(wgsl, stream, inst);
		return;
	case SKD_IR_QUERYSIZE: case SKD_IR_QUERYLEVELS: case SKD_IR_QUERYSAMPLES:
		skd_wgsl_query(wgsl, stream, inst);
		return;
	case SKD_IR_IMGLOAD: skd_wgsl_imgload(wgsl, stream, inst); return;
	default:
		if (SKD_IR_OPCODES[opcode].effect == SKD_IR_EFFECT_CONVERGENT) {
			skd_wgsl_subgroup(wgsl, stream, inst);
		} else {
			skd_wgsl_fail(wgsl, "WGSL target does not support '{}'", SKD_IR_OPCODES[opcode].name);
		}
	}
}

static void skd_wgsl_declare_var(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                                 SKDIRValue value)
{
	skd_stream_print_repeat(stream, '\t', frame->depth);
	skd_fmt(stream, "var r{}: ", value);
	skd_wgsl_type(wgsl, stream, skd_wgsl_type_of(wgsl, value), SKD_WGSL_STRUCT_VALUE);
	skd_stream_print(stream, SKD_STRING(";\n"));
}

static void skd_wgsl_declare_let(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                                 SKDIRValue value)
{
	skd_wgsl_touch_type(wgsl, skd_wgsl_type_of(wgsl, value));
	skd_stream_print_repeat(stream, '\t', frame->depth);
	skd_fmt(stream, "let r{} = ", value);
}

static void skd_wgsl_init_var(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                              SKDIRValue value)
{
	skd_wgsl_touch_type(wgsl, skd_wgsl_type_of(wgsl, value));
	skd_stream_print_repeat(stream, '\t', frame->depth);
	skd_fmt(stream, "var r{} = ", value);
}

static void skd_wgsl_fence(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                           SKDUint32 scope, SKDUint32 semantics)
{
	if (wgsl->base.entry->stage != SKD_IR_STAGE_COMPUTE) {
		return;
	}
	skd_gen_check_scope(&wgsl->base, scope, SKD_STATUS_GEN);
	if (semantics & SKD_IR_SEMANTICS_STORAGE) {
		skd_wgsl_line(stream, frame, "storageBarrier();\n");
	}
	if (semantics & SKD_IR_SEMANTICS_WORKGROUP) {
		skd_wgsl_line(stream, frame, "workgroupBarrier();\n");
	}
	if (semantics & SKD_IR_SEMANTICS_IMAGE) {
		skd_wgsl_line(stream, frame, "textureBarrier();\n");
	}
}

static void skd_wgsl_barrier(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                             const SKDIRInst* inst)
{
	const SKDBool control = skd_ir_opcode(inst) == SKD_IR_BARRIER;
	const SKDUint32 execution = skd_ir_index(inst, 0);
	const SKDUint32 scope = skd_ir_index(inst, control);
	const SKDUint32 semantics = skd_ir_index(inst, control + 1u);
	if (!control) {
		skd_wgsl_fence(wgsl, stream, frame, scope, semantics);
		return;
	}
	skd_gen_check_scope(&wgsl->base, execution, SKD_STATUS_GEN);
	if (execution == SKD_IR_SCOPE_SIMDGROUP) {
		wgsl->uses_subgroups = true;
		skd_wgsl_line(stream, frame, "subgroupBarrier();\n");
		return;
	}
	if (semantics & SKD_IR_SEMANTICS_STORAGE) {
		skd_wgsl_line(stream, frame, "storageBarrier();\n");
	}
	if (semantics & SKD_IR_SEMANTICS_IMAGE) {
		skd_wgsl_line(stream, frame, "textureBarrier();\n");
	}
	skd_wgsl_line(stream, frame, "workgroupBarrier();\n");
}

static void skd_wgsl_atomic(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                            const SKDIRInst* inst)
{
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDIRValue result = skd_ir_result(inst);
	const SKDIRInst* const source = skd_ir_value_def(wgsl->base.function, skd_ir_index(inst, 0));
	if (source && skd_ir_opcode(source) == SKD_IR_TEXEL) {
		skd_wgsl_fail(wgsl, "WGSL does not support image atomics");
	}
	const SKDType* const target = skd_type_nonref(skd_wgsl_operand_type(wgsl, inst, 0));
	const SKDScalarType sc = skd_type_scalar_of(target);
	if (sc.bits != 32 || sc.kind == SKD_SCALAR_KIND_FLOAT) {
		skd_wgsl_fail(wgsl, "WGSL only supports 32-bit integer atomics");
	}
	if (result) {
		skd_wgsl_declare_let(wgsl, stream, frame, result);
	} else {
		skd_stream_print_repeat(stream, '\t', frame->depth);
	}
	if (opcode == SKD_IR_ATOMICLOAD) {
		skd_stream_print(stream, SKD_STRING("atomicLoad(&"));
		skd_wgsl_reference(wgsl, stream, skd_ir_index(inst, 0));
		skd_stream_print_char(stream, ')');
	} else if (opcode == SKD_IR_ATOMICSTORE) {
		skd_stream_print(stream, SKD_STRING("atomicStore(&"));
		skd_wgsl_reference(wgsl, stream, skd_ir_index(inst, 0));
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print_char(stream, ')');
	} else if (opcode == SKD_IR_ATOMICCMPXCHG) {
		skd_stream_print(stream, SKD_STRING("atomicCompareExchangeWeak(&"));
		skd_wgsl_reference(wgsl, stream, skd_ir_index(inst, 0));
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 2);
		skd_stream_print(stream, SKD_STRING(").old_value"));
	} else {
		SKDString name = SKD_STRING("");
		switch (opcode) {
		case SKD_IR_ATOMICXCHG: name = SKD_STRING("atomicExchange"); break;
		case SKD_IR_ATOMICIADD: name = SKD_STRING("atomicAdd"); break;
		case SKD_IR_ATOMICISUB: name = SKD_STRING("atomicSub"); break;
		case SKD_IR_ATOMICIMIN: case SKD_IR_ATOMICUMIN: name = SKD_STRING("atomicMin"); break;
		case SKD_IR_ATOMICIMAX: case SKD_IR_ATOMICUMAX: name = SKD_STRING("atomicMax"); break;
		case SKD_IR_ATOMICBAND: name = SKD_STRING("atomicAnd"); break;
		case SKD_IR_ATOMICBOR:  name = SKD_STRING("atomicOr"); break;
		case SKD_IR_ATOMICBXOR: name = SKD_STRING("atomicXor"); break;
		default:
			skd_wgsl_fail(wgsl, "WGSL does not support atomic op '{}'", SKD_IR_OPCODES[opcode].name);
		}
		skd_fmt(stream, "{}(&", name);
		skd_wgsl_reference(wgsl, stream, skd_ir_index(inst, 0));
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 1);
		skd_stream_print_char(stream, ')');
	}
	skd_stream_print(stream, SKD_STRING(";\n"));
}

static void skd_wgsl_assign_phis(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                                 const SKDIRInsts* phis, SKDLength edge)
{
	if (skd_slice_length(*phis) <= 1) {
		for skd_slice_each(const SKDIRSlot, slot, *phis) {
			const SKDIRInst* const phi = slot->inst;
			const SKDIRValue to = skd_ir_result(phi);
			if (skd_ir_is_literal_at(phi, edge) || to != skd_ir_index(phi, edge)) {
				skd_wgsl_line(stream, frame, "r{} = ", to);
				skd_wgsl_operand_end(wgsl, stream, phi, edge);
			}
		}
		return;
	}
	wgsl->stamp++;
	SKDBool clash = false;
	for skd_slice_enumerate(i, *phis) {
		const SKDIRValue to = skd_ir_result(skd_slice_load(*phis, i).inst);
		wgsl->stamps[to] = wgsl->stamp;
		wgsl->places[to] = i;
	}
	for skd_slice_enumerate(i, *phis) {
		const SKDIRInst* const phi = skd_slice_load(*phis, i).inst;
		if (!skd_ir_is_literal_at(phi, edge)) {
			const SKDIRValue from = skd_ir_index(phi, edge);
			if (wgsl->stamps[from] == wgsl->stamp && wgsl->places[from] != i) {
				clash = true;
				break;
			}
		}
	}
	if (!clash) {
		for skd_slice_each(const SKDIRSlot, slot, *phis) {
			const SKDIRInst* const phi = slot->inst;
			const SKDIRValue to = skd_ir_result(phi);
			if (skd_ir_is_literal_at(phi, edge) || to != skd_ir_index(phi, edge)) {
				skd_wgsl_line(stream, frame, "r{} = ", to);
				skd_wgsl_operand_end(wgsl, stream, phi, edge);
			}
		}
		return;
	}
	const SKDUint32 batch = ++wgsl->temp_id;
	for skd_slice_each(const SKDIRSlot, slot, *phis) {
		const SKDIRInst* const phi = slot->inst;
		const SKDIRValue to = skd_ir_result(phi);
		skd_wgsl_touch_type(wgsl, skd_wgsl_operand_type(wgsl, phi, edge));
		skd_wgsl_line(stream, frame, "let pc_{}_{} = ", batch, to);
		skd_wgsl_operand_end(wgsl, stream, phi, edge);
	}
	for skd_slice_each(const SKDIRSlot, slot, *phis) {
		const SKDIRValue to = skd_ir_result(slot->inst);
		skd_wgsl_line(stream, frame, "r{} = pc_{}_{};\n", to, batch, to);
	}
}

static void skd_wgsl_return(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                            const SKDIRInst* inst)
{
	const SKDLength count = skd_slice_length(skd_ir_operands(inst));
	if (!frame->main) {
		if (count == 0) {
			skd_wgsl_line(stream, frame, "return;\n");
		} else if (count == 1) {
			skd_wgsl_line(stream, frame, "return ");
			skd_wgsl_operand_end(wgsl, stream, inst, 0);
		} else {
			skd_wgsl_line(stream, frame, "return Ret_{}(", frame->fn_id);
			for (SKDLength i = 0; i < count; i++) {
				skd_wgsl_separate(stream, i);
				skd_wgsl_operand(wgsl, stream, inst, i);
			}
			skd_stream_print(stream, SKD_STRING(");\n"));
		}
		return;
	}
	const SKDIRBindings outputs = frame->function->outputs;
	if (skd_slice_length(outputs) == 0) {
		skd_wgsl_line(stream, frame, "return;\n");
		return;
	}
	skd_wgsl_line(stream, frame, "var skd_out: EntryOut;\n");
	for skd_slice_enumerate(i, outputs) {
		const SKDIRBinding b = skd_slice_load(outputs, i);
		if (b.kind == SKD_IR_BIND_BUILTIN
		 && (b.number == SKD_IR_BUILTIN_POINTSIZE || b.number == SKD_IR_BUILTIN_CULLDISTANCE
		  || b.number == SKD_IR_BUILTIN_VIEWPORTID || b.number == SKD_IR_BUILTIN_LAYER))
		{
			continue;
		}
		skd_wgsl_line(stream, frame, "skd_out.out_{} = ", i);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_fmt(stream, ".f_{};\n", i);
	}
	skd_wgsl_line(stream, frame, "return skd_out;\n");
}

static void skd_wgsl_call(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                          const SKDIRInst* inst)
{
	const SKDIRValues operands = skd_ir_operands(inst);
	const SKDIRValue result = skd_ir_result(inst);
	const SKDUint32 callee_id = skd_ir_index(inst, 0);
	const SKDIRFunction* const callee = skd_slice_load(wgsl->base.module->functions, callee_id);
	const SKDTypes params = skd_type_params(callee->symbol.type);
	const SKDUint32 n_results = skd_ir_result_count(wgsl->base.module, frame->function, inst);
	const SKDBool multi = n_results > 1;
	const SKDUint32 tmp = multi ? ++wgsl->temp_id : 0;
	if (multi) {
		skd_wgsl_line(stream, frame, "let ret_{} = ", tmp);
	} else if (n_results == 1) {
		skd_wgsl_declare_let(wgsl, stream, frame, result);
	} else {
		skd_stream_print_repeat(stream, '\t', frame->depth);
	}
	skd_fmt(stream, "{}(", wgsl->fn_names[callee_id]);
	SKDLength arg_n = 0;
	for skd_slice_enumerate(i, params) {
		const SKDType* const pt = skd_slice_load(params, i);
		const SKDIRValue opv = skd_slice_load(operands, i + 1);
		skd_wgsl_separate(stream, arg_n++);
		if (pt->kind == SKD_TYPE_KIND_REF) {
			const SKDIRInst* const def = skd_slice_addr(frame->function->values, opv)->def;
			if (!def && skd_wgsl_type_of(wgsl, opv)->kind == SKD_TYPE_KIND_REF) {
				skd_fmt(stream, "r{}", opv);
			} else {
				skd_stream_print_char(stream, '&');
				skd_wgsl_reference(wgsl, stream, opv);
			}
		} else if (pt->kind == SKD_TYPE_KIND_IMAGE && !skd_type_is_image(pt)) {
			skd_wgsl_print_image_pair(wgsl, stream, opv, false);
			skd_stream_print(stream, SKD_STRING(", "));
			skd_wgsl_print_image_pair(wgsl, stream, opv, true);
		} else {
			skd_wgsl_operand(wgsl, stream, inst, i + 1);
		}
	}
	const SKDUint64 ctx_mask = wgsl->fn_contexts[callee_id];
	for (SKDUint32 c = 0; c < 64; c++) {
		if ((ctx_mask >> c) & 1) {
			skd_wgsl_separate(stream, arg_n++);
			skd_fmt(stream, "skd_ctx_{}", c);
		}
	}
	skd_stream_print(stream, SKD_STRING(");\n"));
	if (multi) {
		for (SKDUint32 i = 0; i < n_results; i++) {
			skd_wgsl_declare_let(wgsl, stream, frame, result + i);
			skd_fmt(stream, "ret_{}.m_{};\n", tmp, i);
		}
	}
}

static void skd_wgsl_block(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                           const SKDIRBlock* block);

static void skd_wgsl_if(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                        const SKDIRBlock* block, SKDLength index)
{
	const SKDIRInst* const inst = skd_slice_addr(block->insts, index)->inst;
	const SKDIRBlock* const then_b = skd_ir_block(frame->function, inst, 0);
	const SKDIRBlock* const else_b = skd_ir_block(frame->function, inst, 1);
	SKDWGSLFrame inner = *frame;
	inner.depth = frame->depth + 1;
	const SKDLength n_joins = skd_ir_count_phis(block, index + 1);
	inner.joins = skd_agg(SKDIRInsts){ skd_slice_addr(block->insts, index + 1), n_joins };
	for skd_slice_each(const SKDIRSlot, join, inner.joins) {
		skd_wgsl_declare_var(wgsl, stream, frame, skd_ir_result(join->inst));
	}
	skd_wgsl_line(stream, frame, "if (");
	skd_wgsl_operand(wgsl, stream, inst, 0);
	skd_stream_print(stream, SKD_STRING(") {\n"));
	inner.arm = 0;
	skd_wgsl_block(wgsl, stream, &inner, then_b);
	if (skd_slice_length(else_b->insts) != 1 || skd_slice_length(inner.joins) != 0
	 || skd_ir_opcode(skd_slice_data(else_b->insts)->inst) != SKD_IR_YIELD)
	{
		skd_wgsl_line(stream, frame, "}} else {{\n");
		inner.arm = 1;
		skd_wgsl_block(wgsl, stream, &inner, else_b);
	}
	skd_wgsl_line(stream, frame, "}}\n");
}

static void skd_wgsl_loop(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                          const SKDIRBlock* block, SKDLength index)
{
	const SKDIRInst* const inst = skd_slice_addr(block->insts, index)->inst;
	const SKDIRBlock* const body = skd_ir_block(frame->function, inst, 0);
	SKDWGSLFrame inner = *frame;
	inner.depth = frame->depth + 1;
	inner.loop = inst;
	const SKDLength n_exits = skd_ir_count_phis(block, index + 1);
	inner.exits = skd_agg(SKDIRInsts){ skd_slice_addr(block->insts, index + 1), n_exits };
	for (SKDLength n = skd_ir_count_phis(body, 0), i = 0; i < n; i++) {
		const SKDIRInst* const head = skd_slice_addr(body->insts, i)->inst;
		skd_wgsl_init_var(wgsl, stream, frame, skd_ir_result(head));
		skd_wgsl_operand_end(wgsl, stream, head, 0);
	}
	for skd_slice_each(const SKDIRSlot, exit, inner.exits) {
		skd_wgsl_declare_var(wgsl, stream, frame, skd_ir_result(exit->inst));
	}
	skd_wgsl_line(stream, frame, "loop {{\n");
	skd_wgsl_block(wgsl, stream, &inner, body);
	skd_wgsl_line(stream, frame, "}}\n");
}

static void skd_wgsl_pair(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                          const SKDIRInst* inst)
{
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDIRValue result = skd_ir_result(inst);
	const SKDUint32 tmp = ++wgsl->temp_id;
	if (opcode == SKD_IR_FMODF) {
		skd_wgsl_line(stream, frame, "let pair_{} = modf(", tmp);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING(");\n"));
		skd_wgsl_declare_let(wgsl, stream, frame, result);
		skd_fmt(stream, "pair_{}.fract;\n", tmp);
		skd_wgsl_declare_let(wgsl, stream, frame, result + 1);
		skd_fmt(stream, "pair_{}.whole;\n", tmp);
	} else if (opcode == SKD_IR_FFREXP) {
		skd_wgsl_line(stream, frame, "let pair_{} = frexp(", tmp);
		skd_wgsl_operand(wgsl, stream, inst, 0);
		skd_stream_print(stream, SKD_STRING(");\n"));
		skd_wgsl_declare_let(wgsl, stream, frame, result);
		skd_fmt(stream, "pair_{}.fract;\n", tmp);
		skd_wgsl_declare_let(wgsl, stream, frame, result + 1);
		skd_fmt(stream, "pair_{}.exp;\n", tmp);
	} else {
		const SKDBool is_signed = opcode == SKD_IR_IMULE;
		if (is_signed) {
			wgsl->needs_mul_ext_i = true;
		} else {
			wgsl->needs_mul_ext_u = true;
		}
		const SKDType* const t = skd_wgsl_type_of(wgsl, result);
		const SKDString fn = is_signed ? SKD_STRING("skd_imul_ext") : SKD_STRING("skd_umul_ext");
		if (t->kind == SKD_TYPE_KIND_VECTOR) {
			const SKDUint32 lanes = skd_type_lanes(t);
			skd_wgsl_declare_var(wgsl, stream, frame, result);
			skd_wgsl_declare_var(wgsl, stream, frame, result + 1);
			for (SKDUint32 i = 0; i < lanes; i++) {
				skd_wgsl_line(stream, frame, "let me_{}_{} = {}(", tmp, i, fn);
				skd_wgsl_operand(wgsl, stream, inst, 0);
				skd_fmt(stream, ".{}, ", skd_wgsl_lane(i));
				skd_wgsl_operand(wgsl, stream, inst, 1);
				skd_fmt(stream, ".{});\n", skd_wgsl_lane(i));
				skd_wgsl_line(stream, frame, "r{}.{} = me_{}_{}.lo;\n", result, skd_wgsl_lane(i), tmp, i);
				skd_wgsl_line(stream, frame, "r{}.{} = me_{}_{}.hi;\n",
					result + 1, skd_wgsl_lane(i), tmp, i);
			}
		} else {
			skd_wgsl_line(stream, frame, "let me_{} = {}(", tmp, fn);
			skd_wgsl_operands(wgsl, stream, inst);
			skd_stream_print(stream, SKD_STRING(");\n"));
			skd_wgsl_declare_let(wgsl, stream, frame, result);
			skd_fmt(stream, "me_{}.lo;\n", tmp);
			skd_wgsl_declare_let(wgsl, stream, frame, result + 1);
			skd_fmt(stream, "me_{}.hi;\n", tmp);
		}
	}
}

static void skd_wgsl_statement(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                               const SKDIRBlock* block, SKDLength index)
{
	const SKDIRInst* const inst = skd_slice_addr(block->insts, index)->inst;
	const SKDIRValues operands = skd_ir_operands(inst);
	const SKDIRValue result = skd_ir_result(inst);
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	switch (opcode) {
	case SKD_IR_NOP: case SKD_IR_GLOBAL: case SKD_IR_ACCESS:
	case SKD_IR_TEXEL: case SKD_IR_PHI: case SKD_IR_BR: case SKD_IR_SAMPLED:
		break;
	case SKD_IR_LAYER:
		skd_wgsl_fail(wgsl, "WGSL cannot take a single layer view here");
		break;
	case SKD_IR_UNDEF: case SKD_IR_ALLOCA:
		skd_wgsl_declare_var(wgsl, stream, frame, result);
		break;
	case SKD_IR_STORE:
		skd_wgsl_emit_store(wgsl, stream, frame, inst);
		break;
	case SKD_IR_IMGSTORE:
		skd_wgsl_line(stream, frame, "textureStore(");
		skd_wgsl_print_image_pair(wgsl, stream, skd_ir_index(inst, 0), false);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_print_coord(wgsl, stream, inst, 1,
			skd_wgsl_type_of(wgsl, skd_ir_index(inst, 0)), true, true);
		skd_stream_print(stream, SKD_STRING(", "));
		skd_wgsl_operand(wgsl, stream, inst, 2);
		skd_stream_print(stream, SKD_STRING(");\n"));
		break;
	case SKD_IR_CALL:
		skd_wgsl_call(wgsl, stream, frame, inst);
		break;
	case SKD_IR_FMODF: case SKD_IR_FFREXP: case SKD_IR_IMULE: case SKD_IR_UMULE:
		skd_wgsl_pair(wgsl, stream, frame, inst);
		break;
	case SKD_IR_INSERT: {
		const SKDType* const t = skd_wgsl_type_of(wgsl, result);
		const SKDBool lit = skd_ir_is_literal_at(inst, 2);
		skd_wgsl_init_var(wgsl, stream, frame, result);
		skd_wgsl_operand_end(wgsl, stream, inst, 0);
		skd_wgsl_line(stream, frame, "r{}", result);
		if (t->kind == SKD_TYPE_KIND_STRUCT) {
			skd_stream_print_char(stream, '.');
			skd_wgsl_print_field(stream, skd_ir_index(inst, 2));
		} else if (t->kind == SKD_TYPE_KIND_VECTOR && lit) {
			skd_fmt(stream, ".{}", skd_wgsl_lane(skd_ir_index(inst, 2)));
		} else if (lit) {
			skd_fmt(stream, "[{}]", skd_ir_index(inst, 2));
		} else {
			skd_fmt(stream, "[r{}]", skd_ir_index(inst, 2));
		}
		skd_stream_print(stream, SKD_STRING(" = "));
		skd_wgsl_operand_end(wgsl, stream, inst, 1);
		break;
	}
	case SKD_IR_IF: skd_wgsl_if(wgsl, stream, frame, block, index); break;
	case SKD_IR_LOOP: skd_wgsl_loop(wgsl, stream, frame, block, index); break;
	case SKD_IR_YIELD: skd_wgsl_assign_phis(wgsl, stream, frame, &frame->joins, frame->arm); break;
	case SKD_IR_BREAK:
		skd_wgsl_assign_phis(wgsl, stream, frame, &frame->exits, skd_ir_index(inst, 0));
		skd_wgsl_line(stream, frame, "break;\n");
		break;
	case SKD_IR_CONTINUE: {
		const SKDIRBlock* const body = skd_ir_block(frame->function, frame->loop, 0);
		const SKDIRInsts phis = { skd_slice_data(body->insts), skd_ir_count_phis(body, 0) };
		skd_wgsl_assign_phis(wgsl, stream, frame, &phis, skd_ir_index(inst, 0) + 1);
		skd_wgsl_line(stream, frame, "continue;\n");
		break;
	}
	case SKD_IR_RETURN: skd_wgsl_return(wgsl, stream, frame, inst); break;
	case SKD_IR_KILL: case SKD_IR_DEMOTE: skd_wgsl_line(stream, frame, "discard;\n"); break;
	case SKD_IR_BARRIER: case SKD_IR_FENCE: skd_wgsl_barrier(wgsl, stream, frame, inst); break;
	default:
		if (skd_ir_is_atomic(opcode)) {
			skd_wgsl_atomic(wgsl, stream, frame, inst);
		} else if (!result) {
			skd_wgsl_fail(wgsl, "WGSL target does not support '{}'", SKD_IR_OPCODES[opcode].name);
		} else if (wgsl->inlined && result < skd_slice_length(frame->function->values)
		        && wgsl->inlined[result] == inst)
		{
			break;
		} else {
			const SKDBool dyn_array = opcode == SKD_IR_EXTRACT
			                       && skd_wgsl_operand_type(wgsl, inst, 0)->kind == SKD_TYPE_KIND_ARRAY
			                       && !skd_ir_is_literal_at(inst, skd_slice_length(operands) - 1);
			if (dyn_array) {
				const SKDUint32 tmp = ++wgsl->temp_id;
				skd_wgsl_line(stream, frame, "var arr_{}: ", tmp);
				skd_wgsl_type(wgsl, stream, skd_wgsl_operand_type(wgsl, inst, 0), SKD_WGSL_STRUCT_VALUE);
				skd_stream_print(stream, SKD_STRING(" = "));
				skd_wgsl_operand_end(wgsl, stream, inst, 0);
				skd_wgsl_declare_let(wgsl, stream, frame, result);
				skd_fmt(stream, "arr_{}[r{}];\n", tmp, skd_ir_index(inst, 1));
			} else {
				skd_wgsl_declare_let(wgsl, stream, frame, result);
				skd_wgsl_expression(wgsl, stream, inst);
				skd_stream_print(stream, SKD_STRING(";\n"));
			}
		}
	}
}

struct SKDWGSLInline {
	SKDWGSL*            wgsl;
	const SKDWGSLFrame* frame;
	SKDLength           count;
	SKDUint32           live_outputs;
	SKDUint32*          uses;
	const SKDIRBlock**  def_block;
	const SKDIRBlock**  use_block;
	SKDUint32*          def_epoch;
	SKDUint32*          use_epoch;
	SKDUint16*          expr_depth;
	SKDUint16*          expr_nodes;
	SKDBool*            has_load;
};

static SKDBool skd_wgsl_can_inline(SKDWGSL* wgsl, const SKDIRFunction* fn, const SKDIRInst* inst) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	if (SKD_IR_OPCODES[opcode].effect != SKD_IR_EFFECT_PURE) {
		return false;
	}
	if (skd_ir_result_count(wgsl->base.module, fn, inst) != 1) {
		return false;
	}
	const SKDIRValue result = skd_ir_result(inst);
	if (result == SKD_IR_VALUE_NONE) {
		return false;
	}
	const SKDType* const res_type = skd_wgsl_type_of(wgsl, result);
	if (res_type->kind == SKD_TYPE_KIND_REF || res_type->kind == SKD_TYPE_KIND_IMAGE
	 || res_type->kind == SKD_TYPE_KIND_TUPLE)
	{
		return false;
	}
	switch (opcode) {
	case SKD_IR_IADD: case SKD_IR_FADD:
	case SKD_IR_ISUB: case SKD_IR_FSUB:
	case SKD_IR_IMUL: case SKD_IR_FMUL:
	case SKD_IR_IDIV: case SKD_IR_UDIV: case SKD_IR_FDIV:
	case SKD_IR_IREM: case SKD_IR_UREM: case SKD_IR_FREM:
	case SKD_IR_BAND: case SKD_IR_BOR: case SKD_IR_BXOR:
	case SKD_IR_ISHL: case SKD_IR_ISHR: case SKD_IR_USHR:
	case SKD_IR_INEG: case SKD_IR_FNEG: case SKD_IR_BNOT: case SKD_IR_LNOT:
	case SKD_IR_LAND: case SKD_IR_LOR:
	case SKD_IR_IEQ: case SKD_IR_FEQ: case SKD_IR_BEQ:
	case SKD_IR_INE: case SKD_IR_FNE: case SKD_IR_BNE:
	case SKD_IR_ILT: case SKD_IR_ULT: case SKD_IR_FLT:
	case SKD_IR_ILEQ: case SKD_IR_ULEQ: case SKD_IR_FLEQ:
	case SKD_IR_IGT: case SKD_IR_UGT: case SKD_IR_FGT:
	case SKD_IR_IGEQ: case SKD_IR_UGEQ: case SKD_IR_FGEQ:
	case SKD_IR_SELECT: case SKD_IR_FCANONICALIZE:
	case SKD_IR_CONVERT: case SKD_IR_BITCAST: case SKD_IR_CONSTRUCT:
	case SKD_IR_SHUFFLE: case SKD_IR_LOAD: case SKD_IR_INPUT:
	case SKD_IR_ISNAN: case SKD_IR_ISINF:
	case SKD_IR_IMIN: case SKD_IR_UMIN: case SKD_IR_FMIN:
	case SKD_IR_IMAX: case SKD_IR_UMAX: case SKD_IR_FMAX:
	case SKD_IR_FABS: case SKD_IR_IABS: case SKD_IR_FSIGN: case SKD_IR_ISIGN:
	case SKD_IR_FFLOOR: case SKD_IR_FTRUNC: case SKD_IR_FROUND:
	case SKD_IR_FCEIL: case SKD_IR_FFRACT: case SKD_IR_FMA:
	case SKD_IR_FRADIANS: case SKD_IR_FDEGREES:
	case SKD_IR_FSIN: case SKD_IR_FCOS: case SKD_IR_FTAN:
	case SKD_IR_FASIN: case SKD_IR_FACOS: case SKD_IR_FATAN: case SKD_IR_FATAN2:
	case SKD_IR_FSINH: case SKD_IR_FCOSH: case SKD_IR_FTANH:
	case SKD_IR_FASINH: case SKD_IR_FACOSH: case SKD_IR_FATANH:
	case SKD_IR_FPOW: case SKD_IR_FEXP: case SKD_IR_FLOG:
	case SKD_IR_FEXP2: case SKD_IR_FLOG2: case SKD_IR_FSQRT: case SKD_IR_FRSQRT:
	case SKD_IR_FCLAMP: case SKD_IR_UCLAMP: case SKD_IR_ICLAMP: case SKD_IR_FSATURATE:
	case SKD_IR_FMIX: case SKD_IR_FSTEP: case SKD_IR_FSMOOTHSTEP: case SKD_IR_FLDEXP:
	case SKD_IR_FLENGTH: case SKD_IR_FDIST: case SKD_IR_FNORMALIZE:
	case SKD_IR_FFACEFORWARD: case SKD_IR_FREFLECT: case SKD_IR_FREFRACT:
	case SKD_IR_FDOT: case SKD_IR_FCROSS:
	case SKD_IR_MFDET: case SKD_IR_MTRANSPOSE: case SKD_IR_MFMUL:
	case SKD_IR_ANY: case SKD_IR_ALL:
	case SKD_IR_BCOUNT: case SKD_IR_BREV: case SKD_IR_ICLZ: case SKD_IR_ICTZ:
	case SKD_IR_ILSB: case SKD_IR_IMSB: case SKD_IR_UMSB:
	case SKD_IR_BFI: case SKD_IR_IBFE: case SKD_IR_UBFE:
	case SKD_IR_PACKSNORM4X8: case SKD_IR_PACKUNORM4X8:
	case SKD_IR_PACKSNORM2X16: case SKD_IR_PACKUNORM2X16: case SKD_IR_PACKHALF2X16:
	case SKD_IR_UNPACKSNORM4X8: case SKD_IR_UNPACKUNORM4X8:
	case SKD_IR_UNPACKSNORM2X16: case SKD_IR_UNPACKUNORM2X16: case SKD_IR_UNPACKHALF2X16:
	case SKD_IR_QUERYSIZE: case SKD_IR_QUERYLEVELS: case SKD_IR_QUERYSAMPLES:
		return true;
	case SKD_IR_EXTRACT:
		return skd_wgsl_operand_type(wgsl, inst, 0)->kind != SKD_TYPE_KIND_ARRAY
		    || skd_ir_is_literal_at(inst, skd_slice_length(skd_ir_operands(inst)) - 1);
	default:
		return false;
	}
}

static void skd_wgsl_pin_operand(SKDWGSLInline* inl, const SKDIRInst* inst, SKDLength op_index) {
	const SKDIROpcode opcode = skd_ir_opcode(inst);
	const SKDIRValues operands = skd_ir_operands(inst);
	if (op_index < skd_slice_length(operands) && !skd_ir_is_literal_at(inst, op_index)
	 && !skd_ir_is_fixed(opcode, op_index))
	{
		const SKDIRValue v = skd_slice_load(operands, op_index);
		if (v < inl->count) {
			inl->uses[v] = 2;
		}
	}
}

static void skd_wgsl_scan_uses(SKDWGSLInline* inl, const SKDIRBlock* block) {
	SKDWGSL* const wgsl = inl->wgsl;
	const SKDIRFunction* const fn = inl->frame->function;
	for (; block; block = skd_ir_next(fn, block)) {
		SKDUint32 epoch = 1;
		for skd_slice_each(const SKDIRSlot, slot, block->insts) {
			const SKDIRInst* const inst = slot->inst;
			const SKDIROpcode opcode = skd_ir_opcode(inst);
			const SKDIRValues operands = skd_ir_operands(inst);
			const SKDLength n_ops = skd_slice_length(operands);
			const SKDIRValue res = skd_ir_result(inst);
			const SKDUint32 n_res = skd_ir_result_count(wgsl->base.module, fn, inst);
			if (opcode == SKD_IR_CALL) {
				epoch++;
			}
			for (SKDUint32 r = 0; r < n_res; r++) {
				if (res + r < inl->count) {
					inl->def_block[res + r] = block;
					inl->def_epoch[res + r] = epoch;
				}
			}
			for (SKDLength k = 0; k < n_ops; k++) {
				if (!skd_ir_is_literal_at(inst, k) && !skd_ir_is_fixed(opcode, k)) {
					const SKDIRValue v = skd_slice_load(operands, k);
					if (v < inl->count) {
						if (inl->uses[v] < 2) {
							inl->uses[v]++;
						}
						inl->use_block[v] = block;
						inl->use_epoch[v] = epoch;
					}
				}
			}
			switch (opcode) {
			case SKD_IR_PHI:
				for (SKDLength k = 0; k < n_ops; k++) {
					skd_wgsl_pin_operand(inl, inst, k);
				}
				break;
			case SKD_IR_ACCESS:
				if (n_ops > 0) {
					skd_wgsl_pin_operand(inl, inst, 0);
					skd_wgsl_pin_operand(inl, inst, n_ops - 1);
				}
				break;
			case SKD_IR_EXTRACT:
				skd_wgsl_pin_operand(inl, inst, 1);
				break;
			case SKD_IR_INSERT:
				skd_wgsl_pin_operand(inl, inst, 2);
				break;
			case SKD_IR_STORE:
				skd_wgsl_pin_operand(inl, inst, 0);
				break;
			case SKD_IR_CALL: {
				const SKDUint32 callee_id = skd_ir_index(inst, 0);
				const SKDIRFunction* const callee =
					skd_slice_load(wgsl->base.module->functions, callee_id);
				const SKDTypes params = skd_type_params(callee->symbol.type);
				for skd_slice_enumerate(p, params) {
					const SKDType* const pt = skd_slice_load(params, p);
					if (pt->kind == SKD_TYPE_KIND_REF || pt->kind == SKD_TYPE_KIND_IMAGE) {
						skd_wgsl_pin_operand(inl, inst, p + 1);
					}
				}
				break;
			}
			case SKD_IR_SAMPLE: case SKD_IR_SAMPLELOD: case SKD_IR_GATHER:
			case SKD_IR_SAMPLECMP: case SKD_IR_SAMPLECMPLOD: case SKD_IR_GATHERCMP:
			case SKD_IR_IMGLOAD: case SKD_IR_IMGSTORE: {
				skd_wgsl_pin_operand(inl, inst, 0);
				const SKDType* const img = skd_wgsl_type_of(wgsl, skd_ir_index(inst, 0));
				if (img->kind == SKD_TYPE_KIND_IMAGE
				 && skd_type_is_layered(skd_type_as_image(img)))
				{
					skd_wgsl_pin_operand(inl, inst, 1);
				}
				break;
			}
			case SKD_IR_QUERYSIZE: case SKD_IR_QUERYLEVELS: case SKD_IR_QUERYSAMPLES:
				skd_wgsl_pin_operand(inl, inst, 0);
				break;
			case SKD_IR_ISNAN: case SKD_IR_ISINF: {
				const SKDType* const src = skd_wgsl_operand_type(wgsl, inst, 1);
				if (src->kind == SKD_TYPE_KIND_VECTOR && skd_type_scalar_of(src).bits == 16) {
					skd_wgsl_pin_operand(inl, inst, 1);
				}
				break;
			}
			case SKD_IR_LAND: case SKD_IR_LOR:
			case SKD_IR_IMULE: case SKD_IR_UMULE:
				if (res < inl->count
				 && skd_wgsl_type_of(wgsl, res)->kind == SKD_TYPE_KIND_VECTOR)
				{
					skd_wgsl_pin_operand(inl, inst, 0);
					skd_wgsl_pin_operand(inl, inst, 1);
				}
				break;
			case SKD_IR_RETURN:
				if (inl->frame->main && inl->live_outputs > 1) {
					skd_wgsl_pin_operand(inl, inst, 0);
				}
				break;
			default:
				if (skd_ir_is_atomic(opcode)) {
					skd_wgsl_pin_operand(inl, inst, 0);
				}
				break;
			}
			if (SKD_IR_OPCODES[opcode].effect != SKD_IR_EFFECT_PURE) {
				epoch++;
			}
			for (SKDUint32 m = skd_ir_opcode_blocks(opcode), j = 0; j < m; j++) {
				skd_wgsl_scan_uses(inl, skd_ir_block(fn, inst, j));
			}
		}
	}
}

static void skd_wgsl_mark_inlined(SKDWGSLInline* inl, const SKDIRBlock* block) {
	SKDWGSL* const wgsl = inl->wgsl;
	const SKDIRFunction* const fn = inl->frame->function;
	for (; block; block = skd_ir_next(fn, block)) {
		for skd_slice_each(const SKDIRSlot, slot, block->insts) {
			const SKDIRInst* const inst = slot->inst;
			const SKDIROpcode opcode = skd_ir_opcode(inst);
			if (skd_wgsl_can_inline(wgsl, fn, inst)) {
				const SKDIRValue v = skd_ir_result(inst);
				if (v < inl->count && inl->uses[v] == 1
				 && inl->def_block[v] == inl->use_block[v])
				{
					const SKDIRValues operands = skd_ir_operands(inst);
					SKDUint32 max_d = 0;
					SKDUint32 total_n = 1;
					SKDBool load = opcode == SKD_IR_LOAD;
					for skd_slice_enumerate(k, operands) {
						if (!skd_ir_is_literal_at(inst, k) && !skd_ir_is_fixed(opcode, k)) {
							const SKDIRValue op = skd_slice_load(operands, k);
							if (op < inl->count && wgsl->inlined[op]) {
								if (inl->expr_depth[op] > max_d) {
									max_d = inl->expr_depth[op];
								}
								total_n += inl->expr_nodes[op];
								load = load || inl->has_load[op];
							}
						}
					}
					if ((!load || inl->def_epoch[v] == inl->use_epoch[v])
					 && max_d + 1 <= 24 && total_n <= 64)
					{
						wgsl->inlined[v] = inst;
						inl->expr_depth[v] = (SKDUint16)(max_d + 1);
						inl->expr_nodes[v] = (SKDUint16)total_n;
						inl->has_load[v] = load;
					}
				}
			}
			for (SKDUint32 m = skd_ir_opcode_blocks(opcode), j = 0; j < m; j++) {
				skd_wgsl_mark_inlined(inl, skd_ir_block(fn, inst, j));
			}
		}
	}
}

static void skd_wgsl_analyze_inlining(SKDWGSL* wgsl, SKDArena* scratch, const SKDWGSLFrame* frame,
                                      SKDLength count)
{
	SKDContext* const ctx = wgsl->base.ctx;
	const SKDIRFunction* const fn = frame->function;
	if (count == 0) {
		wgsl->inlined = SKD_NULLPTR;
		return;
	}
	wgsl->inlined = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, const SKDIRInst*, count, true);
	SKDUint32 live_outputs = 0;
	if (frame->main) {
		for skd_slice_enumerate(i, fn->outputs) {
			const SKDIRBinding b = skd_slice_load(fn->outputs, i);
			if (b.kind == SKD_IR_BIND_BUILTIN
			 && (b.number == SKD_IR_BUILTIN_POINTSIZE || b.number == SKD_IR_BUILTIN_CULLDISTANCE
			  || b.number == SKD_IR_BUILTIN_VIEWPORTID || b.number == SKD_IR_BUILTIN_LAYER))
			{
				continue;
			}
			live_outputs++;
		}
	}
	SKDWGSLInline inl = {
		wgsl,
		frame,
		count,
		live_outputs,
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint32, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, const SKDIRBlock*, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, const SKDIRBlock*, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint32, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint32, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint16, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint16, count, true),
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDBool, count, true)
	};
	skd_wgsl_scan_uses(&inl, skd_ir_body(fn));
	skd_wgsl_mark_inlined(&inl, skd_ir_body(fn));
}

static void skd_wgsl_block(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame,
                           const SKDIRBlock* block)
{
	for (; block; block = skd_ir_next(frame->function, block)) {
		for skd_slice_enumerate(i, block->insts) {
			skd_wgsl_statement(wgsl, stream, frame, block, i);
		}
	}
}

static void skd_wgsl_emit_body(SKDWGSL* wgsl, SKDStream* stream, const SKDWGSLFrame* frame) {
	SKDContext* const ctx = wgsl->base.ctx;
	SKDArena* const scratch = skd_acquire_scratch(ctx);
	const SKDLength count = skd_slice_length(frame->function->values);
	wgsl->base.function = frame->function;
	wgsl->stamps = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint32, count, true);
	wgsl->places = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDLength, count, true);
	skd_wgsl_analyze_inlining(wgsl, scratch, frame, count);
	skd_wgsl_block(wgsl, stream, frame, skd_ir_body(frame->function));
	wgsl->inlined = SKD_NULLPTR;
	skd_release_scratch(ctx, scratch);
}

static void skd_wgsl_print_location_attrs(SKDWGSL* wgsl, SKDStream* stream, SKDIRBinding b,
                                          const SKDType* type, SKDBool output)
{
	const SKDUint8 blend = skd_ir_bind_index(b);
	const SKDBool is_int = skd_type_is_int(type) || type->kind == SKD_TYPE_KIND_ENUM;
	const SKDBool is_frag_in = !output && wgsl->base.entry->stage == SKD_IR_STAGE_FRAGMENT;
	const SKDBool is_vert_out = output && wgsl->base.entry->stage == SKD_IR_STAGE_VERTEX;
	skd_fmt(stream, "@location({}) ", b.number);
	if (blend != 0) {
		wgsl->uses_dual_source = true;
		skd_fmt(stream, "@blend_src({}) ", blend);
	}
	if (is_frag_in || is_vert_out) {
		const SKDIRInterpolate mode = b.kind == SKD_IR_BIND_LOCATION
			? (SKDIRInterpolate)b.interpolate
			: SKD_IR_INTERPOLATE_SMOOTH;
		const SKDIRSampling sampling = b.kind == SKD_IR_BIND_LOCATION
			? (SKDIRSampling)b.sampling
			: SKD_IR_SAMPLING_CENTER;
		if (is_int || mode == SKD_IR_INTERPOLATE_FLAT) {
			skd_stream_print(stream, SKD_STRING("@interpolate(flat) "));
		} else if (mode == SKD_IR_INTERPOLATE_NO_PERSPECTIVE) {
			if (sampling == SKD_IR_SAMPLING_CENTROID) {
				skd_stream_print(stream, SKD_STRING("@interpolate(linear, centroid) "));
			} else if (sampling == SKD_IR_SAMPLING_SAMPLE) {
				skd_stream_print(stream, SKD_STRING("@interpolate(linear, sample) "));
			} else {
				skd_stream_print(stream, SKD_STRING("@interpolate(linear) "));
			}
		} else if (sampling == SKD_IR_SAMPLING_CENTROID) {
			skd_stream_print(stream, SKD_STRING("@interpolate(perspective, centroid) "));
		} else if (sampling == SKD_IR_SAMPLING_SAMPLE) {
			skd_stream_print(stream, SKD_STRING("@interpolate(perspective, sample) "));
		}
	}
}

static void skd_wgsl_prescan_atomic_root(SKDWGSL* wgsl, const SKDIRFunction* fn, SKDIRValue target)
{
	const SKDIRInst* const def = skd_slice_addr(fn->values, target)->def;
	if (!def) {
		return;
	}
	const SKDIROpcode op = skd_ir_opcode(def);
	if (op == SKD_IR_GLOBAL) {
		wgsl->global_atomic[skd_ir_index(def, 0)] = 1;
		wgsl->global_uses[skd_ir_index(def, 0)] |= 2 | 8;
		return;
	}
	if (op == SKD_IR_ACCESS) {
		SKDIRValue cur = skd_ir_index(def, 0);
		const SKDType* const parent = skd_type_nonref(skd_ir_value_type(fn, cur));
		const SKDLength last = skd_slice_length(skd_ir_operands(def)) - 1;
		if (parent->kind == SKD_TYPE_KIND_STRUCT && skd_ir_is_literal_at(def, last)) {
			skd_wgsl_mark_atomic_field(wgsl, parent, skd_ir_index(def, last));
		}
		while (cur != SKD_IR_VALUE_NONE) {
			const SKDIRInst* const d = skd_slice_addr(fn->values, cur)->def;
			if (!d) {
				break;
			}
			if (skd_ir_opcode(d) == SKD_IR_GLOBAL) {
				const SKDUint32 gid = skd_ir_index(d, 0);
				wgsl->global_uses[gid] |= 2 | 8;
				if (parent->kind != SKD_TYPE_KIND_STRUCT) {
					wgsl->global_atomic[gid] = 1;
				}
				break;
			}
			if (skd_ir_opcode(d) != SKD_IR_ACCESS) {
				break;
			}
			cur = skd_ir_index(d, 0);
		}
	}
}

static void skd_wgsl_prescan_root_use(SKDWGSL* wgsl, const SKDIRFunction* fn, SKDIRValue ref,
                                      SKDUint8 bit)
{
	SKDIRValue cur = ref;
	while (cur != SKD_IR_VALUE_NONE) {
		const SKDIRInst* const d = skd_slice_addr(fn->values, cur)->def;
		if (!d) {
			break;
		}
		if (skd_ir_opcode(d) == SKD_IR_GLOBAL) {
			wgsl->global_uses[skd_ir_index(d, 0)] |= bit;
			break;
		}
		if (skd_ir_opcode(d) != SKD_IR_ACCESS) {
			break;
		}
		cur = skd_ir_index(d, 0);
	}
}

static void skd_wgsl_scan_type_f16(SKDWGSL* wgsl, const SKDType* type) {
	if (!type) {
		return;
	}
	if (type->kind == SKD_TYPE_KIND_SCALAR || type->kind == SKD_TYPE_KIND_VECTOR
	 || type->kind == SKD_TYPE_KIND_MATRIX)
	{
		const SKDScalarType sc = skd_type_scalar_of(type);
		if (sc.kind == SKD_SCALAR_KIND_FLOAT && sc.bits == 16) {
			wgsl->uses_f16 = true;
		}
		return;
	}
	if (skd_wgsl_is_array_like(type)) {
		skd_wgsl_scan_type_f16(wgsl, skd_type_elem(type));
	} else if (type->kind == SKD_TYPE_KIND_REF) {
		skd_wgsl_scan_type_f16(wgsl, skd_type_nonref(type));
	} else if (type->kind == SKD_TYPE_KIND_DOMAIN) {
		skd_wgsl_scan_type_f16(wgsl, skd_type_underlying(type));
	}
}

typedef struct SKDWGSLPrescan SKDWGSLPrescan;
struct SKDWGSLPrescan {
	SKDWGSL*  wgsl;
	SKDUint32 fn_id;
};

static SKDBool skd_wgsl_prescan_inst(void* udata, SKDIRInst* inst) {
	SKDWGSLPrescan* const p = (SKDWGSLPrescan*)udata;
	SKDWGSL* const wgsl = p->wgsl;
	const SKDIRFunction* const fn = wgsl->base.function;
	const SKDIROpcode op = skd_ir_opcode(inst);
	const SKDUint32 nres = skd_ir_result_count(wgsl->base.module, fn, inst);
	const SKDIRValue res = skd_ir_result(inst);
	for (SKDUint32 i = 0; i < nres; i++) {
		skd_wgsl_scan_type_f16(wgsl, skd_slice_addr(fn->values, res + i)->type);
	}
	if (op == SKD_IR_GLOBAL) {
		const SKDUint32 gid = skd_ir_index(inst, 0);
		wgsl->global_uses[gid] |= 4;
		skd_wgsl_scan_type_f16(wgsl, skd_slice_load(wgsl->base.module->globals, gid)->symbol.type);
	} else if (op == SKD_IR_INPUT) {
		const SKDUint32 ctx_id = skd_ir_index(inst, 0);
		if (ctx_id != SKD_IR_CONTEXT_WORKGROUPSIZE && ctx_id < 64) {
			wgsl->fn_contexts[p->fn_id] |= (SKDUint64)1 << ctx_id;
		}
		if (SKD_WGSL_CONTEXTS[ctx_id].subgroup) {
			wgsl->uses_subgroups = true;
		}
		if (SKD_WGSL_CONTEXTS[ctx_id].primitive_index) {
			wgsl->uses_primitive_index = true;
		}
	} else if (op == SKD_IR_LOAD) {
		skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 1);
	} else if (op == SKD_IR_STORE) {
		skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 2);
	} else if (op == SKD_IR_IMGLOAD) {
		skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 1);
	} else if (op == SKD_IR_IMGSTORE) {
		skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 2);
	} else if (op == SKD_IR_QUERYSIZE || op == SKD_IR_QUERYLEVELS || op == SKD_IR_QUERYSAMPLES) {
		skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 32);
	} else if (op == SKD_IR_SAMPLE || op == SKD_IR_SAMPLELOD || op == SKD_IR_GATHER
	        || op == SKD_IR_SAMPLECMP || op == SKD_IR_SAMPLECMPLOD || op == SKD_IR_GATHERCMP)
	{
		const SKDIRValue tex = skd_ir_index(inst, 0);
		const SKDIRInst* const tdef = skd_slice_addr(fn->values, tex)->def;
		const SKDBool cmp = op == SKD_IR_SAMPLECMP || op == SKD_IR_SAMPLECMPLOD
		                 || op == SKD_IR_GATHERCMP;
		if (tdef && skd_ir_opcode(tdef) == SKD_IR_SAMPLED) {
			const SKDIRValue tv = skd_ir_index(tdef, 0);
			const SKDIRValue sv = skd_ir_index(tdef, 1);
			skd_wgsl_prescan_root_use(wgsl, fn, tv, 1);
			skd_wgsl_prescan_root_use(wgsl, fn, sv, 1 | 16);
			const SKDIRInst* const gd0 = skd_slice_addr(fn->values, tv)->def;
			const SKDIRInst* const gd1 = skd_slice_addr(fn->values, sv)->def;
			if (cmp && gd0 && skd_ir_opcode(gd0) == SKD_IR_GLOBAL) {
				wgsl->samples[skd_ir_index(gd0, 0)] |= SKD_IR_SAMPLE_COMPARED;
			}
			if (cmp && gd1 && skd_ir_opcode(gd1) == SKD_IR_GLOBAL) {
				wgsl->samples[skd_ir_index(gd1, 0)] |= SKD_IR_SAMPLE_COMPARED;
			}
		} else {
			skd_wgsl_prescan_root_use(wgsl, fn, tex, 1 | 16);
			skd_ir_mark_sample(fn, inst, wgsl->samples);
		}
	} else if (skd_ir_is_atomic(op)) {
		if (op == SKD_IR_ATOMICLOAD) {
			skd_wgsl_prescan_root_use(wgsl, fn, skd_ir_index(inst, 0), 1 | 8);
			const SKDIRInst* const def = skd_slice_addr(fn->values, skd_ir_index(inst, 0))->def;
			if (def && skd_ir_opcode(def) == SKD_IR_ACCESS) {
				const SKDIRValue parent_v = skd_ir_index(def, 0);
				const SKDType* const parent = skd_type_nonref(skd_ir_value_type(fn, parent_v));
				const SKDLength last = skd_slice_length(skd_ir_operands(def)) - 1;
				if (parent->kind == SKD_TYPE_KIND_STRUCT && skd_ir_is_literal_at(def, last)) {
					skd_wgsl_mark_atomic_field(wgsl, parent, skd_ir_index(def, last));
				}
			} else if (def && skd_ir_opcode(def) == SKD_IR_GLOBAL) {
				wgsl->global_atomic[skd_ir_index(def, 0)] = 1;
			}
		} else {
			skd_wgsl_prescan_atomic_root(wgsl, fn, skd_ir_index(inst, 0));
		}
	} else if (op == SKD_IR_BARRIER || op == SKD_IR_FENCE) {
		if (op == SKD_IR_BARRIER && skd_ir_index(inst, 0) == SKD_IR_SCOPE_SIMDGROUP) {
			wgsl->uses_subgroups = true;
		}
	} else if (SKD_IR_OPCODES[op].effect == SKD_IR_EFFECT_CONVERGENT) {
		wgsl->uses_subgroups = true;
	}
	return true;
}

static void skd_wgsl_prescan(SKDWGSL* wgsl) {
	SKDContext* const ctx = wgsl->base.ctx;
	const SKDIRFunctions functions = wgsl->base.module->functions;
	SKDVec(SKDUint32) work = skd_acquire_scratch_vec(ctx, SKDUint32, 16);
	SKDUint32 entry_id = 0;
	for skd_slice_enumerate(i, functions) {
		if (skd_slice_load(functions, i) == wgsl->base.entry) {
			entry_id = (SKDUint32)i;
			break;
		}
	}
	wgsl->fn_reached[entry_id] = true;
	skd_vec_push(ctx, work, entry_id);
	while (skd_vec_length(work) != 0) {
		const SKDUint32 fid = skd_vec_pop(work);
		const SKDIRFunction* const fn = skd_slice_load(functions, fid);
		skd_gen_check(&wgsl->base, fn);
		wgsl->base.function = fn;
		skd_vec_push(ctx, wgsl->fn_order, fid);
		SKDWGSLPrescan ps = { wgsl, fid };
		skd_ir_visit(fn, skd_ir_body(fn), skd_wgsl_prescan_inst, &ps);
		const SKDTypes params = skd_type_params(fn->symbol.type);
		for skd_slice_each(const SKDType* const, pt, params) {
			skd_wgsl_scan_type_f16(wgsl, *pt);
		}
		skd_wgsl_scan_type_f16(wgsl, skd_type_result(fn->symbol.type));
		// Discover callees.
		for skd_slice_each(SKDIRBlock* const, bp, fn->blocks) {
			for skd_slice_each(const SKDIRSlot, slot, (*bp)->insts) {
				if (skd_ir_names_function(skd_ir_opcode(slot->inst))) {
					const SKDUint32 cid = skd_ir_index(slot->inst, 0);
					if (!wgsl->fn_reached[cid]) {
						wgsl->fn_reached[cid] = true;
						skd_vec_push(ctx, work, cid);
					}
				}
			}
		}
	}
	// Propagate transitive SKDIRContext bitmasks from callees to callers.
	SKDBool changed = true;
	while (changed) {
		changed = false;
		for skd_vec_each(const SKDUint32, fid, wgsl->fn_order) {
			const SKDIRFunction* const fn = skd_slice_load(functions, *fid);
			for skd_slice_each(SKDIRBlock* const, bp, fn->blocks) {
				for skd_slice_each(const SKDIRSlot, slot, (*bp)->insts) {
					if (skd_ir_names_function(skd_ir_opcode(slot->inst))) {
						const SKDUint32 cid = skd_ir_index(slot->inst, 0);
						const SKDUint64 before = wgsl->fn_contexts[*fid];
						wgsl->fn_contexts[*fid] |= wgsl->fn_contexts[cid];
						if (wgsl->fn_contexts[*fid] != before) {
							changed = true;
						}
					}
				}
			}
		}
	}
	skd_release_scratch_vec(ctx, work);
}

static void skd_wgsl_declare_globals(SKDWGSL* wgsl) {
	const SKDIRGlobals globals = wgsl->base.module->globals;
	SKDStream* const g = wgsl->globals;
	for skd_slice_enumerate(i, globals) {
		if (!(wgsl->global_uses[i] & (1 | 2 | 4 | 8 | 32))) {
			continue;
		}
		const SKDIRGlobal* const global = skd_slice_load(globals, i);
		const SKDIRBinding binding = global->binding;
		const SKDType* const type = global->symbol.type;
		const SKDUint8 uses = wgsl->global_uses[i];
		if (global->storage == SKD_IR_STORAGE_BOUND && binding.kind == SKD_IR_BIND_HEAP) {
			skd_wgsl_fail(wgsl, "WGSL does not support bindless heaps");
		}
		if (global->storage == SKD_IR_STORAGE_BOUND && binding.kind == SKD_IR_BIND_IMMEDIATE) {
			if (!wgsl->immediates) {
				wgsl->immediates = true;
				SKDVec(SKDIRImmediate) members = skd_acquire_scratch_vec(wgsl->base.ctx, SKDIRImmediate, 8);
				skd_ir_immediates(wgsl->base.module, wgsl->base.ctx, &members);
				const SKDIRBinding imm_b = { 0, SKD_IR_BIND_IMMEDIATE, 0, 0, 0 };
				SKDGenLocation loc = { 0, 0 };
				skd_gen_locate(&wgsl->base, imm_b, false, &loc);
				skd_stream_print(wgsl->types, SKD_STRING("struct Immediates {\n"));
				if (skd_vec_length(members) != 0 && members[0].offset > 0) {
					skd_fmt(wgsl->types, "\t@size({}) skd_pad_0: u32,\n", members[0].offset);
				}
				for skd_vec_enumerate(mi, members) {
					const SKDIRImmediate* const m = &members[mi];
					skd_stream_print_char(wgsl->types, '\t');
					if (mi + 1 < skd_vec_length(members)) {
						const SKDUint64 target = members[mi + 1].offset - m->offset;
						const SKDUint64 msize = skd_wgsl_member_size(m->type, SKD_WGSL_STRUCT_UNIFORM);
						if (target > msize && msize > 0) {
							skd_fmt(wgsl->types, "@size({}) ", target);
						}
					}
					skd_fmt(wgsl->types, "imm_{}: ", m->offset);
					skd_wgsl_type(wgsl, wgsl->types, m->type, SKD_WGSL_STRUCT_UNIFORM);
					skd_stream_print(wgsl->types, SKD_STRING(",\n"));
				}
				skd_stream_print(wgsl->types, SKD_STRING("};\n\n"));
				skd_fmt(g, "@group({}) @binding({}) var<uniform> skd_immediates: Immediates;\n",
					(SKDUint64)loc.space, (SKDUint64)loc.index);
				skd_release_scratch_vec(wgsl->base.ctx, members);
			}
			SKDBufferStream nb;
			SKDStream* const ns = skd_acquire_scratch_stream(wgsl->base.ctx, &nb);
			skd_fmt(ns, "skd_immediates.imm_{}", binding.number);
			SKDString name;
			skd_buffer_stream_result(&nb, &name);
			skd_slice_clone(wgsl->base.ctx, &wgsl->global_names[i], &wgsl->text->allocator, name);
			skd_release_scratch_stream(wgsl->base.ctx, &nb);
			continue;
		}
		if (global->storage == SKD_IR_STORAGE_BOUND) {
			const SKDIRBind kind = (SKDIRBind)binding.kind;
			if (kind == SKD_IR_BIND_CONSTANT || kind == SKD_IR_BIND_STORAGE) {
				const SKDBool is_storage = kind == SKD_IR_BIND_STORAGE;
				SKDGenLocation loc = { 0, (SKDUint32)skd_ir_bind_slot(wgsl->counts, binding) };
				skd_gen_locate(&wgsl->base, binding, false, &loc);
				const SKDString prefix = is_storage ? SKD_STRING("skd_storage") : SKD_STRING("skd_uniform");
				wgsl->global_names[i] = skd_wgsl_choose_name(wgsl, prefix, SKD_STRING(""));
				const SKDUint32 skind = is_storage ? SKD_WGSL_STRUCT_STORAGE : SKD_WGSL_STRUCT_UNIFORM;
				if (is_storage) {
					const SKDType* const elem = skd_type_unarray(type);
					const SKDBool has_atomic = wgsl->global_atomic[i] != 0
					                        || (elem->kind == SKD_TYPE_KIND_STRUCT
					                         && skd_wgsl_struct_has_atomic(wgsl, elem));
					const SKDBool write = (uses & (2 | 8)) != 0 || has_atomic;
					skd_fmt(g, "@group({}) @binding({}) var<storage, {}> {}: ",
						(SKDUint64)loc.space, (SKDUint64)loc.index,
						write ? SKD_STRING("read_write") : SKD_STRING("read"),
						wgsl->global_names[i]);
				} else {
					skd_fmt(g, "@group({}) @binding({}) var<uniform> {}: ",
						(SKDUint64)loc.space, (SKDUint64)loc.index, wgsl->global_names[i]);
				}
				if (wgsl->global_atomic[i] && type->kind == SKD_TYPE_KIND_SCALAR) {
					const SKDScalarType sc = skd_type_scalar_of(type);
					skd_fmt(g, "atomic<{}>",
						sc.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"));
				} else if (wgsl->global_atomic[i] && type->kind == SKD_TYPE_KIND_ARRAY) {
					const SKDScalarType sc = skd_type_scalar_of(skd_type_elem(type));
					const SKDLength len = skd_type_length(type);
					if (len != 0) {
						skd_fmt(g, "array<atomic<{}>, {}>",
							sc.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"), len);
					} else {
						skd_fmt(g, "array<atomic<{}>>",
							sc.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"));
					}
				} else {
					skd_wgsl_type(wgsl, g, type, skind);
				}
				skd_stream_print(g, SKD_STRING(";\n"));
			} else if (kind == SKD_IR_BIND_SAMPLER) {
				const SKDBool shadow = (wgsl->samples[i] & SKD_IR_SAMPLE_COMPARED) != 0;
				SKDGenLocation loc = { 2, binding.number };
				skd_gen_locate(&wgsl->base, binding, true, &loc);
				wgsl->global_names[i] = skd_wgsl_choose_name(wgsl, SKD_STRING("skd_smp"), SKD_STRING(""));
				skd_fmt(g, "@group({}) @binding({}) var {}: {};\n",
					(SKDUint64)loc.space, (SKDUint64)loc.index, wgsl->global_names[i],
					shadow ? SKD_STRING("sampler_comparison") : SKD_STRING("sampler"));
			} else if (kind == SKD_IR_BIND_TEXTURE || kind == SKD_IR_BIND_IMAGE) {
				const SKDBool sampled = kind == SKD_IR_BIND_TEXTURE;
				const SKDBool shadow = sampled && (wgsl->samples[i] & SKD_IR_SAMPLE_COMPARED) != 0;
				SKDGenLocation loc = { 1, binding.number };
				skd_gen_locate(&wgsl->base, binding, false, &loc);
				wgsl->global_names[i] = skd_wgsl_choose_name(wgsl,
					sampled ? SKD_STRING("skd_tex") : SKD_STRING("skd_img"), SKD_STRING(""));
				skd_fmt(g, "@group({}) @binding({}) var {}: ",
					(SKDUint64)loc.space, (SKDUint64)loc.index, wgsl->global_names[i]);
				skd_wgsl_texture_type(wgsl, g, type, sampled, shadow, uses & 3,
					skd_ir_bind_format(binding));
				skd_stream_print(g, SKD_STRING(";\n"));
				if (sampled && (uses & 16)) {
					SKDGenLocation sloc = { 2, binding.number };
					skd_gen_locate(&wgsl->base, binding, true, &sloc);
					skd_fmt(g, "@group({}) @binding({}) var {}_smp: {};\n",
						(SKDUint64)sloc.space, (SKDUint64)sloc.index, wgsl->global_names[i],
						shadow ? SKD_STRING("sampler_comparison") : SKD_STRING("sampler"));
				}
			}
		} else if (global->storage == SKD_IR_STORAGE_WORKGROUP) {
			wgsl->global_names[i] = skd_wgsl_choose_name(wgsl, global->symbol.name, SKD_STRING(""));
			skd_fmt(g, "var<workgroup> {}: ", wgsl->global_names[i]);
			if (wgsl->global_atomic[i] && type->kind == SKD_TYPE_KIND_SCALAR) {
				const SKDScalarType sc = skd_type_scalar_of(type);
				skd_fmt(g, "atomic<{}>",
					sc.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"));
			} else if (wgsl->global_atomic[i] && type->kind == SKD_TYPE_KIND_ARRAY) {
				const SKDScalarType sc = skd_type_scalar_of(skd_type_elem(type));
				skd_fmt(g, "array<atomic<{}>, {}>",
					sc.kind == SKD_SCALAR_KIND_SINT ? SKD_STRING("i32") : SKD_STRING("u32"),
					skd_type_length(type));
			} else {
				skd_wgsl_type(wgsl, g, type, SKD_WGSL_STRUCT_STORAGE);
			}
			skd_stream_print(g, SKD_STRING(";\n"));
		} else {
			SKDLength offset = 0;
			wgsl->global_names[i] = skd_wgsl_choose_name(wgsl, global->symbol.name, SKD_STRING(""));
			skd_fmt(g, "var<private> {}: ", wgsl->global_names[i]);
			skd_wgsl_type(wgsl, g, type, SKD_WGSL_STRUCT_VALUE);
			skd_stream_print(g, SKD_STRING(" = "));
			skd_wgsl_constant(wgsl, g, type, skd_slice_data(global->data), &offset);
			skd_stream_print(g, SKD_STRING(";\n"));
		}
	}
	if (skd_slice_length(globals) != 0) {
		skd_stream_print_char(g, '\n');
	}
}

static void skd_wgsl_emit_math_helpers(SKDWGSL* wgsl) {
	SKDStream* const h = wgsl->helpers;
	if (wgsl->needs_mul_ext_u) {
		skd_stream_print(h, SKD_STRING(
			"struct SkdMulExtU { lo: u32, hi: u32, };\n"
			"fn skd_umul_ext(a: u32, b: u32) -> SkdMulExtU {\n"
			"\tlet a_lo = a & 0xffffu;\n"
			"\tlet a_hi = a >> 16u;\n"
			"\tlet b_lo = b & 0xffffu;\n"
			"\tlet b_hi = b >> 16u;\n"
			"\tlet p0 = a_lo * b_lo;\n"
			"\tlet p1 = a_lo * b_hi;\n"
			"\tlet p2 = a_hi * b_lo;\n"
			"\tlet p3 = a_hi * b_hi;\n"
			"\tlet mid = (p0 >> 16u) + (p1 & 0xffffu) + (p2 & 0xffffu);\n"
			"\tlet lo = (p0 & 0xffffu) | ((mid & 0xffffu) << 16u);\n"
			"\tlet hi = p3 + (p1 >> 16u) + (p2 >> 16u) + (mid >> 16u);\n"
			"\treturn SkdMulExtU(lo, hi);\n"
			"}\n\n"));
	}
	if (wgsl->needs_mul_ext_i) {
		skd_stream_print(h, SKD_STRING(
			"struct SkdMulExtI { lo: i32, hi: i32, };\n"
			"fn skd_imul_ext(a: i32, b: i32) -> SkdMulExtI {\n"
			"\tlet ua = u32(a);\n"
			"\tlet ub = u32(b);\n"
			"\tlet a_lo = ua & 0xffffu;\n"
			"\tlet a_hi = ua >> 16u;\n"
			"\tlet b_lo = ub & 0xffffu;\n"
			"\tlet b_hi = ub >> 16u;\n"
			"\tlet p0 = a_lo * b_lo;\n"
			"\tlet p1 = a_lo * b_hi;\n"
			"\tlet p2 = a_hi * b_lo;\n"
			"\tlet p3 = a_hi * b_hi;\n"
			"\tlet mid = (p0 >> 16u) + (p1 & 0xffffu) + (p2 & 0xffffu);\n"
			"\tlet lo = (p0 & 0xffffu) | ((mid & 0xffffu) << 16u);\n"
			"\tvar hi = p3 + (p1 >> 16u) + (p2 >> 16u) + (mid >> 16u);\n"
			"\tif (a < 0i) { hi = hi - ub; }\n"
			"\tif (b < 0i) { hi = hi - ua; }\n"
			"\treturn SkdMulExtI(i32(lo), i32(hi));\n"
			"}\n\n"));
	}
	if (wgsl->needs_isnan_f16) {
		skd_stream_print(h, SKD_STRING(
			"fn skd_isnan_f16(x: f16) -> bool {\n"
			"\treturn (bitcast<u32>(vec2<f16>(x, 0.0h)) & 0x7fffu) > 0x7c00u;\n"
			"}\n\n"));
	}
	if (wgsl->needs_isinf_f16) {
		skd_stream_print(h, SKD_STRING(
			"fn skd_isinf_f16(x: f16) -> bool {\n"
			"\treturn (bitcast<u32>(vec2<f16>(x, 0.0h)) & 0x7fffu) == 0x7c00u;\n"
			"}\n\n"));
	}
}

static void skd_wgsl_print_context_type(SKDStream* stream, SKDUint32 ctx_id) {
	if (ctx_id == SKD_IR_CONTEXT_FRAGCOORD) {
		skd_stream_print(stream, SKD_STRING("vec4<f32>"));
	} else if (ctx_id == SKD_IR_CONTEXT_FRONTFACING) {
		skd_stream_print(stream, SKD_STRING("bool"));
	} else if (ctx_id == SKD_IR_CONTEXT_DISPATCHTHREADID || ctx_id == SKD_IR_CONTEXT_WORKGROUPTHREADID
	        || ctx_id == SKD_IR_CONTEXT_WORKGROUPID || ctx_id == SKD_IR_CONTEXT_WORKGROUPCOUNT)
	{
		skd_stream_print(stream, SKD_STRING("vec3<u32>"));
	} else {
		skd_stream_print(stream, SKD_STRING("u32"));
	}
}

static void skd_wgsl_emit_functions(SKDWGSL* wgsl) {
	const SKDIRFunctions functions = wgsl->base.module->functions;
	// Assign names for reachable non-entry functions.
	for skd_vec_each(const SKDUint32, fid, wgsl->fn_order) {
		const SKDIRFunction* const fn = skd_slice_load(functions, *fid);
		if (fn == wgsl->base.entry) {
			continue;
		}
		wgsl->fn_names[*fid] = skd_wgsl_choose_name(wgsl, fn->symbol.name, SKD_STRING(""));
	}
	// Emit helper functions in reverse discovery order (callees before callers).
	for (SKDLength i = skd_vec_length(wgsl->fn_order); i > 0; i--) {
		const SKDUint32 fid = wgsl->fn_order[i - 1];
		const SKDIRFunction* const fn = skd_slice_load(functions, fid);
		if (fn == wgsl->base.entry) {
			continue;
		}
		const SKDType* const result = skd_type_result(fn->symbol.type);
		const SKDTypes params = skd_type_params(fn->symbol.type);
		const SKDBool multi = result->kind == SKD_TYPE_KIND_TUPLE && skd_type_length(result) > 1;
		const SKDBool is_void = result->kind == SKD_TYPE_KIND_TUPLE && skd_type_length(result) == 0;
		if (multi) {
			skd_fmt(wgsl->types, "struct Ret_{} {{\n", fid);
			for (SKDLength m = 0; m < skd_type_length(result); m++) {
				skd_fmt(wgsl->types, "\tm_{}: ", m);
				skd_wgsl_type(wgsl, wgsl->types, skd_type_member(result, m), SKD_WGSL_STRUCT_VALUE);
				skd_stream_print(wgsl->types, SKD_STRING(",\n"));
			}
			skd_stream_print(wgsl->types, SKD_STRING("};\n\n"));
		}
		SKDStream* const b = wgsl->bodies;
		skd_fmt(b, "fn {}(", wgsl->fn_names[fid]);
		SKDLength pcount = 0;
		for skd_slice_enumerate(p, params) {
			const SKDType* const pt = skd_slice_load(params, p);
			const SKDIRValue arg = skd_slice_load(fn->args, p);
			skd_wgsl_separate(b, pcount++);
			if (pt->kind == SKD_TYPE_KIND_REF) {
				skd_fmt(b, "r{}: ptr<function, ", arg);
				skd_wgsl_type(wgsl, b, skd_type_nonref(pt), SKD_WGSL_STRUCT_VALUE);
				skd_stream_print_char(b, '>');
			} else if (pt->kind == SKD_TYPE_KIND_IMAGE && !skd_type_is_image(pt)) {
				skd_fmt(b, "r{}: ", arg);
				skd_wgsl_texture_type(wgsl, b, pt, true, false, 1, SKD_IR_FORMAT_NONE);
				skd_fmt(b, ", r{}_smp: sampler", arg);
			} else {
				skd_fmt(b, "r{}: ", arg);
				skd_wgsl_type(wgsl, b, pt, SKD_WGSL_STRUCT_VALUE);
			}
		}
		const SKDUint64 ctx_mask = wgsl->fn_contexts[fid];
		for (SKDUint32 c = 0; c < 64; c++) {
			if ((ctx_mask >> c) & 1) {
				skd_wgsl_separate(b, pcount++);
				skd_fmt(b, "skd_ctx_{}: ", c);
				skd_wgsl_print_context_type(b, c);
			}
		}
		skd_stream_print_char(b, ')');
		if (multi) {
			skd_fmt(b, " -> Ret_{}", fid);
		} else if (!is_void) {
			skd_stream_print(b, SKD_STRING(" -> "));
			skd_wgsl_type(wgsl, b, result, SKD_WGSL_STRUCT_VALUE);
		}
		skd_stream_print(b, SKD_STRING(" {\n"));
		const SKDIRInsts none = { SKD_NULLPTR, 0 };
		const SKDWGSLFrame frame = { fn, SKD_NULLPTR, none, none, 0, 1, fid, false };
		skd_wgsl_emit_body(wgsl, b, &frame);
		const SKDIRSummary* const summary = skd_ir_summary(wgsl->base.module, fn, wgsl->base.ctx);
		if (!is_void && (summary->flags & SKD_IR_SUMMARY_RETURNS) == 0) {
			if (multi) {
				skd_fmt(b, "\tvar skd_zero: Ret_{};\n\treturn skd_zero;\n", fid);
			} else {
				skd_stream_print(b, SKD_STRING("\tvar skd_zero: "));
				skd_wgsl_type(wgsl, b, result, SKD_WGSL_STRUCT_VALUE);
				skd_stream_print(b, SKD_STRING(";\n\treturn skd_zero;\n"));
			}
		}
		skd_stream_print(b, SKD_STRING("}\n\n"));
	}
}

static void skd_wgsl_emit_entry(SKDWGSL* wgsl) {
	const SKDIRFunction* const entry = wgsl->base.entry;
	const SKDTypes params = skd_type_params(entry->symbol.type);
	const SKDType* const result = skd_type_result(entry->symbol.type);
	const SKDIRBindings inputs = entry->inputs;
	const SKDIRBindings outputs = entry->outputs;
	SKDUint32 entry_id = 0;
	for skd_slice_enumerate(i, wgsl->base.module->functions) {
		if (skd_slice_load(wgsl->base.module->functions, i) == entry) {
			entry_id = (SKDUint32)i;
			break;
		}
	}
	const SKDUint64 ctx_mask = wgsl->fn_contexts[entry_id];
	SKDBool has_loc_in = false;
	for skd_slice_enumerate(i, inputs) {
		const SKDIRBinding b = skd_slice_load(inputs, i);
		if (b.kind == SKD_IR_BIND_ATTRIBUTE || b.kind == SKD_IR_BIND_LOCATION) {
			has_loc_in = true;
			break;
		}
	}
	wgsl->needs_entry_in = has_loc_in;
	if (has_loc_in) {
		skd_stream_print(wgsl->types, SKD_STRING("struct EntryIn {\n"));
		for skd_slice_enumerate(i, inputs) {
			const SKDIRBinding b = skd_slice_load(inputs, i);
			if (b.kind != SKD_IR_BIND_ATTRIBUTE && b.kind != SKD_IR_BIND_LOCATION) {
				continue;
			}
			const SKDType* const pt = skd_slice_load(params, i);
			skd_stream_print_char(wgsl->types, '\t');
			skd_wgsl_print_location_attrs(wgsl, wgsl->types, b, pt, false);
			skd_fmt(wgsl->types, "in_{}: ", i);
			skd_wgsl_type(wgsl, wgsl->types, pt, SKD_WGSL_STRUCT_VALUE);
			skd_stream_print(wgsl->types, SKD_STRING(",\n"));
		}
		skd_stream_print(wgsl->types, SKD_STRING("};\n\n"));
	}

	SKDBool has_out = false;
	for skd_slice_enumerate(i, outputs) {
		const SKDIRBinding b = skd_slice_load(outputs, i);
		if (b.kind == SKD_IR_BIND_BUILTIN
		 && (b.number == SKD_IR_BUILTIN_POINTSIZE || b.number == SKD_IR_BUILTIN_CULLDISTANCE
		  || b.number == SKD_IR_BUILTIN_VIEWPORTID || b.number == SKD_IR_BUILTIN_LAYER))
		{
			continue;
		}
		has_out = true;
		break;
	}
	wgsl->needs_entry_out = has_out;
	if (has_out) {
		skd_stream_print(wgsl->types, SKD_STRING("struct EntryOut {\n"));
		for skd_slice_enumerate(i, outputs) {
			const SKDIRBinding b = skd_slice_load(outputs, i);
			const SKDType* const ft = skd_type_member(result, i);
			if (b.kind == SKD_IR_BIND_BUILTIN) {
				if (b.number == SKD_IR_BUILTIN_POINTSIZE || b.number == SKD_IR_BUILTIN_CULLDISTANCE
				 || b.number == SKD_IR_BUILTIN_VIEWPORTID || b.number == SKD_IR_BUILTIN_LAYER)
				{
					continue;
				}
				if (b.number == SKD_IR_BUILTIN_CLIPDISTANCE) {
					wgsl->uses_clip_distances = true;
				}
				skd_stream_print_char(wgsl->types, '\t');
				if (skd_ir_bind_invariant(b) && b.number == SKD_IR_BUILTIN_POSITION) {
					skd_stream_print(wgsl->types, SKD_STRING("@invariant "));
				}
				skd_fmt(wgsl->types, "@builtin({}) out_{}: ", SKD_WGSL_BUILTINS[b.number], i);
				skd_wgsl_type(wgsl, wgsl->types, ft, SKD_WGSL_STRUCT_VALUE);
				skd_stream_print(wgsl->types, SKD_STRING(",\n"));
			} else {
				skd_stream_print_char(wgsl->types, '\t');
				skd_wgsl_print_location_attrs(wgsl, wgsl->types, b, ft, true);
				skd_fmt(wgsl->types, "out_{}: ", i);
				skd_wgsl_type(wgsl, wgsl->types, ft, SKD_WGSL_STRUCT_VALUE);
				skd_stream_print(wgsl->types, SKD_STRING(",\n"));
			}
		}
		skd_stream_print(wgsl->types, SKD_STRING("};\n\n"));
	}

	SKDStream* const b = wgsl->bodies;
	if (entry->stage == SKD_IR_STAGE_VERTEX) {
		skd_stream_print(b, SKD_STRING("@vertex\n"));
	} else if (entry->stage == SKD_IR_STAGE_FRAGMENT) {
		skd_stream_print(b, SKD_STRING("@fragment\n"));
	} else {
		skd_fmt(b, "@compute @workgroup_size({}, {}, {})\n",
			entry->workgroup[0], entry->workgroup[1], entry->workgroup[2]);
	}
	skd_stream_print(b, SKD_STRING("fn main("));
	SKDLength ep = 0;
	if (has_loc_in) {
		skd_wgsl_separate(b, ep++);
		skd_stream_print(b, SKD_STRING("skd_in: EntryIn"));
	}
	// Pass builtins as standalone entry parameters so Tint preserves per-builtin uniformity
	// (packing workgroup_id alongside global_invocation_id in a struct taints workgroup_id).
	for (SKDUint32 c = 0; c < 64; c++) {
		if (!((ctx_mask >> c) & 1)) {
			continue;
		}
		const SKDString bname = SKD_WGSL_CONTEXTS[c].name;
		if (skd_string_length(bname) == 0) {
			skd_wgsl_fail(wgsl, "WGSL does not support context builtin '{}'",
				skd_ir_context_row((SKDIRContext)c)->name);
		}
		skd_wgsl_separate(b, ep++);
		skd_fmt(b, "@builtin({}) skd_ctx_{}: ", bname, c);
		skd_wgsl_print_context_type(b, c);
	}
	skd_stream_print_char(b, ')');
	if (has_out) {
		skd_stream_print(b, SKD_STRING(" -> EntryOut"));
	}
	skd_stream_print(b, SKD_STRING(" {\n"));
	for skd_slice_enumerate(i, inputs) {
		const SKDIRBinding bind = skd_slice_load(inputs, i);
		if (bind.kind == SKD_IR_BIND_ATTRIBUTE || bind.kind == SKD_IR_BIND_LOCATION) {
			const SKDIRValue arg = skd_slice_load(entry->args, i);
			skd_fmt(b, "\tlet r{} = skd_in.in_{};\n", arg, i);
		}
	}
	const SKDIRInsts none = { SKD_NULLPTR, 0 };
	const SKDWGSLFrame frame = { entry, SKD_NULLPTR, none, none, 0, 1, entry_id, true };
	skd_wgsl_emit_body(wgsl, b, &frame);
	skd_stream_print(b, SKD_STRING("}\n"));
}

static void skd_wgsl_write(SKDWGSL* wgsl, SKDStream* stream) {
	SKDBool directives = false;
	if (wgsl->uses_f16) {
		skd_stream_print(stream, SKD_STRING("enable f16;\n"));
		directives = true;
	}
	if (wgsl->uses_subgroups) {
		skd_stream_print(stream, SKD_STRING("enable subgroups;\n"));
		directives = true;
	}
	if (wgsl->uses_clip_distances) {
		skd_stream_print(stream, SKD_STRING("enable clip_distances;\n"));
		directives = true;
	}
	if (wgsl->uses_dual_source) {
		skd_stream_print(stream, SKD_STRING("enable dual_source_blending;\n"));
		directives = true;
	}
	if (wgsl->uses_primitive_index) {
		skd_stream_print(stream, SKD_STRING("enable primitive_index;\n"));
		directives = true;
	}
	if (directives) {
		skd_stream_print_char(stream, '\n');
	}
	for (SKDLength i = 0; i < SKD_COUNTOF(wgsl->buffers); i++) {
		SKDString text;
		skd_buffer_stream_result(&wgsl->buffers[i], &text);
		skd_stream_print(stream, text);
	}
}

#define SKD_WGSL_SCRATCH(o, V, H, M, S) \
	V(o, indexes, SKDWGSLIndex, 64) \
	V(o, fn_names, SKDString, 16) \
	V(o, fn_order, SKDUint32, 16) \
	V(o, fn_contexts, SKDUint64, 16) \
	V(o, fn_reached, SKDBool, 16) \
	V(o, global_names, SKDString, 16) \
	V(o, global_uses, SKDUint8, 16) \
	V(o, global_atomic, SKDUint8, 16) \
	V(o, samples, SKDUint8, 16) \
	V(o, structs, SKDWGSLStructKey, 16) \
	V(o, atomic_fields, SKDWGSLAtomicField, 8) \
	V(o, wrappers, SKDWGSLWrapKey, 8) \
	V(o, conv_helpers, SKDString, 8) \
	S(o, names, 64) \
	M(o, prefixes, 64) \
	S(o, reserved, 256) \
	H(o, global_map)

static void skd_wgsl_execute(SKDStack* stack, void* udata) {
	SKDWGSL* const wgsl = (SKDWGSL*)udata;
	SKDGenerator* const base = &wgsl->base;
	SKDContext* const ctx = base->ctx;
	SKDStream** const streams[] = { &wgsl->types, &wgsl->globals, &wgsl->helpers, &wgsl->bodies };
	wgsl->text = stack->arena;
	skd_acquire_scratch_members(SKD_WGSL_SCRATCH, wgsl)
	skd_wgsl_add_reserved(wgsl, SKD_WGSL_RESERVED_WORDS);
	const SKDLength n_fns = skd_slice_length(base->module->functions);
	const SKDLength n_globals = skd_slice_length(base->module->globals);
	wgsl->counts = skd_ir_bind_counts(base->module);
	skd_vec_resize(ctx, wgsl->fn_names, n_fns);
	skd_vec_resize(ctx, wgsl->fn_contexts, n_fns);
	skd_vec_resize(ctx, wgsl->fn_reached, n_fns);
	skd_vec_resize(ctx, wgsl->global_names, n_globals);
	skd_vec_resize(ctx, wgsl->global_uses, n_globals);
	skd_vec_resize(ctx, wgsl->global_atomic, n_globals);
	skd_vec_resize(ctx, wgsl->samples, n_globals);
	for (SKDLength i = 0; i < SKD_COUNTOF(streams); i++) {
		*streams[i] = skd_acquire_scratch_stream(ctx, &wgsl->buffers[i]);
	}
	skd_generator_find_entry(base, SKD_STRING("WGSL"), SKD_STATUS_GEN);
	skd_wgsl_prescan(wgsl);
	skd_wgsl_declare_globals(wgsl);
	skd_wgsl_emit_functions(wgsl);
	skd_wgsl_emit_entry(wgsl);
	skd_wgsl_emit_math_helpers(wgsl);
	skd_wgsl_write(wgsl, base->stream);
	for (SKDLength i = SKD_COUNTOF(wgsl->buffers); i > 0; i--) {
		skd_release_scratch_stream(ctx, &wgsl->buffers[i - 1]);
	}
	skd_release_scratch_members(SKD_WGSL_SCRATCH, wgsl)
}

#undef SKD_WGSL_SCRATCH

SKDStatus skd_gen_wgsl(SKDGenerator base) {
	SKDWGSL wgsl;
	return skd_gen_execute(&wgsl.base, sizeof wgsl, base, skd_wgsl_execute);
}
