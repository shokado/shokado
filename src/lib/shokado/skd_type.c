#include "skd_type.h"
#include "skd_context.h"
#include "skd_fmt.h"
#include "skd_system.h"
#include "skd_stream.h"
#include "skd_math.h"

typedef struct SKDTypeScalarEntry SKDTypeScalarEntry;

struct SKDTypeScalarEntry {
	SKDString      name;
	const SKDType* type;
};

#define SKD_TYPE_NATURAL(kind, bits) \
	(SKD_SCALAR_KIND_##kind == SKD_SCALAR_KIND_BOOL ? 1 : (bits) / 8)
#define SKD(name, text, kind, bits, ...) \
	const SKDType SKD_TYPE_##name = { \
		SKD_TYPE_KIND_SCALAR, 1, SKD_TYPE_TEXELS, 0, { SKD_NULLPTR, 0 }, { SKD_NULLPTR, 0 }, \
		{ { SKD_SCALAR_KIND_##kind, bits } }, \
		bits | 1u << (SKD_TYPE_CONTENT_SCALARS + SKD_SCALAR_KIND_##kind) \
		  | 1u << (SKD_TYPE_CONTENT_KINDS + SKD_TYPE_KIND_SCALAR), \
		1, 1, (bits) / 8, SKD_TYPE_NATURAL(kind, bits), (bits) / 8 \
	};
#include "tab/scalar.inl"
#undef SKD_TYPE_NATURAL

#define SKD_TYPE_POISON_INIT { \
	SKD_TYPE_KIND_POISON, 1, SKD_TYPE_TEXELS, 0, { SKD_NULLPTR, 0 }, { SKD_NULLPTR, 0 }, \
	{ { SKD_SCALAR_KIND_BOOL, 0 } }, \
	1u << (SKD_TYPE_CONTENT_SCALARS + SKD_SCALAR_KIND_BOOL) \
	  | 1u << (SKD_TYPE_CONTENT_KINDS + SKD_TYPE_KIND_POISON), 0, 0xffffffffu, 1, 1, 0 \
}
const SKDType SKD_TYPE_POISON = SKD_TYPE_POISON_INIT;
const SKDType SKD_TYPE_UNRESOLVED = SKD_TYPE_POISON_INIT;
#undef SKD_TYPE_POISON_INIT

static const SKDTypeScalarEntry SKD_TYPE_SCALARS[] = {
#define SKD(name, text, ...) { SKD_STRING_INIT(#text), &SKD_TYPE_##name },
#include "tab/scalar.inl"
};

enum SKDTypeRow {
#define SKD(name, ...) SKD_TYPE_ROW_##name,
#include "tab/scalar.inl"
};

#define SKD_TYPE_ROW_KEY(kind, bits) ((SKDUint64)(bits) << 32 | (kind))

#define SKD_TYPE_SPACE_BIT(space) (1u << SKD_SPACE_##space)

#define SKD_TYPE_SCALAR_FORM 1u
#define SKD_TYPE_VECTOR_FORM 2u

static const struct {
	SKDString name;
	SKDUint8  kinds;
	SKDUint8  forms;
	SKDUint8  spaces;
} SKD_TYPE_BOUNDS[] = {
#define SKD(name, text, bools, sints, uints, floats, scalar, vector, thread, workgroup, storage, \
            constant, image) \
	{ SKD_STRING_INIT(text), \
	  bools * SKD_KINDS_BOOL | sints * SKD_KINDS_SINT \
	  | uints * SKD_KINDS_UINT | floats * SKD_KINDS_FLOAT, \
	  scalar * SKD_TYPE_SCALAR_FORM | vector * SKD_TYPE_VECTOR_FORM, \
	  thread * SKD_TYPE_SPACE_BIT(THREAD) | workgroup * SKD_TYPE_SPACE_BIT(WORKGROUP) \
	  | storage * SKD_TYPE_SPACE_BIT(STORAGE) | constant * SKD_TYPE_SPACE_BIT(CONSTANT) \
	  | image * SKD_TYPE_SPACE_BIT(IMAGE) },
#include "tab/bound.inl"
};

static SKDType skd_type_blank(SKDTypeKind kind) {
	SKDType type;
	skd_memory_fill(&type, 0, sizeof type);
	type.kind = kind;
	skd_type_derive(&type);
	return type;
}

SKDBool skd_type_component(const SKDType* type, SKDScalarType* scalar) {
	switch (type->kind) {
	case SKD_TYPE_KIND_SCALAR: *scalar = type->as.scalar; return true;
	case SKD_TYPE_KIND_VECTOR: case SKD_TYPE_KIND_MATRIX:
		return skd_type_component(*skd_slice_data(type->parts), scalar);
	default: return false;
	}
}

SKDScalarType skd_type_scalar_of(const SKDType* type) {
	SKDScalarType scalar = skd_type_scalar_make(SKD_SCALAR_KIND_SINT, 32);
	skd_type_component(skd_type_underlying(type), &scalar);
	return scalar;
}

SKDLength skd_type_length(const SKDType* type) {
	switch (type->kind) {
	case SKD_TYPE_KIND_VECTOR: case SKD_TYPE_KIND_MATRIX:
	case SKD_TYPE_KIND_ARRAY:  return skd_type_count(type, 0);
	case SKD_TYPE_KIND_TABLE: return (SKDLength)skd_type_key_count(*skd_slice_data(type->parts));
	case SKD_TYPE_KIND_STRUCT: case SKD_TYPE_KIND_TUPLE:
	case SKD_TYPE_KIND_OPTION: return skd_slice_length(type->parts);
	default: return 0;
	}
}

const SKDType* skd_type_elem(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_TABLE
		? skd_type_member(type, 0)
		: SKD_NULLPTR;
}

const SKDType* skd_type_member(const SKDType* type, SKDLength index) {
	switch (type->kind) {
	case SKD_TYPE_KIND_VECTOR: case SKD_TYPE_KIND_MATRIX:
	case SKD_TYPE_KIND_ARRAY: return *skd_slice_data(type->parts);
	case SKD_TYPE_KIND_TABLE: return skd_slice_load(type->parts, 1);
	case SKD_TYPE_KIND_STRUCT: case SKD_TYPE_KIND_TUPLE:
	case SKD_TYPE_KIND_OPTION: return skd_slice_load(type->parts, index);
	default: return SKD_NULLPTR;
	}
}

SKDLength skd_type_name_count(const SKDType* nominal) {
	switch (nominal->kind) {
	case SKD_TYPE_KIND_STRUCT: return skd_type_length(nominal);
	case SKD_TYPE_KIND_ENUM:   return skd_slice_length(nominal->as.enumeration.enums);
	default:                   return 0;
	}
}

SKDString skd_type_name(const SKDType* nominal, SKDLength index) {
	return nominal->kind == SKD_TYPE_KIND_STRUCT
		? nominal->as.structure.names[index]
		: skd_slice_addr(nominal->as.enumeration.enums, index)->name;
}

SKDArgs skd_type_generics(const SKDType* type) {
	const SKDBool listed = type->kind == SKD_TYPE_KIND_SIGNATURE || type->kind == SKD_TYPE_KIND_STRUCT
	                    || type->kind == SKD_TYPE_KIND_FUNCTION;
	const SKDLength count = listed ? skd_slice_length(type->args) : 0;
	return skd_agg(SKDArgs){ skd_slice_data(type->args), count };
}

SKDTypes skd_type_params(const SKDType* type) {
	if (type->kind != SKD_TYPE_KIND_SIGNATURE) {
		return type->parts;
	}
	return skd_agg(SKDTypes){ skd_slice_addr(type->parts, 1), type->as.signature.arity };
}

const SKDType* skd_type_scalar_part(const SKDType* type) {
	switch (type->kind) {
	case SKD_TYPE_KIND_SCALAR: return type;
	case SKD_TYPE_KIND_PARAM:
		return SKD_TYPE_BOUNDS[type->as.param.bound].forms == SKD_TYPE_SCALAR_FORM ? type : SKD_NULLPTR;
	case SKD_TYPE_KIND_VECTOR: case SKD_TYPE_KIND_MATRIX:
		return skd_type_scalar_part(*skd_slice_data(type->parts));
	default: return SKD_NULLPTR;
	}
}

SKDUint32 skd_type_kinds(const SKDType* type) {
	const SKDType* const part = skd_type_scalar_part(type);
	if (!part) {
		return 0;
	} else if (part->kind == SKD_TYPE_KIND_PARAM) {
		return SKD_TYPE_BOUNDS[part->as.param.bound].kinds;
	}
	return 1u << part->as.scalar.kind;
}

SKDBool skd_type_product(const SKDType* lhs, const SKDType* rhs, SKDArg* cols, SKDArg* rows) {
	const SKDBool lm = lhs->kind == SKD_TYPE_KIND_MATRIX;
	const SKDBool rm = rhs->kind == SKD_TYPE_KIND_MATRIX;
	const SKDTypeKind other = lm ? rhs->kind : lhs->kind;
	if (!(lm || rm) || (other != SKD_TYPE_KIND_VECTOR && other != SKD_TYPE_KIND_MATRIX)
	 || skd_type_scalar_part(lhs) != skd_type_scalar_part(rhs))
	{
		return false;
	}
	const SKDArg length = skd_slice_load(rhs->args, 0);
	const SKDArg inner = rm ? skd_slice_load(skd_slice_data(rhs->parts)[0]->args, 0) : length;
	*cols = lm && rm ? length : skd_arg_of(SKD_NULLPTR);
	*rows = lm ? skd_slice_load(skd_slice_data(lhs->parts)[0]->args, 0) : length;
	return skd_arg_equal(skd_slice_load(lhs->args, 0), inner);
}

SKDSint32 skd_type_domain_compare(SKDScalarType scalar, SKDUint64 a, SKDUint64 b) {
	const SKDFloat32 x = skd_f32_from_bits((SKDUint32)a);
	const SKDFloat32 y = skd_f32_from_bits((SKDUint32)b);
	switch (scalar.kind) {
	case SKD_SCALAR_KIND_SINT:  return SKD_COMPARE((SKDSint64)a, (SKDSint64)b);
	case SKD_SCALAR_KIND_FLOAT: return SKD_COMPARE(x, y);
	default:                    return SKD_COMPARE(a, b);
	}
}

SKDUint64 skd_type_domain_count(const SKDType* domain) {
	return domain->as.domain.positions[skd_slice_length(domain->as.domain.ranges)];
}

static SKDBool skd_type_is_in_range(SKDScalarType scalar, SKDRange range, SKDUint64 value) {
	if (scalar.kind != SKD_SCALAR_KIND_FLOAT) {
		return skd_type_domain_compare(scalar, range.high, value) >= 0;
	}
	const SKDFloat32 x = skd_f32_from_bits((SKDUint32)value);
	const SKDFloat32 low = skd_f32_from_bits((SKDUint32)range.low);
	return x >= low && x <= skd_f32_from_bits((SKDUint32)range.high);
}

SKDBool skd_type_domain_find(const SKDType* domain, SKDUint64 value, SKDUint64* position) {
	const SKDScalarType scalar = skd_type_scalar_of(domain);
	const SKDRange* const ranges = skd_slice_data(domain->as.domain.ranges);
	SKDLength low = 0, high = skd_slice_length(domain->as.domain.ranges);
	while (low < high) {
		const SKDLength middle = low + (high - low) / 2;
		if (skd_type_domain_compare(scalar, value, ranges[middle].low) < 0) {
			high = middle;
		} else {
			low = middle + 1;
		}
	}
	if (low == 0 || !skd_type_is_in_range(scalar, ranges[low - 1], value)) {
		return false;
	}
	const SKDUint64 offset = scalar.kind == SKD_SCALAR_KIND_FLOAT ? 0 : value - ranges[low - 1].low;
	*position = domain->as.domain.positions[low - 1] + offset;
	return true;
}

SKDUint64 skd_type_key_count(const SKDType* keys) {
	return keys->kind == SKD_TYPE_KIND_DOMAIN
		? skd_type_domain_count(keys)
		: skd_slice_length(keys->as.enumeration.enums);
}

SKDBool skd_type_key_find(const SKDType* keys, SKDUint64 value, SKDUint64* position) {
	return keys->kind == SKD_TYPE_KIND_DOMAIN
		? skd_type_domain_find(keys, value, position)
		: skd_type_enum_find(keys, (SKDSint64)value, position);
}

SKDBool skd_type_enum_find(const SKDType* enumeration, SKDSint64 value, SKDUint64* position) {
	const SKDEnumerator* const enums = skd_slice_data(enumeration->as.enumeration.enums);
	const SKDUint32* const order = enumeration->as.enumeration.order;
	const SKDLength count = skd_slice_length(enumeration->as.enumeration.enums);
	SKDLength low = 0, high = count;
	while (low < high) {
		const SKDLength middle = low + (high - low) / 2;
		if (enums[order[middle]].value < value) {
			low = middle + 1;
		} else {
			high = middle;
		}
	}
	const SKDBool found = low < count && enums[order[low]].value == value;
	if (found) {
		*position = order[low];
	}
	return found;
}

static SKDSint32 skd_type_enum_compare(const void* udata, const void* a, const void* b) {
	const SKDEnumerator* const enums = (const SKDEnumerator*)udata;
	return SKD_COMPARE(enums[*(const SKDUint32*)a].value, enums[*(const SKDUint32*)b].value);
}

SKDBool skd_type_index(SKDContext* ctx, const SKDAllocator* allocator, SKDType* type) {
	const SKDEnums enums = type->as.enumeration.enums;
	const SKDLength count = skd_slice_length(enums);
	if (type->kind == SKD_TYPE_KIND_DOMAIN) {
		const SKDLength n_positions = skd_slice_length(type->as.domain.ranges) + 1;
		type->as.domain.positions = SKD_ALLOC_ARRAY(ctx, allocator, SKDUint64, n_positions, true);
		return type->as.domain.positions != SKD_NULLPTR;
	} else if (type->kind != SKD_TYPE_KIND_ENUM || count == 0) {
		return true;
	}
	SKDRange* const runs = SKD_ALLOC_ARRAY(ctx, allocator, SKDRange, count, true);
	SKDUint64* const positions = SKD_ALLOC_ARRAY(ctx, allocator, SKDUint64, count + 1, true);
	if (!runs || !positions) {
		return false;
	}
	type->as.enumeration.runs = skd_agg(SKDRanges){ runs, 0 };
	type->as.enumeration.positions = positions;
	SKDUint32* const order = SKD_ALLOC_ARRAY(ctx, allocator, SKDUint32, count, false);
	SKDArena* const scratch = skd_acquire_scratch(ctx);
	SKDUint32* const spare = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDUint32, count, false);
	if (order && spare) {
		for (SKDLength i = 0; i < count; i++) {
			order[i] = (SKDUint32)i;
		}
		skd_sort(order, spare, count, sizeof(SKDUint32), skd_type_enum_compare, skd_slice_data(enums));
		type->as.enumeration.order = order;
	}
	skd_release_scratch(ctx, scratch);
	return order && spare;
}

SKDType skd_type_void(void) {
	return skd_type_blank(SKD_TYPE_KIND_TUPLE);
}

SKDType skd_type_scalar(SKDScalarKind kind, SKDUint32 bits) {
	SKDType type = skd_type_blank(SKD_TYPE_KIND_SCALAR);
	type.as.scalar = skd_type_scalar_make(kind, bits);
	return type;
}

SKDType skd_type_space(SKDSpace space) {
	SKDType type = skd_type_blank(SKD_TYPE_KIND_SPACE);
	type.as.space = space;
	return type;
}

SKDType skd_type_compose(SKDTypeKind kind, const SKDType** parts, SKDLength count) {
	SKDType type = skd_type_blank(kind);
	type.parts = skd_agg(SKDTypes){ parts, count };
	return type;
}

void skd_type_sequential(SKDSequentialType* seq, SKDTypeKind kind, const SKDType* elem,
                         SKDUint64 count)
{
	seq->elem = elem;
	seq->value = count;
	seq->count = skd_arg_value(&SKD_TYPE_U32, &seq->value, 1);
	seq->type = skd_type_compose(kind, &seq->elem, 1);
	seq->type.args = skd_agg(SKDArgs){ &seq->count, 1 };
}

SKDType skd_type_param(SKDString name, SKDUint32 index, SKDBound bound) {
	SKDType type = skd_type_blank(SKD_TYPE_KIND_PARAM);
	type.as.param.name = name;
	type.as.param.index = index;
	type.as.param.bound = bound;
	return type;
}

SKDString skd_type_bound_name(SKDBound bound) {
	return SKD_TYPE_BOUNDS[bound].name;
}

SKDUint32 skd_type_bound_kinds(SKDBound bound) {
	return SKD_TYPE_BOUNDS[bound].kinds;
}

SKDBool skd_type_bound_restrict(SKDBound bound, SKDUint32 kinds, SKDBound* found) {
	const SKDUint8 forms = SKD_TYPE_BOUNDS[bound].forms;
	const SKDUint8 spaces = SKD_TYPE_BOUNDS[bound].spaces;
	for (SKDLength n = SKD_COUNTOF(SKD_TYPE_BOUNDS), i = 0; i < n; i++) {
		if (SKD_TYPE_BOUNDS[i].kinds == kinds && SKD_TYPE_BOUNDS[i].forms == forms
		 && SKD_TYPE_BOUNDS[i].spaces == spaces)
		{
			*found = (SKDBound)i;
			return kinds != 0;
		}
	}
	return false;
}

SKDBool skd_type_bound_find(SKDString name, SKDBound* bound) {
	for (SKDLength i = 0; i < SKD_BOUND_COUNT; i++) {
		if (skd_string_equal(SKD_TYPE_BOUNDS[i].name, name)) {
			*bound = (SKDBound)i;
			return true;
		}
	}
	return false;
}

SKDBool skd_arg_allows(const SKDType* param, SKDArg arg) {
	if (skd_type_is_const_param(param)) {
		return skd_arg_has_value(arg) || skd_type_is_const_param(arg.type);
	} else if (skd_arg_has_value(arg)) {
		return false;
	} else if (skd_type_is_function(param)) {
		return skd_type_is_function(arg.type);
	}
	return skd_type_bound_allows(param->as.param.bound, arg.type);
}

SKDBool skd_type_is_space(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_SPACE
	    || (type->kind == SKD_TYPE_KIND_PARAM && SKD_TYPE_BOUNDS[type->as.param.bound].spaces != 0);
}

static SKDBool skd_type_spaces_in(const SKDType* space, SKDBound bound) {
	const SKDUint32 spaces = space->kind == SKD_TYPE_KIND_SPACE
		? 1u << space->as.space
		: SKD_TYPE_BOUNDS[space->as.param.bound].spaces;
	return (spaces & ~(SKDUint32)SKD_TYPE_BOUNDS[bound].spaces) == 0;
}

SKDBool skd_type_readable(const SKDType* space) {
	return skd_type_spaces_in(space, SKD_BOUND_READABLE);
}

SKDBool skd_type_writable(const SKDType* space) {
	return skd_type_spaces_in(space, SKD_BOUND_WRITABLE);
}

SKDBool skd_type_bound_allows(SKDBound bound, const SKDType* type) {
	const SKDBool space = skd_type_is_space(type);
	if (skd_type_is_function(type) || skd_type_is_const_param(type)) {
		return false;
	} else if (space || SKD_TYPE_BOUNDS[bound].spaces != 0) {
		return space && skd_type_spaces_in(type, bound);
	} else if (bound == SKD_BOUND_ANY) {
		return true;
	}
	const SKDBound have = type->kind == SKD_TYPE_KIND_PARAM ? type->as.param.bound : SKD_BOUND_ANY;
	const SKDUint32 forms = SKD_TYPE_BOUNDS[have].forms
	                      | (type->kind == SKD_TYPE_KIND_SCALAR ? SKD_TYPE_SCALAR_FORM : 0)
	                      | (type->kind == SKD_TYPE_KIND_VECTOR ? SKD_TYPE_VECTOR_FORM : 0);
	const SKDUint32 kinds = SKD_TYPE_BOUNDS[have].kinds | skd_type_kinds(type);
	return forms != 0 && (forms & ~SKD_TYPE_BOUNDS[bound].forms) == 0 && kinds != 0
	    && (kinds & ~SKD_TYPE_BOUNDS[bound].kinds) == 0;
}

SKDBool skd_type_fits_handle(const SKDType* handle, const SKDType* bits) {
	const SKDScalarType scalar = skd_type_scalar_of(bits);
	const SKDUint32 words = skd_type_is_sampled(handle) ? 4 : 2;
	if (scalar.kind != SKD_SCALAR_KIND_UINT) {
		return false;
	} else if (bits->kind == SKD_TYPE_KIND_VECTOR) {
		return skd_type_lanes(bits) == words && scalar.bits == 32;
	} else if (bits->kind != SKD_TYPE_KIND_SCALAR || words != 2) {
		return false;
	}
	return scalar.bits == 64 || scalar.bits == 32;
}

#define ANY SKD_TYPE_ANY_COUNT
#define ALL 0xffffffffu
#define K(kind) (1u << SKD_TYPE_KIND_##kind)
#define S(kind) (1u << SKD_SCALAR_KIND_##kind)
#define PAYLOADS \
	(ALL & ~(K(TUPLE) | K(OPTION) | K(REFERENCE) | K(SIGNATURE) | K(FUNCTION) | K(SPACE)))

const SKDTypeKindRow SKD_TYPE_KINDS[] = {
#define SKD(name, text, ir, least, most, args, low, high, first, lanes, nominal) \
	{ SKD_STRING_INIT(text), ir, least, most, args, low, high, first, lanes, nominal },
#include "tab/type_kind.inl"
};

#undef PAYLOADS
#undef S
#undef K
#undef ALL
#undef ANY

SKDBool skd_type_fits_kind(const SKDType* type) {
	const SKDTypeKindRow* const row = &SKD_TYPE_KINDS[type->kind];
	const SKDLength n_parts = skd_slice_length(type->parts);
	const SKDLength n_args = skd_slice_length(type->args);
	return row->ir && n_parts >= row->least && n_parts <= row->most
	    && (row->args == SKD_TYPE_ANY_COUNT || n_args == row->args);
}

const SKDImageDimensionRow SKD_IMAGE_DIMENSIONS[] = {
#define SKD(name, dimensions, coordinates, sizes, layer_lane, layered, multisampled, flat, sparse, \
            fetch) \
	{ dimensions, coordinates, sizes, layer_lane, layered, multisampled, flat, sparse, fetch },
#include "tab/image_dimension.inl"
};

SKDImageDimension skd_type_dimension_row(SKDUint32 dimensions) {
	switch (dimensions) {
#define SKD(name, dimensions, ...) case dimensions: return SKD_IMAGE_##name;
#include "tab/image_dimension.inl"
	default: return SKD_IMAGE_NONE;
	}
}

static const SKDString SKD_TYPE_IMAGE_NAMES[] = {
#define SKD(name, text) SKD_STRING_INIT(text),
#include "tab/image_kind.inl"
};

static const SKDString SKD_TYPE_SPACES[] = {
#define SKD(name, text, ...) SKD_STRING_INIT(text),
#include "tab/space.inl"
};

SKDString skd_type_space_name(SKDSpace space) {
	return SKD_TYPE_SPACES[space];
}

SKDBool skd_type_space_find(SKDString name, SKDSpace* space) {
	const SKDLength n = SKD_COUNTOF(SKD_TYPE_SPACES);
	const SKDLength at = skd_string_search(SKD_TYPE_SPACES, n, sizeof(SKDString), name);
	if (at < n) {
		*space = (SKDSpace)at;
	}
	return at < n;
}

SKDBool skd_type_builtin_at(SKDLength index, SKDScalarType* scalar, SKDUint32* cols,
                            SKDUint32* rows)
{
	for (SKDLength n = SKD_COUNTOF(SKD_TYPE_SCALARS), i = 0; i < n; i++) {
		const SKDScalarType entry = SKD_TYPE_SCALARS[i].type->as.scalar;
		const SKDLength n_types = entry.kind == SKD_SCALAR_KIND_FLOAT ? 13 : 4;
		if (index < n_types) {
			const SKDUint32 at = (SKDUint32)index, matrix = at - 4;
			*scalar = entry;
			if (at < 4) {
				*cols = 0;
				*rows = at + 1;
			} else {
				*cols = matrix / 3 + 2;
				*rows = matrix % 3 + 2;
			}
			return true;
		}
		index -= n_types;
	}
	return false;
}

static SKDUint32 skd_type_saturate(SKDUint64 a, SKDUint64 b, SKDBool product) {
	const SKDUint64 most = 0xffffffffu;
	const SKDUint64 value = product
		? (b != 0 && a > most / b ? most : a * b)
		: a + b;
	return (SKDUint32)SKD_MIN(value, most);
}

static SKDUint64 skd_layout_bytes(SKDScalarType scalar) {
	return scalar.bits / 8;
}

static SKDUint64 skd_layout_align(const SKDType* type, SKDLayoutRule rule) {
	type = skd_type_underlying(type);
	const SKDBool repeats = type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_TABLE
	                     || type->kind == SKD_TYPE_KIND_MATRIX;
	if (type->kind == SKD_TYPE_KIND_STRUCT) {
		return type->align;
	} else if (rule == SKD_LAYOUT_STD140 && repeats) {
		return SKD_ALIGN(type->align, 16);
	} else if (rule != SKD_LAYOUT_SCALAR) {
		return type->align;
	} else if (type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_TABLE) {
		return skd_layout_align(skd_type_elem(type), rule);
	}
	return skd_type_is_handle(type) ? 8 : skd_layout_bytes(skd_type_scalar_of(type));
}

// Every type but a struct has one layout: vectors of three are aligned as four, and arrays and
// matrices step by the size of an element or column rounded up to its alignment. The rule of a
// struct only changes the alignment of its fields and of the struct.
static void skd_layout_struct(SKDType* type) {
	SKDStructType* const structure = &type->as.structure;
	const SKDLayoutRule rule = (SKDLayoutRule)structure->layout;
	const SKDUint64 over = SKD_TYPE_SIZE_LIMIT + 1;
	SKDUint64 size = 0;
	SKDUint64 align = 1;
	for skd_slice_enumerate(i, type->parts) {
		const SKDType* const field = skd_slice_load(type->parts, i);
		const SKDUint64 boundary = skd_layout_align(field, rule);
		const SKDUint64 offset = SKD_ALIGN(size, boundary);
		structure->offsets[i] = offset;
		// Saturate to 1B > SKD_TYPE_SIZE_LIMIT.
		size = SKD_MIN(offset + SKD_MIN(field->size, over), over);
		align = SKD_MAX(align, boundary);
	}
	if (rule == SKD_LAYOUT_STD140) {
		align = SKD_ALIGN(align, 16);
	}
	type->size = SKD_ALIGN(size, align);
	type->align = (SKDUint32)align;
}

static void skd_layout_type(SKDType* type, const SKDType* member, SKDUint64 length) {
	const SKDTypeKind kind = type->kind;
	const SKDBool has_underlying = kind == SKD_TYPE_KIND_ENUM || kind == SKD_TYPE_KIND_DOMAIN
	                            || skd_type_is_free_option(type);
	const SKDType* const underlying = has_underlying && skd_slice_length(type->parts) != 0
		? *skd_slice_data(type->parts)
		: SKD_NULLPTR;
	SKDUint64 size = 0;
	SKDUint64 align = 1;
	if (kind == SKD_TYPE_KIND_SCALAR) {
		size = skd_layout_bytes(type->as.scalar);
		align = size;
	} else if (underlying) {
		size = underlying->size;
		align = underlying->align;
	} else if (kind == SKD_TYPE_KIND_VECTOR && member) {
		size = member->size * length;
		align = member->size * (length == 2 ? 2 : 4);
	} else if (member) {
		const SKDUint64 over = SKD_TYPE_SIZE_LIMIT + 1;
		const SKDUint64 stride = SKD_ALIGN(SKD_MIN(member->size, over), member->align);
		const SKDBool padded = stride % 16 != 0 || (member->flags & SKD_TYPE_PADDED);
		size = length != 0 && stride > over / length ? over : stride * length;
		align = member->align;
		type->flags |= padded ? SKD_TYPE_PADDED : 0;
	} else if (skd_type_is_handle(type)) {
		size = skd_type_is_sampled(type) ? 16 : 8;
		align = size;
	} else if (kind == SKD_TYPE_KIND_REFERENCE) {
		size = 8;
		align = size;
	} else if (kind == SKD_TYPE_KIND_OPTION && skd_slice_length(type->parts) != 0) {
		const SKDType* const payload = *skd_slice_data(type->parts);
		align = SKD_MAX(payload->align, 4);
		size = SKD_ALIGN(skd_layout_offset(type, 1) + 4, align);
		type->flags |= size % 16 != 0 || (payload->flags & SKD_TYPE_PADDED) ? SKD_TYPE_PADDED : 0;
	}
	type->size = size;
	type->align = (SKDUint32)align;
}

static SKDBool skd_type_texels_fit(const SKDType* type) {
	if (type->kind != SKD_TYPE_KIND_IMAGE || skd_slice_length(type->parts) == 0) {
		return true;
	}
	const SKDType* const texel = *skd_slice_data(type->parts);
	if (texel->kind != SKD_TYPE_KIND_SCALAR) {
		return true;
	}
	return texel->as.scalar.bits == 32 && texel->as.scalar.kind != SKD_SCALAR_KIND_BOOL;
}

static SKDBool skd_type_is_param(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_PARAM;
}

static void skd_type_derive_signature(SKDType* type) {
	SKDSignatureType* const signature = &type->as.signature;
	const SKDTypes params = skd_type_params(type);
	const SKDArgs generics = skd_type_generics(type);
	SKDLength functions = 0;
	SKDLength statics = 0;
	SKDLength constants = 0;
	SKDLength declared = 0;
	for skd_slice_enumerate(i, params) {
		const SKDType* const param = skd_slice_load(params, i);
		const SKDBool function = skd_type_is_function(param);
		functions += function;
		statics += function || skd_type_is_const_param_at(type, i);
		type->flags |= param->kind == SKD_TYPE_KIND_SIGNATURE ? SKD_TYPE_FUNCTIONS : 0;
	}
	signature->functions = (SKDUint8)functions;
	signature->statics = (SKDUint8)statics;
	const SKDLength first = skd_type_static_first(type);
	for skd_slice_enumerate(i, generics) {
		const SKDBool constant = skd_type_is_constant(skd_slice_load(generics, i));
		constants += constant;
		declared += constant && i < first;
	}
	signature->constants = constants;
	signature->declared_constants = declared;
	const SKDTypes results = skd_type_results(type);
	SKDUint64 at = 0;
	for skd_slice_enumerate(i, params) {
		signature->frame[i] = skd_type_place(skd_slice_load(params, i), &at);
	}
	for skd_slice_enumerate(i, results) {
		signature->frame[signature->arity + i] = skd_type_place(skd_slice_load(results, i), &at);
	}
	signature->frame_size = SKD_ALIGN(at, 16);
}

static void skd_type_derive_keys(SKDType* type) {
	SKDEnumType* const enumeration = &type->as.enumeration;
	SKDRange* const runs = skd_slice_data(enumeration->runs);
	SKDUint64* const positions = enumeration->positions;
	const SKDBool enumerated = type->kind == SKD_TYPE_KIND_ENUM;
	const SKDLength count = enumerated && positions ? skd_slice_length(enumeration->enums) : 0;
	SKDLength n_runs = 0;
	for (SKDLength i = 0; i < count; i++) {
		const SKDUint64 value = (SKDUint64)skd_slice_addr(enumeration->enums, i)->value;
		if (n_runs != 0 && value - runs[n_runs - 1].high == 1) {
			runs[n_runs - 1].high = value;
			continue;
		}
		runs[n_runs++] = skd_agg(SKDRange){ value, value };
	}
	if (enumerated) {
		enumeration->runs = skd_agg(SKDRanges){ runs, n_runs };
	}
	if (!positions) {
		return;
	}
	const SKDRanges ranges = type->as.domain.ranges;
	const SKDBool real = !enumerated && skd_type_scalar_of(type).kind == SKD_SCALAR_KIND_FLOAT;
	positions[0] = 0;
	for skd_slice_enumerate(i, ranges) {
		const SKDRange range = skd_slice_load(ranges, i);
		positions[i + 1] = skd_type_domain_advance(positions[i], real ? 1 : range.high - range.low + 1);
	}
}

#define SKD_TYPE_DERIVE_BIT(name, combine, over, test) \
	SKD_TYPE_DERIVE_##combine(SKD_TYPE_##name, test(type), SKD_TYPE_OVER_##over)
#define SKD_TYPE_DERIVE_OR(bit, own, over)   flags |= own || (over & bit) ? bit : 0;
#define SKD_TYPE_DERIVE_AND(bit, own, over)  flags |= own && (parts_every & bit) ? bit : 0;
#define SKD_TYPE_OVER_ALL                    (parts_any | args_any)
#define SKD_TYPE_OVER_MEMBERS                (members ? parts_any : 0)
#define SKD_TYPE_OVER_LAST                   last
#define SKD_TYPE_DERIVE_LAYOUT(...)
#define SKD_TYPE_DERIVE_RULE(...)
#define SKD_TYPE_DERIVE_ID(...)
#define SKD_TYPE_DERIVE_COUNT(...)
#define SKD_TYPE_DERIVE_MASK(...)
#define SKD_TYPE_DERIVE_SLICE(...)

void skd_type_derive(SKDType* type) {
	const SKDUint32 most = 0xffffffffu;
	const SKDTypeKind kind = type->kind;
	const SKDLength count = skd_slice_length(type->parts);
	const SKDBool fields = kind == SKD_TYPE_KIND_STRUCT;
	const SKDBool array = kind == SKD_TYPE_KIND_ARRAY || kind == SKD_TYPE_KIND_TABLE;
	const SKDBool repeats = array || kind == SKD_TYPE_KIND_VECTOR || kind == SKD_TYPE_KIND_MATRIX;
	const SKDBool option = kind == SKD_TYPE_KIND_OPTION;
	const SKDBool members = fields || array || option || kind == SKD_TYPE_KIND_TUPLE;
	const SKDBool handle = skd_type_is_handle(type);
	const SKDBool has_underlying = kind == SKD_TYPE_KIND_ENUM || kind == SKD_TYPE_KIND_DOMAIN;
	const SKDBool lone = kind == SKD_TYPE_KIND_SCALAR || has_underlying || handle;
	const SKDLength n_parts = kind == SKD_TYPE_KIND_TABLE ? 2 : 1;
	const SKDType* const member = repeats && count == n_parts
		? skd_type_member(type, 0)
		: SKD_NULLPTR;
	const SKDUint64 length = member ? skd_type_length(type) : 0;
	const SKDUint32 scalar = kind == SKD_TYPE_KIND_SCALAR
		? type->as.scalar.bits | 1u << (SKD_TYPE_CONTENT_SCALARS + type->as.scalar.kind)
		: 0;
	SKDUint32 depth = 1;
	SKDUint32 flags = 0;
	SKDUint32 parts_any = 0;
	SKDUint32 parts_every = most;
	SKDUint32 args_any = 0;
	SKDUint32 natural = kind == SKD_TYPE_KIND_SCALAR && type->as.scalar.kind != SKD_SCALAR_KIND_BOOL
		? type->as.scalar.bits / 8
		: 1;
	SKDUint32 contents = scalar | 1u << (SKD_TYPE_CONTENT_KINDS + kind);
	SKDUint32 leaves = member
		? skd_type_saturate(member->leaves, length, true)
		: (lone || kind == SKD_TYPE_KIND_PARAM ? 1 : 0);
	SKDUint32 nodes = fields || (option && count == 2)
		? 1
		: (member || lone || option ? leaves : most);
	if (array) {
		nodes = length == 0 ? most : skd_type_saturate(member->nodes + 1ull, length, true);
	}
	SKDUint32 contexts = 0;
	SKDBool data = false;
	SKDUint8 heap = kind == SKD_TYPE_KIND_SAMPLER
		? 2
		: kind == SKD_TYPE_KIND_IMAGE && type->as.image.kind != SKD_IMAGE_SAMPLED;
	for skd_slice_each(const SKDArg, arg, type->args) {
		depth = SKD_MAX(depth, arg->type->depth + 1u);
		args_any |= arg->type->flags;
	}
	for (SKDLength i = 0; i < count; i++) {
		const SKDType* const part = skd_slice_load(type->parts, i);
		depth = SKD_MAX(depth, part->depth + 1u);
		parts_any |= part->flags;
		parts_every &= part->flags;
		if (fields || option || part == member || (has_underlying && i == 0)) {
			contents |= part->contents;
			natural = SKD_MAX(natural, part->natural);
		}
		if (option && i == 0) {
			heap = part->heap;
		}
		if (fields) {
			const SKDBool inner = part->kind == SKD_TYPE_KIND_STRUCT;
			SKDUint32 context = 0;
			const SKDBool input = skd_type_input(type, i, &context);
			contexts |= (inner ? part->as.structure.contexts : 0) | (input ? 1u << context : 0);
			data = data || (!input && (!inner || skd_type_data(part)));
			type->as.structure.lanes[i] = leaves;
			heap = i == 0 || part->heap == heap ? part->heap : 0;
		}
		if (fields || option) {
			leaves = skd_type_saturate(leaves, part->leaves, false);
			nodes = skd_type_saturate(nodes, part->nodes, false);
		}
	}
	if (kind == SKD_TYPE_KIND_VECTOR && member && member->as.scalar.kind != SKD_SCALAR_KIND_BOOL) {
		natural *= length == 3 ? 4 : (SKDUint32)length;
	}
	const SKDUint32 last = fields && count != 0 ? skd_slice_load(type->parts, count - 1)->flags : 0;
#define SKD(name, kind, storage, computed, combine, over, source, ...) \
	SKD_TYPE_DERIVE_##storage(name, combine, over, source)
#include "tab/analysis_type.inl"
	type->depth = (SKDUint16)SKD_MIN(depth, 0xffffu);
	type->flags = (SKDUint8)flags;
	type->contents = contents;
	type->heap = array && member ? member->heap : heap;
	type->leaves = leaves;
	type->nodes = nodes;
	type->natural = natural;
	if (array && member) {
		type->as.innermost = skd_type_unarray(member);
	} else if (kind == SKD_TYPE_KIND_SIGNATURE && count != 0) {
		skd_type_derive_signature(type);
	} else if (has_underlying) {
		skd_type_derive_keys(type);
	}
	if (fields) {
		type->as.structure.contexts = contexts;
		type->as.structure.flags = (SKDUint8)((type->as.structure.flags & ~SKD_STRUCT_DATA)
		                                      | (data ? SKD_STRUCT_DATA : 0));
	}
	if (fields && !(flags & SKD_TYPE_GENERIC)) {
		skd_layout_struct(type);
	} else {
		skd_layout_type(type, member, length);
	}
}

static SKDBool skd_type_own(SKDContext* ctx, const SKDAllocator* allocator, SKDType* type) {
	SKDLength count = 0;
	switch (type->kind) {
	case SKD_TYPE_KIND_STRUCT: {
		SKDString** const names = &type->as.structure.names;
		SKDUint8** const inputs = &type->as.structure.inputs;
		const SKDLength length = skd_type_length(type);
		type->as.structure.offsets = SKD_ALLOC_ARRAY(ctx, allocator, SKDUint64, length, true);
		type->as.structure.lanes = SKD_ALLOC_ARRAY(ctx, allocator, SKDLength, length, true);
		if (!type->as.structure.offsets || !type->as.structure.lanes
		 || !skd_slice_new_(ctx, names, &count, allocator, *names, sizeof **names, length)
		 || (*inputs && !skd_slice_new_(ctx, inputs, &count, allocator, *inputs, 1, length)))
		{
			return false;
		}
		for (SKDLength i = 0; i < length; i++) {
			if (!skd_slice_clone(ctx, &(*names)[i], allocator, (*names)[i])) {
				return false;
			}
		}
		return skd_slice_clone(ctx, &type->as.structure.name, allocator, type->as.structure.name);
	}
	case SKD_TYPE_KIND_SIGNATURE: {
		const SKDLength count = type->as.signature.arity + skd_slice_length(skd_type_results(type));
		type->as.signature.frame = SKD_ALLOC_ARRAY(ctx, allocator, SKDUint32, count, true);
		return type->as.signature.frame != SKD_NULLPTR;
	}
	case SKD_TYPE_KIND_ENUM: {
		SKDEnums* const enums = &type->as.enumeration.enums;
		if (!skd_slice_clone(ctx, enums, allocator, *enums)) {
			return false;
		}
		for skd_slice_each(SKDEnumerator, elem, *enums) {
			if (!skd_slice_clone(ctx, &elem->name, allocator, elem->name)) {
				return false;
			}
		}
		return skd_slice_clone(ctx, &type->as.enumeration.name, allocator, type->as.enumeration.name)
		    && skd_type_index(ctx, allocator, type);
	}
	case SKD_TYPE_KIND_DOMAIN:
		return skd_slice_clone(ctx, &type->as.domain.ranges, allocator, type->as.domain.ranges)
		    && skd_slice_clone(ctx, &type->as.domain.name, allocator, type->as.domain.name)
		    && skd_type_index(ctx, allocator, type);
	case SKD_TYPE_KIND_PARAM:
		return skd_slice_clone(ctx, &type->as.param.values, allocator, type->as.param.values)
		    && skd_slice_clone(ctx, &type->as.param.name, allocator, type->as.param.name);
	case SKD_TYPE_KIND_FUNCTION:
		return skd_slice_clone(ctx, &type->as.function, allocator, type->as.function);
	default: return true;
	}
}

SKDBool skd_type_store(SKDContext* ctx, const SKDAllocator* allocator, const SKDType* value,
                       const SKDType** type)
{
	SKDType* const copy = SKD_ALLOC(ctx, allocator, SKDType, true);
	if (!copy) {
		return false;
	}
	*copy = *value;
	if (!skd_slice_clone(ctx, &copy->parts, allocator, value->parts)
	 || !skd_slice_clone(ctx, &copy->args, allocator, value->args)
	 || !skd_type_own(ctx, allocator, copy))
	{
		return false;
	}
	for skd_slice_each(SKDArg, elem, copy->args) {
		if (!skd_slice_clone(ctx, &elem->value, allocator, elem->value)) {
			return false;
		}
	}
	skd_type_derive(copy);
	*type = copy;
	return true;
}

static SKDBool skd_type_attributes_equal(const SKDType* lhs, const SKDType* rhs);

SKDBool skd_arg_equal(SKDArg a, SKDArg b) {
	const SKDLength n_values = skd_slice_length(b.value);
	const SKDLength bytes = sizeof(SKDUint64) * n_values;
	if (a.type != b.type || skd_slice_length(a.value) != n_values) {
		return false;
	}
	return skd_memory_compare(skd_slice_data(a.value), skd_slice_data(b.value), bytes) == 0;
}

static SKDUint64 skd_type_value_table_hash(const SKDType* key) {
	return skd_type_hash(SKD_HASH_SEED, key);
}

static SKDBool skd_type_value_table_compare(const void* keys, SKDUint32 id, const void* key) {
	const SKDType* const have = ((const SKDType* const*)keys)[id];
	const SKDType* const want = *(const SKDType* const*)key;
	const SKDLength n_parts = skd_slice_length(want->parts);
	const SKDLength bytes = sizeof(const SKDType*) * n_parts;
	if (have->kind != want->kind || skd_slice_length(have->parts) != n_parts
	 || skd_slice_length(have->args) != skd_slice_length(want->args)
	 || skd_memory_compare(skd_slice_data(have->parts), skd_slice_data(want->parts), bytes) != 0)
	{
		return false;
	}
	for skd_slice_enumerate(i, want->args) {
		if (!skd_arg_equal(skd_slice_load(have->args, i), skd_slice_load(want->args, i))) {
			return false;
		}
	}
	return skd_type_attributes_equal(have, want);
}

void skd_type_table_init(SKDTypeTable* table, const SKDAllocator* allocator, SKDHashSeed seed) {
	skd_memory_fill(table, 0, sizeof *table);
	table->allocator = allocator;
	skd_table_init(&table->types.table, allocator, seed);
}

static SKDBool skd_type_find(const SKDTypeTable* table, const SKDType* value, const SKDType** type)
{
	const SKDLength row = value->kind == SKD_TYPE_KIND_SCALAR
		? skd_type_scalar_row(value->as.scalar)
		: SKD_COUNTOF(SKD_TYPE_SCALARS);
	SKDUint32 found = 0;
	if (row < SKD_COUNTOF(SKD_TYPE_SCALARS)) {
		*type = SKD_TYPE_SCALARS[row].type;
		return true;
	} else if (!skd_set_find(skd_type_value, &table->types, value, &found)) {
		return false;
	}
	*type = table->types.keys[found];
	return true;
}

static SKDBool skd_type_register(SKDTypeTable* table, SKDContext* ctx, const SKDType* type) {
	const SKDAllocator* const allocator = table->allocator;
	return (table->types.keys || skd_vec_new(ctx, table->types.keys, allocator, 64))
	    && skd_set_insert(ctx, skd_type_value, &table->types, type);
}

SKDBool skd_type_intern(SKDTypeTable* table, SKDContext* ctx, SKDType value, const SKDType** type) {
	return skd_type_find(table, &value, type)
	    || (skd_type_store(ctx, table->allocator, &value, type)
	     && skd_type_register(table, ctx, *type));
}

SKDBool skd_type_adopt(SKDTypeTable* table, SKDContext* ctx, const SKDType** type) {
	const SKDType* const value = *type;
	return skd_type_find(table, value, type) || skd_type_register(table, ctx, value);
}

SKDBool skd_type_intern_vector(SKDTypeTable* table, SKDContext* ctx, SKDScalarType scalar,
                               SKDUint32 lanes, const SKDType** type)
{
	SKDSequentialType vector;
	skd_type_sequential(&vector, SKD_TYPE_KIND_VECTOR, SKD_NULLPTR, lanes);
	return skd_type_intern(table, ctx, skd_type_scalar(scalar.kind, scalar.bits), &vector.elem)
	    && skd_type_intern(table, ctx, vector.type, type);
}

SKDBool skd_type_intern_reference(SKDTypeTable* table, SKDContext* ctx, const SKDType* target,
                                  SKDSpace space, const SKDType** type)
{
	const SKDType* parts[2] = { target, SKD_NULLPTR };
	const SKDType value = skd_type_compose(SKD_TYPE_KIND_REFERENCE, parts, 2);
	return skd_type_intern(table, ctx, skd_type_space(space), &parts[1])
	    && skd_type_intern(table, ctx, value, type);
}

SKDType skd_type_option(const SKDType** parts) {
	return skd_type_compose(SKD_TYPE_KIND_OPTION, parts, skd_type_is_handle(parts[0]) ? 1 : 2);
}

SKDBool skd_type_intern_option(SKDTypeTable* table, SKDContext* ctx, const SKDType* payload,
                               const SKDType** type)
{
	const SKDType* parts[2] = { payload, &SKD_TYPE_B32 };
	return skd_type_intern(table, ctx, skd_type_option(parts), type);
}

SKDBool skd_type_intern_matrix(SKDTypeTable* table, SKDContext* ctx, SKDScalarType scalar,
                               SKDUint32 cols, SKDUint32 rows, const SKDType** type)
{
	SKDSequentialType matrix;
	skd_type_sequential(&matrix, SKD_TYPE_KIND_MATRIX, SKD_NULLPTR, cols);
	return skd_type_intern_vector(table, ctx, scalar, rows, &matrix.elem)
	    && skd_type_intern(table, ctx, matrix.type, type);
}

void skd_type_cloner_init(SKDTypeCloner* cloner, SKDContext* ctx, SKDTypeTable* table) {
	skd_memory_fill(cloner, 0, sizeof *cloner);
	cloner->ctx = ctx;
	cloner->table = table;
	skd_acquire_scratch_map(cloner->ctx, &cloner->clones, 64);
	skd_acquire_scratch_map(cloner->ctx, &cloner->nominals, 16);
}

void skd_type_cloner_fini(SKDTypeCloner* cloner) {
	skd_release_scratch_map(cloner->ctx, &cloner->clones);
	skd_release_scratch_map(cloner->ctx, &cloner->nominals);
}

void skd_type_clone(SKDTypeCloner* cloner, SKDString prefix, const SKDType* source,
                    const SKDType** type)
{
	SKDContext* const ctx = cloner->ctx;
	const SKDLength count = skd_slice_length(source->parts);
	SKDUint32 found = 0;
	if (skd_map_find(skd_pointer, &cloner->clones, source, &found)) {
		*type = cloner->clones.values[found];
		return;
	}
	SKDType value = *source;
	SKDArena* const scratch = skd_acquire_scratch(ctx);
	const SKDAllocator* const allocator = &scratch->allocator;
	const SKDLength arity = skd_slice_length(source->args);
	const SKDType** const parts = SKD_ALLOC_ARRAY(ctx, allocator, const SKDType*, count, false);
	SKDArg* const args = SKD_ALLOC_ARRAY(ctx, allocator, SKDArg, arity, false);
	for (SKDLength i = 0; i < count; i++) {
		skd_type_clone(cloner, prefix, skd_slice_load(source->parts, i), &parts[i]);
	}
	for (SKDLength i = 0; i < arity; i++) {
		args[i] = skd_slice_load(source->args, i);
		skd_type_clone(cloner, prefix, args[i].type, &args[i].type);
	}
	value.parts = skd_agg(SKDTypes){ parts, count };
	value.args = skd_agg(SKDArgs){ args, arity };
	const SKDBool nominal = SKD_TYPE_KINDS[source->kind].nominal;
	SKDString* const name = source->kind == SKD_TYPE_KIND_FUNCTION
		? &value.as.function
		: &value.as.structure.name;
	if (nominal || source->kind == SKD_TYPE_KIND_FUNCTION) {
		skd_string_qualify(ctx, allocator, prefix, *name, name);
	}
	skd_type_intern(cloner->table, ctx, value, type);
	if (skd_type_is_nominal(source)) {
		if (!skd_map_find(skd_string, &cloner->nominals, *name, &found)) {
			skd_map_insert(ctx, skd_string, &cloner->nominals, (*type)->as.structure.name, *type);
		} else if (cloner->nominals.values[found] != *type) {
			cloner->different = cloner->nominals.values[found];
		}
	}
	skd_release_scratch(ctx, scratch);
	skd_map_insert(ctx, skd_pointer, &cloner->clones, source, *type);
}

typedef struct SKDTypeWalk SKDTypeWalk;
struct SKDTypeWalk {
	SKDContext*            ctx;
	SKDTypeTable*          table;
	SKDArg*                bindings;
	SKDTable               seen;  // backed by a scratch arena of the context
	SKDVec(const SKDType*) types; // backed by a scratch arena of the context
};

typedef struct SKDTypePair SKDTypePair;
struct SKDTypePair {
	const SKDTypeWalk* walk;
	const SKDType*     pattern;
	const SKDType*     type;
};

static void skd_type_walk_init(SKDTypeWalk* walk, SKDContext* ctx, SKDTypeTable* table,
                               SKDArg* bindings)
{
	walk->ctx = ctx;
	walk->table = table;
	walk->bindings = bindings;
	walk->seen = skd_acquire_scratch_table(ctx);
	walk->types = skd_acquire_scratch_vec(walk->ctx, const SKDType*, 8);
}

static void skd_type_walk_fini(SKDTypeWalk* walk) {
	skd_release_scratch_vec(walk->ctx, walk->types);
	skd_release_scratch_table(walk->ctx, &walk->seen);
}

static SKDBool skd_type_pair_same(const void* udata, SKDUint32 id, const void* key) {
	(void)key;
	const SKDTypePair* const pair = (const SKDTypePair*)udata;
	return pair->walk->types[id] == pair->pattern && pair->walk->types[id + 1] == pair->type;
}

static SKDBool skd_type_deduce_in(SKDTypeWalk* walk, const SKDType* pattern, const SKDType* type);

static SKDBool skd_arg_deduce_in(SKDTypeWalk* walk, SKDArg pattern, SKDArg arg) {
	const SKDType* const param = pattern.type;
	if (skd_arg_has_value(pattern) || !skd_type_is_generic(param)) {
		return skd_arg_equal(pattern, arg);
	} else if (skd_type_is_const_param(param)) {
		SKDArg* const bound = &walk->bindings[param->as.param.index];
		if (!bound->type) {
			*bound = arg;
		}
		return skd_arg_equal(*bound, arg);
	}
	return !skd_arg_has_value(arg) && skd_type_deduce_in(walk, param, arg.type);
}

static SKDBool skd_type_deduce_in(SKDTypeWalk* walk, const SKDType* pattern, const SKDType* type) {
	const SKDTypePair pair = { walk, pattern, type };
	const SKDUint64 key = skd_hash_pointer(skd_hash_key(pattern), type);
	SKDUint32 found = 0;
	if (!skd_type_is_generic(pattern)) {
		return pattern == type;
	} else if (pattern->kind == SKD_TYPE_KIND_PARAM) {
		SKDArg* const bound = &walk->bindings[pattern->as.param.index];
		if (!bound->type) {
			*bound = skd_arg_of(type);
		}
		return bound->type == type && !skd_arg_has_value(*bound);
	}
	const SKDBool option = pattern->kind == SKD_TYPE_KIND_OPTION;
	const SKDLength n_parts = option ? 1 : skd_slice_length(pattern->parts);
	if (pattern->kind != type->kind
	 || (!option && n_parts != skd_slice_length(type->parts))
	 || skd_slice_length(pattern->args) != skd_slice_length(type->args)
	 || !skd_type_attributes_equal(pattern, type))
	{
		return false;
	} else if (skd_table_find(&walk->seen, key, skd_type_pair_same, &pair, SKD_NULLPTR, &found)) {
		return true;
	}
	SKDContext* const ctx = walk->ctx;
	skd_table_insert(ctx, &walk->seen, key, (SKDUint32)skd_vec_length(walk->types));
	skd_vec_push(ctx, walk->types, pattern);
	skd_vec_push(ctx, walk->types, type);
	for (SKDLength i = 0; i < n_parts; i++) {
		const SKDType* const part = skd_slice_load(pattern->parts, i);
		if (!skd_type_deduce_in(walk, part, skd_slice_load(type->parts, i))) {
			return false;
		}
	}
	const SKDTypeKind kind = pattern->kind;
	const SKDBool counts = kind == SKD_TYPE_KIND_ARRAY || kind == SKD_TYPE_KIND_IMAGE;
	for skd_slice_enumerate(i, pattern->args) {
		const SKDArg want = skd_slice_load(pattern->args, i);
		const SKDArg have = skd_slice_load(type->args, i);
		const SKDBool open = skd_arg_has_value(have) && skd_arg_count(have) == 0;
		if ((counts && open && !skd_arg_has_value(want)) || !skd_arg_deduce_in(walk, want, have)) {
			return false;
		}
	}
	return true;
}

SKDBool skd_type_deduce(SKDContext* ctx, const SKDType* pattern, const SKDType* type,
                        SKDArg* bindings)
{
	SKDTypeWalk walk;
	walk.bindings = bindings;
	if (!skd_type_is_generic(pattern) || pattern->kind == SKD_TYPE_KIND_PARAM) {
		return skd_type_deduce_in(&walk, pattern, type);
	}
	skd_type_walk_init(&walk, ctx, SKD_NULLPTR, bindings);
	const SKDBool bound = skd_type_deduce_in(&walk, pattern, type);
	skd_type_walk_fini(&walk);
	return bound;
}

SKDBool skd_type_intern_signature(SKDTypeTable* table, SKDContext* ctx, const SKDType* signature,
                                  const SKDType** type)
{
	const SKDTypes params = skd_type_params(signature);
	const SKDLength n_params = skd_slice_length(params);
	SKDArena* const scratch = skd_acquire_scratch(ctx);
	const SKDType** const parts =
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, const SKDType*, 1 + n_params, false);
	SKDType value = *signature;
	SKDLength n_parts = 1;
	parts[0] = skd_type_result(signature);
	value.as.signature.consts = 0;
	for skd_slice_enumerate(i, params) {
		if (!skd_type_is_static(signature, i)) {
			parts[n_parts++] = skd_slice_load(params, i);
		}
	}
	value.as.signature.arity = n_parts - 1;
	value.parts = skd_agg(SKDTypes){ parts, n_parts };
	value.args = skd_agg(SKDArgs){ SKD_NULLPTR, 0 };
	const SKDBool ok = skd_type_intern(table, ctx, value, type);
	skd_release_scratch(ctx, scratch);
	return ok;
}

static const SKDType* skd_type_substitute_in(SKDTypeWalk* walk, const SKDType* type);

static SKDArg skd_arg_substitute_in(SKDTypeWalk* walk, SKDArg arg) {
	if (skd_arg_has_value(arg) || !skd_type_is_generic(arg.type)) {
		return arg;
	} else if (skd_type_is_const_param(arg.type)) {
		return walk->bindings[arg.type->as.param.index];
	}
	arg.type = skd_type_substitute_in(walk, arg.type);
	return arg;
}

static const SKDType* skd_type_substitute_in(SKDTypeWalk* walk, const SKDType* type) {
	SKDUint32 id = 0;
	if (type->kind == SKD_TYPE_KIND_PARAM) {
		return walk->bindings[type->as.param.index].type;
	} else if (!skd_type_is_generic(type)) {
		return type;
	} else if (skd_table_find_key(&walk->seen, skd_hash_key(type), &id)) {
		return walk->types[id];
	}
	SKDContext* const ctx = walk->ctx;
	const SKDLength count = skd_slice_length(type->parts);
	const SKDLength arity = skd_slice_length(type->args);
	SKDArena* const scratch = skd_acquire_scratch(ctx);
	const SKDType** const parts =
		SKD_ALLOC_ARRAY(ctx, &scratch->allocator, const SKDType*, count, false);
	SKDArg* const args = SKD_ALLOC_ARRAY(ctx, &scratch->allocator, SKDArg, arity, false);
	SKDType value = *type;
	const SKDType* result = type;
	for (SKDLength i = 0; i < count; i++) {
		parts[i] = skd_type_substitute_in(walk, skd_slice_load(type->parts, i));
	}
	for (SKDLength i = 0; i < arity; i++) {
		args[i] = skd_arg_substitute_in(walk, skd_slice_load(type->args, i));
	}
	value.parts = skd_agg(SKDTypes){ parts, count };
	value.args = skd_agg(SKDArgs){ args, arity };
	if (type->kind == SKD_TYPE_KIND_OPTION) {
		value = skd_type_option(parts);
	}
	skd_type_intern(walk->table, ctx, value, &result);
	skd_release_scratch(ctx, scratch);
	id = (SKDUint32)skd_vec_length(walk->types);
	skd_table_insert(ctx, &walk->seen, skd_hash_key(type), id);
	skd_vec_push(ctx, walk->types, result);
	return result;
}

void skd_type_substitute(SKDTypeTable* table, SKDContext* ctx, const SKDType* type,
                         const SKDArg* bindings, const SKDType** result)
{
	SKDTypeWalk walk;
	walk.bindings = (SKDArg*)bindings;
	if (type->kind == SKD_TYPE_KIND_PARAM || !skd_type_is_generic(type)) {
		*result = skd_type_substitute_in(&walk, type);
		return;
	}
	skd_type_walk_init(&walk, ctx, table, (SKDArg*)bindings);
	*result = skd_type_substitute_in(&walk, type);
	skd_type_walk_fini(&walk);
}

static SKDBool skd_type_fields_equal(const SKDType* lhs, const SKDType* rhs) {
	for skd_slice_enumerate(i, lhs->parts) {
		if (!skd_string_equal(lhs->as.structure.names[i], rhs->as.structure.names[i])) {
			return false;
		}
	}
	return true;
}

static SKDBool skd_type_inputs_equal(const SKDType* lhs, const SKDType* rhs) {
	const SKDUint8* const a = lhs->as.structure.inputs;
	const SKDUint8* const b = rhs->as.structure.inputs;
	if (!a || !b) {
		return a == b;
	}
	return skd_memory_compare(a, b, skd_type_length(lhs)) == 0;
}

static SKDBool skd_type_enums_equal(SKDEnums a, SKDEnums b) {
	if (skd_slice_length(a) != skd_slice_length(b)) {
		return false;
	}
	for skd_slice_enumerate(i, b) {
		const SKDEnumerator x = skd_slice_load(a, i);
		const SKDEnumerator y = skd_slice_load(b, i);
		if (!skd_string_equal(x.name, y.name) || x.value != y.value) {
			return false;
		}
	}
	return true;
}

static SKDBool skd_type_ranges_equal(SKDRanges a, SKDRanges b) {
	const SKDLength n_ranges = skd_slice_length(b);
	if (skd_slice_length(a) != n_ranges) {
		return false;
	}
	return skd_memory_compare(skd_slice_data(a), skd_slice_data(b), sizeof(SKDRange) * n_ranges) == 0;
}

static SKDBool skd_type_attributes_equal(const SKDType* lhs, const SKDType* rhs) {
	const SKDImageType* const a = &lhs->as.image;
	const SKDImageType* const b = &rhs->as.image;
	switch (lhs->kind) {
	case SKD_TYPE_KIND_SCALAR:    return skd_type_scalar_equal(lhs->as.scalar, rhs->as.scalar);
	case SKD_TYPE_KIND_SIGNATURE:
		return lhs->as.signature.arity == rhs->as.signature.arity
		    && lhs->as.signature.implicits == rhs->as.signature.implicits
		    && lhs->as.signature.contexts == rhs->as.signature.contexts
		    && lhs->as.signature.consts == rhs->as.signature.consts
		    && lhs->as.signature.constant == rhs->as.signature.constant;
	case SKD_TYPE_KIND_FUNCTION:  return skd_string_equal(lhs->as.function, rhs->as.function);
	case SKD_TYPE_KIND_STRUCT:
		return skd_string_equal(lhs->as.structure.name, rhs->as.structure.name)
		    && ((lhs->as.structure.flags ^ rhs->as.structure.flags) & ~SKD_STRUCT_DATA) == 0
		    && lhs->as.structure.layout == rhs->as.structure.layout
		    && lhs->as.structure.operand == rhs->as.structure.operand
		    && skd_type_fields_equal(lhs, rhs) && skd_type_inputs_equal(lhs, rhs);
	case SKD_TYPE_KIND_ENUM:
		return skd_string_equal(lhs->as.enumeration.name, rhs->as.enumeration.name)
		    && skd_type_enums_equal(lhs->as.enumeration.enums, rhs->as.enumeration.enums);
	case SKD_TYPE_KIND_DOMAIN:
		return skd_string_equal(lhs->as.domain.name, rhs->as.domain.name)
		    && skd_type_ranges_equal(lhs->as.domain.ranges, rhs->as.domain.ranges);
	case SKD_TYPE_KIND_SPACE:     return lhs->as.space == rhs->as.space;
	case SKD_TYPE_KIND_IMAGE:
		return a->dimensions == b->dimensions && a->kind == b->kind && a->layered == b->layered
		    && a->multisampled == b->multisampled;
	case SKD_TYPE_KIND_PARAM:
		return lhs->as.param.index == rhs->as.param.index
		    && lhs->as.param.bound == rhs->as.param.bound
		    && skd_type_ranges_equal(lhs->as.param.values, rhs->as.param.values)
		    && skd_string_equal(lhs->as.param.name, rhs->as.param.name);
	case SKD_TYPE_KIND_POISON: case SKD_TYPE_KIND_INFER: return false;
	default:                      return true;
	}
}

SKDUint64 skd_type_hash(SKDUint64 hash, const SKDType* type) {
	const SKDImageType* const image = &type->as.image;
	hash = skd_hash_u8(hash, type->kind);
	if (type->kind == SKD_TYPE_KIND_SCALAR) {
		hash = skd_hash_u8(skd_hash_u8(hash, type->as.scalar.kind), type->as.scalar.bits);
	} else if (type->kind == SKD_TYPE_KIND_SIGNATURE) {
		hash = skd_hash_u64(skd_hash_u64(hash, type->as.signature.arity), type->as.signature.consts);
		hash = skd_hash_u64(hash, type->as.signature.contexts);
		hash = skd_hash_u8(hash, type->as.signature.implicits);
		hash = skd_hash_u8(hash, type->as.signature.constant);
	} else if (type->kind == SKD_TYPE_KIND_FUNCTION) {
		hash = skd_hash_string(hash, type->as.function);
	} else if (type->kind == SKD_TYPE_KIND_STRUCT || type->kind == SKD_TYPE_KIND_ENUM
	        || type->kind == SKD_TYPE_KIND_DOMAIN)
	{
		hash = skd_hash_string(hash, type->as.structure.name);
	} else if (type->kind == SKD_TYPE_KIND_SPACE) {
		hash = skd_hash_u8(hash, type->as.space);
	} else if (type->kind == SKD_TYPE_KIND_IMAGE) {
		hash = skd_hash_u8(skd_hash_u8(hash, image->dimensions), image->kind);
		hash = skd_hash_u8(skd_hash_u8(hash, image->layered), image->multisampled);
	} else if (type->kind == SKD_TYPE_KIND_PARAM) {
		hash = skd_hash_u32(skd_hash_u8(hash, type->as.param.bound), type->as.param.index);
		const SKDRanges values = type->as.param.values;
		const SKDLength bytes = sizeof(SKDRange) * skd_slice_length(values);
		hash = skd_hash_bytes(hash, skd_slice_data(values), bytes);
		hash = skd_hash_string(hash, type->as.param.name);
	}
	hash = skd_hash_u64(hash, skd_slice_length(type->parts));
	for skd_slice_each(const SKDType* const, elem, type->parts) {
		hash = skd_hash_pointer(hash, *elem);
	}
	hash = skd_hash_u64(hash, skd_slice_length(type->args));
	for skd_slice_each(const SKDArg, elem, type->args) {
		const SKDLength bytes = sizeof(SKDUint64) * skd_slice_length(elem->value);
		hash = skd_hash_bytes(skd_hash_pointer(hash, elem->type), skd_slice_data(elem->value), bytes);
	}
	return hash;
}

SKDLength skd_type_scalar_row(SKDScalarType scalar) {
	switch (SKD_TYPE_ROW_KEY(scalar.kind, scalar.bits)) {
#define SKD(name, text, kind, bits, ...) \
	case SKD_TYPE_ROW_KEY(SKD_SCALAR_KIND_##kind, bits): return SKD_TYPE_ROW_##name;
#include "tab/scalar.inl"
	default: return SKD_COUNTOF(SKD_TYPE_SCALARS);
	}
}

const SKDType* skd_type_scalar_builtin(SKDScalarType scalar) {
	const SKDLength row = skd_type_scalar_row(scalar);
	return row < SKD_COUNTOF(SKD_TYPE_SCALARS) ? SKD_TYPE_SCALARS[row].type : SKD_NULLPTR;
}

SKDString skd_type_scalar_name(SKDScalarType scalar) {
	const SKDLength row = skd_type_scalar_row(scalar);
	return row < SKD_COUNTOF(SKD_TYPE_SCALARS) ? SKD_TYPE_SCALARS[row].name : SKD_STRING("?");
}

static void skd_type_print_constant(SKDStream* stream, const SKDType* type, const SKDUint64* values,
                                    SKDLength* at)
{
	const SKDType* const scalar = skd_type_underlying(type);
	if (scalar->kind != SKD_TYPE_KIND_SCALAR) {
		skd_stream_print(stream, SKD_STRING("{ "));
		for (SKDLength n = skd_type_length(type), i = 0; i < n; i++) {
			skd_stream_print(stream, i != 0 ? SKD_STRING(", ") : SKD_STRING(""));
			skd_type_print_constant(stream, skd_type_member(type, i), values, at);
		}
		skd_stream_print(stream, SKD_STRING(" }"));
		return;
	}
	const SKDScalarKind kind = scalar->as.scalar.kind;
	const SKDUint64 value = values[(*at)++];
	const SKDFloat64 real = skd_f32_from_bits((SKDUint32)value);
	const SKDFloat64 size = SKD_ABS(real);
	const SKDBool integral = size < skd_f64_pow2(SKD_F64_MANTISSA + 1)
	                      && size == (SKDFloat64)(SKDUint64)size;
	if (kind == SKD_SCALAR_KIND_BOOL) {
		skd_stream_print(stream, value != 0 ? SKD_STRING("true") : SKD_STRING("false"));
	} else if (kind == SKD_SCALAR_KIND_SINT) {
		skd_fmt(stream, "{}", (SKDSint64)value);
	} else if (kind == SKD_SCALAR_KIND_FLOAT && integral) {
		skd_fmt(stream, "{}.0", (SKDSint64)real);
	} else if (kind == SKD_SCALAR_KIND_FLOAT) {
		skd_fmt(stream, "{:a}", real);
	} else {
		skd_fmt(stream, "{}", value);
	}
}

static void skd_type_print_values(SKDStream* stream, SKDRanges values) {
	for skd_slice_enumerate(i, values) {
		const SKDRange range = skd_slice_load(values, i);
		skd_stream_print(stream, i != 0 ? SKD_STRING(", ") : SKD_STRING(" in "));
		if (range.low == range.high) {
			skd_fmt(stream, "{}", range.low);
		} else if (range.high == 0xffffffffu) {
			skd_fmt(stream, "{}..", range.low);
		} else {
			skd_fmt(stream, "{}..={}", range.low, range.high);
		}
	}
}

static void skd_type_print_value(SKDStream* stream, SKDArg arg, SKDTypes* open) {
	if (skd_arg_has_value(arg)) {
		SKDLength at = 0;
		skd_type_print_constant(stream, arg.type, skd_slice_data(arg.value), &at);
	} else {
		skd_type_print_open(stream, arg.type, open);
	}
}

void skd_type_print_arg(SKDStream* stream, SKDArg arg) {
	SKDTypes open = skd_agg(SKDTypes){ SKD_NULLPTR, 0 };
	skd_type_print_value(stream, arg, &open);
}

static SKDBool skd_type_arg_valued(SKDArg arg) {
	return skd_arg_has_value(arg) || skd_type_is_const_param(arg.type);
}

static SKDLength skd_type_count_type_args(SKDArgs args) {
	for skd_slice_enumerate(i, args) {
		if (skd_type_arg_valued(skd_slice_load(args, i))) {
			return i;
		}
	}
	return skd_slice_length(args);
}

#define skd_type_print_args(stream, lead, args, close, open) \
	skd_type_print_args_((stream), SKD_STRING(lead), (args), SKD_STRING(close), (open))

static void skd_type_print_args_(SKDStream* stream, SKDString lead, SKDArgs args, SKDString close,
                                 SKDTypes* open)
{
	for skd_slice_enumerate(i, args) {
		skd_stream_print(stream, i != 0 ? SKD_STRING(", ") : lead);
		skd_type_print_value(stream, skd_slice_load(args, i), open);
	}
	skd_stream_print(stream, skd_slice_length(args) != 0 ? close : SKD_STRING(""));
}

void skd_type_print_generics(SKDStream* stream, SKDArgs generics) {
	for skd_slice_enumerate(i, generics) {
		const SKDArg generic = skd_slice_load(generics, i);
		const SKDType* const part = generic.type;
		const SKDParamType* const param = &part->as.param;
		skd_stream_print(stream, i == 0 ? SKD_STRING("[") : SKD_STRING(", "));
		if (part->kind != SKD_TYPE_KIND_PARAM || skd_arg_has_value(generic)) {
			skd_type_print_arg(stream, generic);
		} else if (skd_type_is_const_param(part) || skd_type_is_function(part)) {
			skd_fmt(stream, "{}: {}", param->name, skd_type_param_type(part));
			skd_type_print_values(stream, param->values);
		} else {
			skd_fmt(stream, "{}: {}", param->name, skd_type_bound_name(param->bound));
		}
	}
	skd_stream_print(stream, skd_slice_length(generics) != 0 ? SKD_STRING("]") : SKD_STRING(""));
}

static void skd_type_print_count(SKDStream* stream, SKDString kind, SKDBool counted, SKDArg count,
                                 SKDTypes* open)
{
	if (counted && (!skd_arg_has_value(count) || skd_arg_count(count) != 0)) {
		skd_fmt(stream, "[{}; ", kind);
		skd_type_print_value(stream, count, open);
		skd_stream_print_char(stream, ']');
	} else if (counted) {
		skd_fmt(stream, "[{}; _]", kind);
	}
}

static SKDBool skd_type_opens(SKDTypes* open, const SKDType* type) {
	for skd_slice_enumerate(i, *open) {
		if (skd_slice_load(*open, i) == type) {
			skd_slice_store(*open, i, SKD_NULLPTR);
			return true;
		}
	}
	return false;
}

void skd_type_print(SKDStream* stream, const SKDType* type) {
	SKDTypes open = skd_agg(SKDTypes){ SKD_NULLPTR, 0 };
	skd_type_print_open(stream, type, &open);
}

void skd_type_print_open(SKDStream* stream, const SKDType* type, SKDTypes* open) {
	if (!type || type->kind == SKD_TYPE_KIND_POISON || type->kind == SKD_TYPE_KIND_INFER) {
		skd_stream_print(stream, SKD_STRING("?"));
		return;
	}
	const SKDString name = skd_type_scalar_name(skd_type_scalar_of(type));
	if (type->kind == SKD_TYPE_KIND_SCALAR) {
		skd_stream_print(stream, skd_type_scalar_name(type->as.scalar));
	} else if (type->kind == SKD_TYPE_KIND_SPACE) {
		skd_stream_print(stream, skd_type_space_name(type->as.space));
	} else if (type->kind == SKD_TYPE_KIND_PARAM) {
		skd_stream_print(stream, skd_type_opens(open, type) ? SKD_STRING("const ") : SKD_STRING(""));
		skd_stream_print(stream, type->as.param.name);
	} else if (type->kind == SKD_TYPE_KIND_FUNCTION) {
		skd_fmt(stream, "@{}", type->as.function);
		skd_type_print_args(stream, "[", skd_type_generics(type), "]", open);
	} else if (type->kind == SKD_TYPE_KIND_VECTOR && !skd_type_is_generic(type)) {
		skd_fmt(stream, "{}x{}", name, skd_type_lanes(type));
	} else if (type->kind == SKD_TYPE_KIND_MATRIX && !skd_type_is_generic(type)) {
		skd_fmt(stream, "{}x{}x{}", name, skd_type_cols(type), skd_type_rows(type));
	} else if (type->kind >= SKD_TYPE_KIND_VECTOR && type->kind <= SKD_TYPE_KIND_ARRAY) {
		const SKDString kind = SKD_TYPE_KINDS[type->kind].text;
		skd_type_print_count(stream, kind, true, *skd_slice_data(type->args), open);
		skd_type_print_open(stream, *skd_slice_data(type->parts), open);
	} else if (type->kind == SKD_TYPE_KIND_TABLE) {
		skd_stream_print(stream, SKD_STRING("[table; "));
		skd_type_print_open(stream, *skd_slice_data(type->parts), open);
		skd_stream_print_char(stream, ']');
		skd_type_print_open(stream, skd_slice_load(type->parts, 1), open);
	} else if (type->kind == SKD_TYPE_KIND_ENUM || type->kind == SKD_TYPE_KIND_DOMAIN) {
		skd_stream_print(stream, type->as.enumeration.name);
	} else if (type->kind == SKD_TYPE_KIND_STRUCT) {
		const SKDLength count = skd_slice_length(type->args);
		const SKDLength n_types = skd_type_count_type_args(type->args);
		const SKDArgs types = skd_agg(SKDArgs){ skd_slice_data(type->args), n_types };
		const SKDArgs values = skd_agg(SKDArgs){ skd_slice_addr(type->args, n_types), count - n_types };
		skd_stream_print(stream, type->as.structure.name);
		skd_type_print_args(stream, "![", types, "]", open);
		skd_type_print_args(stream, "!(", values, ")", open);
	} else if (type->kind == SKD_TYPE_KIND_SIGNATURE) {
		const SKDTypes params = skd_type_params(type);
		const SKDString keyword = type->as.signature.constant
			? SKD_STRING("const fn")
			: SKD_STRING("fn");
		const SKDArgs generics = skd_type_generics(type);
		const SKDLength n_types = skd_type_count_type_args(generics);
		SKDLength at = skd_type_static_first(type);
		const SKDBool valued = at < skd_slice_length(generics)
		                    && skd_type_arg_valued(skd_slice_load(generics, at));
		const SKDLength contexts = skd_type_contexts_first(type);
		skd_stream_print(stream, keyword);
		skd_type_print_generics(stream, skd_agg(SKDArgs){ skd_slice_data(generics), n_types });
		skd_stream_print_char(stream, '(');
		for (SKDLength i = 0; i < contexts; i++) {
			const SKDBool constant = skd_type_is_const_param_at(type, i);
			const SKDType* const param = constant && valued
				? skd_slice_addr(generics, at++)->type
				: SKD_NULLPTR;
			skd_stream_print(stream, i != 0 ? SKD_STRING(", ") : SKD_STRING(""));
			if (param && param->kind == SKD_TYPE_KIND_PARAM) {
				skd_fmt(stream, "const {}: {}", param->as.param.name, skd_type_param_type(param));
				skd_type_print_values(stream, param->as.param.values);
			} else {
				skd_stream_print(stream, constant ? SKD_STRING("const ") : SKD_STRING(""));
				skd_type_print_open(stream, skd_slice_load(params, i), open);
			}
		}
		skd_stream_print(stream, SKD_STRING(") -> "));
		skd_type_print_open(stream, skd_type_result(type), open);
		const SKDLength first = 1 + contexts;
		for (SKDLength n = 1 + skd_slice_length(params), i = first; i < n; i++) {
			skd_stream_print(stream, i == first ? SKD_STRING(" with (") : SKD_STRING(", "));
			skd_type_print_open(stream, skd_slice_load(type->parts, i), open);
			skd_stream_print(stream, i + 1 == n ? SKD_STRING(")") : SKD_STRING(""));
		}
	} else if (type->kind == SKD_TYPE_KIND_TUPLE) {
		skd_stream_print_char(stream, '(');
		for skd_slice_enumerate(i, type->parts) {
			skd_stream_print(stream, i != 0 ? SKD_STRING(", ") : SKD_STRING(""));
			skd_type_print_open(stream, skd_slice_load(type->parts, i), open);
		}
		skd_stream_print_char(stream, ')');
	} else if (type->kind == SKD_TYPE_KIND_OPTION) {
		skd_stream_print_char(stream, '?');
		skd_type_print_open(stream, *skd_slice_data(type->parts), open);
	} else if (type->kind == SKD_TYPE_KIND_REFERENCE) {
		skd_stream_print_char(stream, '&');
		skd_type_print_open(stream, skd_type_space_of(type), open);
		skd_stream_print_char(stream, ' ');
		skd_type_print_open(stream, *skd_slice_data(type->parts), open);
	} else if (type->kind == SKD_TYPE_KIND_IMAGE) {
		const SKDImageType* const image = &type->as.image;
		const SKDArg layers = skd_slice_load(type->args, 0);
		const SKDArg samples = skd_slice_load(type->args, 1);
		skd_type_print_count(stream, SKD_STRING("layer"), image->layered, layers, open);
		skd_fmt(stream, "[{}; {}]", SKD_TYPE_IMAGE_NAMES[image->kind], image->dimensions);
		skd_type_print_count(stream, SKD_STRING("array"), image->multisampled, samples, open);
		skd_type_print_open(stream, *skd_slice_data(type->parts), open);
	} else if (type->kind == SKD_TYPE_KIND_SAMPLER) {
		skd_stream_print(stream, SKD_STRING("sampler"));
	}
}

