#ifndef SKD_TYPE_H
#define SKD_TYPE_H

#include "skd_common.h"
#include "skd_table.h"

SKD_EXTERN_C_BEGIN

// Types in Shokado and everything for constructing, comparing, and printing them.

typedef struct SKDStream        SKDStream;
typedef struct SKDType          SKDType;
typedef struct SKDArg           SKDArg;
typedef struct SKDScalarType    SKDScalarType;
typedef struct SKDEnumerator    SKDEnumerator;
typedef struct SKDEnumType      SKDEnumType;
typedef struct SKDRange         SKDRange;
typedef struct SKDDomainType    SKDDomainType;
typedef struct SKDStructType    SKDStructType;
typedef struct SKDSignatureType SKDSignatureType;
typedef struct SKDImageType     SKDImageType;
typedef struct SKDParamType     SKDParamType;
typedef struct SKDTypeTable     SKDTypeTable;
typedef struct SKDTypeCloner    SKDTypeCloner;
typedef struct SKDSequentialType     SKDSequentialType;
typedef SKDSlice(const SKDType*) SKDTypes;
typedef SKDSlice(SKDEnumerator) SKDEnums;
typedef SKDSlice(SKDRange) SKDRanges;
typedef SKDSlice(SKDArg) SKDArgs;
typedef SKDSlice(const SKDUint64) SKDValues;

#define SKD_TYPE_SPANS 16
#define SKD_TYPE_SIZE_LIMIT (2ull << 30)
#define SKD_TYPE_ANY_COUNT  0xffffffffu

// Deepest nesting of types, counting every level from the type to its scalars. Walks over types run
// inside the other walks SKD_DEPTH bounds.
#define SKD_TYPE_DEPTH (SKD_DEPTH / 16)

enum SKDSpace {
#define SKD(name, ...) SKD_SPACE_##name,
#include "tab/space.inl"
	SKD_SPACE_COUNT
};
typedef enum SKDSpace SKDSpace;

enum SKDScalarKind {
#define SKD(name, ...) SKD_SCALAR_KIND_##name,
#include "tab/scalar_kind.inl"
};
typedef enum SKDScalarKind SKDScalarKind;

enum SKDScalarKinds {
	SKD_KINDS_BOOL    = 1u << SKD_SCALAR_KIND_BOOL,
	SKD_KINDS_SINT    = 1u << SKD_SCALAR_KIND_SINT,
	SKD_KINDS_UINT    = 1u << SKD_SCALAR_KIND_UINT,
	SKD_KINDS_INT     = SKD_KINDS_SINT | SKD_KINDS_UINT,
	SKD_KINDS_FLOAT   = 1u << SKD_SCALAR_KIND_FLOAT,
	SKD_KINDS_NUMBER  = SKD_KINDS_INT | SKD_KINDS_FLOAT,
	SKD_KINDS_BITWISE = SKD_KINDS_INT | SKD_KINDS_BOOL,
	SKD_KINDS_ANY     = SKD_KINDS_NUMBER | SKD_KINDS_BOOL
};
typedef enum SKDScalarKinds SKDScalarKinds;

enum SKDTypeKind {
#define SKD(name, ...) SKD_TYPE_KIND_##name,
#include "tab/type_kind.inl"
	SKD_TYPE_KIND_COUNT
};
typedef enum SKDTypeKind SKDTypeKind;

typedef struct SKDTypeKindRow SKDTypeKindRow;

struct SKDTypeKindRow {
	SKDString text;
	SKDBool   ir;
	SKDUint32 least;
	SKDUint32 most;
	SKDUint32 args;
	SKDUint64 low;
	SKDUint64 high;
	SKDUint32 first;
	SKDUint32 lanes;
	SKDBool   nominal;
};

SKD_API extern const SKDTypeKindRow SKD_TYPE_KINDS[];

enum SKDBound {
#define SKD(name, ...) SKD_BOUND_##name,
#include "tab/bound.inl"
	SKD_BOUND_COUNT
};
typedef enum SKDBound SKDBound;

struct SKDScalarType {
	SKDScalarKind kind;
	SKDUint32     bits;
};

struct SKDEnumerator {
	SKDString name;
	SKDSint64 value;
};

struct SKDEnumType {
	SKDString  name;
	SKDRanges  runs;
	SKDUint64* positions; // derived: position of the first enumerator of each run, then the count
	SKDEnums   enums;
	SKDUint32* order;     // positions sorted by value, stably, one per enumerator
};

struct SKDRange {
	SKDUint64 low;
	SKDUint64 high;
};

struct SKDDomainType {
	SKDString  name;
	SKDRanges  ranges;
	SKDUint64* positions; // position of each range, then the count, saturated
};

enum SKDStructFlag {
	SKD_STRUCT_BOUND   = 1, // Fields have bindings
	SKD_STRUCT_DATA    = 2, // Derived: a field is not a context input, nested structs by their own
	SKD_STRUCT_FEATURE = 4
};
typedef enum SKDStructFlag SKDStructFlag;

enum SKDLayoutRule {
#define SKD(name, ...) SKD_LAYOUT_##name,
#include "tab/layout.inl"
	SKD_LAYOUT_COUNT
};
typedef enum SKDLayoutRule SKDLayoutRule;

struct SKDStructType {
	SKDString  name;
	SKDString* names;
	SKDUint8*  inputs;
	SKDUint64* offsets;
	SKDLength* lanes;
	SKDUint32  contexts; // Derived: context inputs in the fields, nested structs included
	SKDUint16  operand;
	SKDUint8   flags;
	SKDUint8   layout;
};

struct SKDSignatureType {
	SKDUint8   arity;
	SKDUint8   implicits;  // trailing parameters added by lowerings
	SKDUint8   functions;
	SKDUint8   statics;
	SKDLength  contexts;
	SKDLength  constants;
	SKDLength  declared_constants;
	SKDUint32* frame;      // derived: offset of each parameter, then each result, aligned
	SKDUint64  frame_size; // derived: bytes of the frame, a multiple of 16
	SKDUint64  consts;
	SKDBool    constant;
};

enum SKDImageKind {
#define SKD(name, ...) SKD_IMAGE_##name,
#include "tab/image_kind.inl"
	SKD_IMAGE_KIND_COUNT
};
typedef enum SKDImageKind SKDImageKind;

enum SKDImageDimension {
#define SKD(name, ...) SKD_IMAGE_##name,
#include "tab/image_dimension.inl"
	SKD_IMAGE_DIMENSION_COUNT
};
typedef enum SKDImageDimension SKDImageDimension;

typedef struct SKDImageDimensionRow SKDImageDimensionRow;

struct SKDImageDimensionRow {
	SKDUint32 dimensions;
	SKDUint32 coordinates;
	SKDUint32 sizes;
	SKDBool   layer_lane;
	SKDBool   layered;
	SKDBool   multisampled;
	SKDBool   flat;
	SKDBool   sparse;
	SKDBool   fetch;
};

SKD_API extern const SKDImageDimensionRow SKD_IMAGE_DIMENSIONS[];

struct SKDImageType {
	SKDUint32    dimensions; // 1, 2, or 3, or 6 for a cube
	SKDImageKind kind;
	SKDBool      layered;
	SKDBool      multisampled;
};

struct SKDParamType {
	SKDString name;
	SKDRanges values;
	SKDUint32 index;
	SKDBound  bound;
};

struct SKDArg {
	const SKDType* type;
	SKDValues      value;
};

enum SKDTypeFlag {
	SKD_TYPE_GENERIC   = 1,
	SKD_TYPE_HANDLES   = 2,
	SKD_TYPE_TEXELS    = 4,
	SKD_TYPE_PADDED    = 8,
	SKD_TYPE_SAMPLED   = 16,
	SKD_TYPE_RUNTIME   = 32,
	SKD_TYPE_FUNCTIONS = 64
};
typedef enum SKDTypeFlag SKDTypeFlag;

#define SKD_TYPE_CONTENT_SCALARS 8
#define SKD_TYPE_CONTENT_KINDS  12

SKD_STATIC_ASSERT(SKD_TYPE_CONTENT_SCALARS + SKD_SCALAR_KIND_FLOAT < SKD_TYPE_CONTENT_KINDS,
	SKDScalarKind);
SKD_STATIC_ASSERT(SKD_TYPE_CONTENT_KINDS + SKD_TYPE_KIND_INFER < 32, SKDTypeKind);

struct SKDType {
	SKDTypeKind kind;
	SKDUint16   depth;    // Longest chain through parts and args, 1 for a leaf
	SKDUint8    flags;
	SKDUint8    heap;     // Heap of every handle: 1 resource, 2 sampler, 0 none or mixed
	SKDTypes    parts;
	SKDArgs     args;
	union {
		SKDScalarType    scalar;
		SKDEnumType      enumeration;
		SKDDomainType    domain;
		SKDStructType    structure;
		SKDSignatureType signature;
		const SKDType*   innermost;
		SKDString        function;
		SKDSpace         space;
		SKDImageType     image;
		SKDParamType     param;
	} as;
	SKDUint32   contents; // Widths, then scalar kinds and type kinds of the type and its members
	SKDUint32   leaves;   // Scalar lanes and handles in a value of the type, saturated
	SKDUint32   nodes;    // Aggregates and lanes in a constant of the type, saturated
	SKDUint32   align;
	SKDUint32   natural;  // Alignment in memory outside buffer layouts
	SKDUint64   size;
};

struct SKDSequentialType {
	SKDType        type;
	const SKDType* elem;
	SKDArg         count;
	SKDUint64      value;
};

#define SKD(name, ...) SKD_API extern const SKDType SKD_TYPE_##name;
#include "tab/scalar.inl"
SKD_API extern const SKDType SKD_TYPE_POISON;
SKD_API extern const SKDType SKD_TYPE_UNRESOLVED;

struct SKDTypeTable {
	const SKDAllocator*    allocator; // The backing allocator for this table
	SKDSet(const SKDType*) types;     // backed by allocator, keys made by the first intern
};

struct SKDTypeCloner {
	SKDContext*                            ctx;
	SKDTypeTable*                          table;
	const SKDType*                         different;
	SKDMap(const SKDType*, const SKDType*) clones;   // by source, backed by a scratch arena of the context
	SKDMap(SKDString, const SKDType*)      nominals; // each struct and enum once, by qualified name, backed by a scratch arena of the context
};

SKD_INLINE const SKDType* skd_type_param_type(const SKDType* param) {
	return *skd_slice_data(param->parts);
}

SKD_INLINE SKDBool skd_type_is_nominal(const SKDType* type) {
	return SKD_TYPE_KINDS[type->kind].nominal && skd_slice_length(type->args) == 0;
}

// Structs, enums and domains all begin with their name.
SKD_INLINE SKDString skd_type_nominal_name(const SKDType* type) {
	return type->as.structure.name;
}

SKD_INLINE SKDBool skd_type_is_function(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_FUNCTION
	    || (type->kind == SKD_TYPE_KIND_PARAM && skd_slice_length(type->parts) != 0
	     && skd_type_param_type(type)->kind == SKD_TYPE_KIND_SIGNATURE);
}

SKD_INLINE SKDBool skd_type_is_const_param_at(const SKDType* signature, SKDLength index) {
	return index < 64 && (signature->as.signature.consts >> index & 1u) != 0;
}

SKD_INLINE SKDBool skd_type_is_static(const SKDType* signature, SKDLength index) {
	return skd_type_is_function(skd_slice_load(signature->parts, 1 + index))
	    || skd_type_is_const_param_at(signature, index);
}

SKD_INLINE SKDArg skd_arg_value(const SKDType* type, const SKDUint64* value, SKDLength count) {
	return skd_agg(SKDArg){ type, skd_agg(SKDValues){ value, count } };
}

SKD_INLINE SKDArg skd_arg_of(const SKDType* type) {
	return skd_arg_value(type, SKD_NULLPTR, 0);
}

SKD_INLINE SKDBool skd_arg_has_value(SKDArg arg) {
	return skd_slice_length(arg.value) != 0;
}

SKD_INLINE SKDLength skd_type_contexts_first(const SKDType* signature) {
	const SKDSignatureType* const info = &signature->as.signature;
	return (SKDLength)info->arity - info->implicits - info->contexts;
}

SKD_INLINE SKDBool skd_type_is_feature(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_STRUCT && (type->as.structure.flags & SKD_STRUCT_FEATURE);
}

SKD_INLINE SKDBool skd_type_is_bound(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_STRUCT && (type->as.structure.flags & SKD_STRUCT_BOUND);
}

SKD_INLINE SKDBool skd_type_data(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_STRUCT && (type->as.structure.flags & SKD_STRUCT_DATA);
}

SKD_INLINE SKDBool skd_type_input(const SKDType* type, SKDLength index, SKDUint32* context) {
	const SKDUint8* const inputs = type->as.structure.inputs;
	const SKDUint32 input = inputs ? inputs[index] : 0;
	*context = input - 1;
	return input != 0;
}

SKD_INLINE SKDBool skd_type_is_const_param(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_PARAM && skd_slice_length(type->parts) != 0
	    && skd_type_param_type(type)->kind != SKD_TYPE_KIND_SIGNATURE;
}

SKD_INLINE SKDBool skd_type_is_constant(SKDArg generic) {
	return skd_type_is_const_param(generic.type) && !skd_arg_has_value(generic);
}

SKD_INLINE SKDUint64 skd_arg_count(SKDArg arg) {
	return skd_arg_has_value(arg) ? *skd_slice_data(arg.value) : 0;
}

SKD_INLINE SKDBool skd_type_counts(const SKDType* param) {
	return skd_type_is_const_param(param) && skd_type_param_type(param) == &SKD_TYPE_U32;
}

SKD_INLINE const SKDType* skd_type_signature(const SKDType* callee) {
	return callee->kind == SKD_TYPE_KIND_SIGNATURE ? callee : *skd_slice_data(callee->parts);
}

SKD_INLINE SKDBool skd_type_is_handle(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_IMAGE || type->kind == SKD_TYPE_KIND_SAMPLER;
}

SKD_INLINE const SKDType* skd_type_space_of(const SKDType* reference) {
	return skd_slice_load(reference->parts, 1);
}

SKD_INLINE SKDBool skd_type_in(const SKDType* reference, SKDSpace space) {
	const SKDType* const part = skd_type_space_of(reference);
	return part->kind == SKD_TYPE_KIND_SPACE && part->as.space == space;
}

SKD_INLINE SKDBool skd_type_is_shared(const SKDType* type) {
	return (type->kind == SKD_TYPE_KIND_REFERENCE && !skd_type_in(type, SKD_SPACE_THREAD))
	    || skd_type_is_handle(type);
}

SKD_INLINE SKDBool skd_type_is_generic(const SKDType* type) {
	return (type->flags & SKD_TYPE_GENERIC) != 0;
}

SKD_INLINE SKDBool skd_type_handles(const SKDType* type) {
	return (type->flags & SKD_TYPE_HANDLES) != 0;
}

SKD_INLINE SKDBool skd_type_has_sampled(const SKDType* type) {
	return (type->flags & SKD_TYPE_SAMPLED) != 0;
}

SKD_INLINE SKDUint8 skd_type_heap(const SKDType* type) {
	return type->heap;
}

SKD_INLINE SKDBool skd_type_texels(const SKDType* type) {
	return (type->flags & SKD_TYPE_TEXELS) != 0;
}

SKD_INLINE SKDUint32 skd_type_widths(const SKDType* type) {
	return type->contents & ((1u << SKD_TYPE_CONTENT_SCALARS) - 1);
}

SKD_INLINE SKDUint32 skd_type_scalars(const SKDType* type) {
	const SKDUint32 bits = SKD_TYPE_CONTENT_KINDS - SKD_TYPE_CONTENT_SCALARS;
	return type->contents >> SKD_TYPE_CONTENT_SCALARS & ((1u << bits) - 1);
}

SKD_INLINE SKDUint32 skd_type_kind_mask(const SKDType* type) {
	return type->contents >> SKD_TYPE_CONTENT_KINDS;
}

SKD_INLINE SKDBool skd_type_is_sampled(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_IMAGE && type->as.image.kind == SKD_IMAGE_SAMPLED;
}

SKD_INLINE SKDBool skd_type_is_mipmapped(const SKDType* image) {
	return image->as.image.kind != SKD_IMAGE_STORAGE && !image->as.image.multisampled;
}

SKD_API SKDBool skd_type_fits_handle(const SKDType* handle, const SKDType* bits);
SKD_API SKDType skd_type_void(void);
SKD_API SKDType skd_type_scalar(SKDScalarKind kind, SKDUint32 bits);
SKD_API SKDType skd_type_space(SKDSpace space);
SKD_API SKDType skd_type_compose(SKDTypeKind kind, const SKDType** parts, SKDLength count);
// Compose the option of parts[0]. parts[1] must be b32.
SKD_API SKDType skd_type_option(const SKDType** parts);
SKD_API void skd_type_sequential(SKDSequentialType* seq, SKDTypeKind kind, const SKDType* elem,
                                 SKDUint64 count);
SKD_API SKDType skd_type_param(SKDString name, SKDUint32 index, SKDBound bound);
SKD_API SKDString skd_type_bound_name(SKDBound bound);
SKD_API SKDUint32 skd_type_bound_kinds(SKDBound bound);
SKD_API SKDBool skd_type_bound_restrict(SKDBound bound, SKDUint32 kinds, SKDBound* found);
SKD_API SKDBool skd_type_bound_find(SKDString name, SKDBound* bound);
SKD_API SKDBool skd_type_bound_allows(SKDBound bound, const SKDType* type);
SKD_API SKDBool skd_type_is_space(const SKDType* type);
SKD_API SKDBool skd_type_readable(const SKDType* space);
SKD_API SKDBool skd_type_writable(const SKDType* space);
SKD_API SKDLength skd_type_scalar_row(SKDScalarType scalar);
SKD_API const SKDType* skd_type_scalar_builtin(SKDScalarType scalar);
SKD_API SKDString skd_type_scalar_name(SKDScalarType scalar);

SKD_API SKDImageDimension skd_type_dimension_row(SKDUint32 dimensions);

SKD_INLINE const SKDImageDimensionRow* skd_type_dimension(const SKDType* image) {
	return &SKD_IMAGE_DIMENSIONS[skd_type_dimension_row(image->as.image.dimensions)];
}

SKD_INLINE SKDUint32 skd_type_coordinates(const SKDType* image) {
	return skd_type_dimension(image)->coordinates;
}

SKD_API SKDString skd_type_space_name(SKDSpace space);
SKD_API SKDBool skd_type_space_find(SKDString name, SKDSpace* space);
SKD_API SKDBool skd_type_builtin_at(SKDLength index, SKDScalarType* scalar, SKDUint32* cols,
                                    SKDUint32* rows);

SKD_API void skd_type_derive(SKDType* type);
SKD_API SKDBool skd_type_store(SKDContext* ctx, const SKDAllocator* allocator, const SKDType* value,
                               const SKDType** type);
SKD_API void skd_type_table_init(SKDTypeTable* table, const SKDAllocator* allocator,
                                 SKDHashSeed seed);
SKD_API SKDBool skd_type_intern(SKDTypeTable* table, SKDContext* ctx, SKDType value,
                                const SKDType** type);
SKD_API SKDBool skd_type_adopt(SKDTypeTable* table, SKDContext* ctx, const SKDType** type);
SKD_API SKDBool skd_type_intern_vector(SKDTypeTable* table, SKDContext* ctx, SKDScalarType scalar,
                                       SKDUint32 lanes, const SKDType** type);
SKD_API SKDBool skd_type_intern_matrix(SKDTypeTable* table, SKDContext* ctx, SKDScalarType scalar,
                                       SKDUint32 cols, SKDUint32 rows, const SKDType** type);
SKD_API SKDBool skd_type_intern_reference(SKDTypeTable* table, SKDContext* ctx,
                                          const SKDType* target, SKDSpace space,
                                          const SKDType** type);
SKD_API SKDBool skd_type_intern_option(SKDTypeTable* table, SKDContext* ctx, const SKDType* payload,
                                       const SKDType** type);
SKD_API void skd_type_cloner_init(SKDTypeCloner* cloner, SKDContext* ctx, SKDTypeTable* table);
SKD_API void skd_type_cloner_fini(SKDTypeCloner* cloner);
SKD_API void skd_type_clone(SKDTypeCloner* cloner, SKDString prefix, const SKDType* source,
                            const SKDType** type);
SKD_API SKDBool skd_type_deduce(SKDContext* ctx, const SKDType* pattern, const SKDType* type,
                                SKDArg* bindings);
SKD_API SKDBool skd_arg_equal(SKDArg a, SKDArg b);
SKD_API SKDBool skd_arg_allows(const SKDType* param, SKDArg arg);
SKD_API SKDBool skd_type_intern_signature(SKDTypeTable* table, SKDContext* ctx,
                                          const SKDType* signature, const SKDType** type);
SKD_API void skd_type_substitute(SKDTypeTable* table, SKDContext* ctx, const SKDType* type,
                                 const SKDArg* bindings, const SKDType** result);

SKD_INLINE SKDScalarType skd_type_scalar_make(SKDScalarKind kind, SKDUint32 bits) {
	return skd_agg(SKDScalarType){ kind, bits };
}

SKD_INLINE SKDBool skd_type_scalar_equal(SKDScalarType lhs, SKDScalarType rhs) {
	return lhs.kind == rhs.kind && lhs.bits == rhs.bits;
}

SKD_API SKDBool skd_type_component(const SKDType* type, SKDScalarType* scalar);
SKD_API SKDScalarType skd_type_scalar_of(const SKDType* type);

SKD_INLINE SKDBool skd_type_lane(const SKDType* type, SKDScalarType* scalar) {
	return type->kind != SKD_TYPE_KIND_MATRIX && skd_type_component(type, scalar);
}

SKD_INLINE SKDUint32 skd_type_count(const SKDType* type, SKDLength index) {
	return index < skd_slice_length(type->args)
		? (SKDUint32)skd_arg_count(skd_slice_load(type->args, index))
		: 0;
}

SKD_INLINE SKDUint32 skd_type_lanes(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_VECTOR ? skd_type_count(type, 0) : 1;
}

SKD_INLINE SKDUint32 skd_type_cols(const SKDType* matrix) {
	return skd_type_count(matrix, 0);
}

SKD_INLINE SKDUint32 skd_type_rows(const SKDType* matrix) {
	return skd_type_lanes(*skd_slice_data(matrix->parts));
}

SKD_INLINE SKDScalarType skd_type_texel(const SKDType* image) {
	return skd_slice_data(image->parts)[0]->as.scalar;
}

SKD_INLINE SKDUint32 skd_type_layers(const SKDType* image) {
	return skd_type_count(image, 0);
}

SKD_INLINE SKDUint32 skd_type_samples(const SKDType* image) {
	return skd_type_count(image, 1);
}

SKD_API SKDLength skd_type_length(const SKDType* type);
SKD_API SKDBool skd_type_fits_kind(const SKDType* type);
SKD_API const SKDType* skd_type_elem(const SKDType* type);
SKD_API const SKDType* skd_type_member(const SKDType* type, SKDLength index);

SKD_INLINE const SKDType* skd_type_unarray(const SKDType* type) {
	const SKDBool array = type->kind == SKD_TYPE_KIND_ARRAY || type->kind == SKD_TYPE_KIND_TABLE;
	return array ? type->as.innermost : type;
}
SKD_API SKDLength skd_type_name_count(const SKDType* nominal);
SKD_API SKDString skd_type_name(const SKDType* nominal, SKDLength index);

SKD_INLINE const SKDType* skd_type_result(const SKDType* signature) {
	return *skd_slice_data(signature->parts);
}

SKD_INLINE SKDUint32 skd_type_place(const SKDType* type, SKDUint64* at) {
	const SKDUint64 offset = SKD_ALIGN(*at, type->align);
	*at = offset + type->size;
	return (SKDUint32)offset;
}

SKD_INLINE SKDTypes skd_type_results(const SKDType* signature) {
	const SKDType* const result = skd_type_result(signature);
	return result->kind == SKD_TYPE_KIND_TUPLE
		? result->parts
		: skd_agg(SKDTypes){ skd_slice_data(signature->parts), 1 };
}

SKD_API SKDTypes skd_type_params(const SKDType* type);
SKD_API SKDArgs skd_type_generics(const SKDType* type);

SKD_INLINE SKDLength skd_type_arguments(const SKDType* signature) {
	return signature->as.signature.arity - signature->as.signature.statics;
}

SKD_INLINE SKDBool skd_type_takes_functions(const SKDType* signature) {
	return (signature->flags & SKD_TYPE_FUNCTIONS) != 0;
}

SKD_INLINE SKDLength skd_type_function_first(const SKDType* signature) {
	return skd_slice_length(signature->args) - signature->as.signature.functions;
}

SKD_INLINE SKDLength skd_type_static_first(const SKDType* signature) {
	const SKDSignatureType* const sig = &signature->as.signature;
	const SKDUint64 params = sig->arity >= 64 ? ~0ull : (1ull << sig->arity) - 1;
	return skd_type_function_first(signature) - skd_popcount(sig->consts & params);
}
SKD_API SKDBool skd_type_product(const SKDType* lhs, const SKDType* rhs, SKDArg* cols,
                                 SKDArg* rows);
SKD_API const SKDType* skd_type_scalar_part(const SKDType* type);
SKD_API SKDUint32 skd_type_kinds(const SKDType* type);

SKD_INLINE const SKDType* skd_type_nonref(const SKDType* type) {
	return type && type->kind == SKD_TYPE_KIND_REFERENCE ? *skd_slice_data(type->parts) : type;
}

// Handles have an empty pattern of their own. An option of a handle is the handle itself.
SKD_INLINE SKDBool skd_type_is_free_option(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_OPTION && skd_slice_length(type->parts) == 1;
}

// Records are structs and options of values with no empty pattern. Their fields have fixed indices
// and offsets.
SKD_INLINE SKDBool skd_type_is_record(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_STRUCT
	    || (type->kind == SKD_TYPE_KIND_OPTION && skd_slice_length(type->parts) == 2);
}

SKD_INLINE const SKDType* skd_type_underlying(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_ENUM || type->kind == SKD_TYPE_KIND_DOMAIN
	    || skd_type_is_free_option(type)
		? *skd_slice_data(type->parts)
		: type;
}

SKD_API SKDSint32 skd_type_domain_compare(SKDScalarType scalar, SKDUint64 a, SKDUint64 b);

SKD_INLINE SKDBool skd_type_is_float(const SKDType* type) {
	SKDScalarType scalar;
	return skd_type_component(type, &scalar) && scalar.kind == SKD_SCALAR_KIND_FLOAT;
}

SKD_INLINE SKDUint64 skd_type_domain_advance(SKDUint64 position, SKDUint64 span) {
	return span == 0 || position + span < position ? ~0ull : position + span;
}

SKD_API SKDUint64 skd_type_domain_count(const SKDType* domain);
SKD_API SKDBool skd_type_domain_find(const SKDType* domain, SKDUint64 value, SKDUint64* position);
SKD_API SKDBool skd_type_key_find(const SKDType* keys, SKDUint64 value, SKDUint64* position);
SKD_API SKDUint64 skd_type_key_count(const SKDType* keys);
SKD_API SKDBool skd_type_enum_find(const SKDType* enumeration, SKDSint64 value,
                                   SKDUint64* position);
SKD_API SKDBool skd_type_index(SKDContext* ctx, const SKDAllocator* allocator, SKDType* type);

SKD_INLINE SKDBool skd_type_unsized(const SKDType* type) {
	if (type->kind != SKD_TYPE_KIND_ARRAY || skd_slice_length(type->args) == 0) {
		return false;
	}
	const SKDArg count = skd_slice_load(type->args, 0);
	return skd_arg_has_value(count) && skd_arg_count(count) == 0;
}

SKD_INLINE SKDBool skd_type_is_runtime_sized(const SKDType* type) {
	return (type->flags & SKD_TYPE_RUNTIME) != 0;
}

SKD_API SKDUint64 skd_type_hash(SKDUint64 hash, const SKDType* type);
SKD_API void skd_type_print(SKDStream* stream, const SKDType* type);
SKD_API void skd_type_print_open(SKDStream* stream, const SKDType* type, SKDTypes* open);
SKD_API void skd_type_print_generics(SKDStream* stream, SKDArgs generics);
SKD_API void skd_type_print_arg(SKDStream* stream, SKDArg arg);

SKD_INLINE SKDBool skd_layout_fits(const SKDType* type, SKDLayoutRule rule) {
	return rule != SKD_LAYOUT_STD140 || !(type->flags & SKD_TYPE_PADDED);
}

SKD_INLINE SKDLayoutRule skd_type_layout(const SKDType* type) {
	return type->kind == SKD_TYPE_KIND_STRUCT
		? (SKDLayoutRule)type->as.structure.layout
		: SKD_LAYOUT_NONE;
}

SKD_INLINE SKDUint64 skd_layout_stride(const SKDType* type) {
	const SKDType* const member = skd_type_member(type, 0);
	return type->kind == SKD_TYPE_KIND_VECTOR ? member->size : SKD_ALIGN(member->size, member->align);
}

SKD_INLINE SKDUint64 skd_layout_offset(const SKDType* type, SKDLength index) {
	if (type->kind == SKD_TYPE_KIND_STRUCT) {
		return type->as.structure.offsets[index];
	} else if (type->kind == SKD_TYPE_KIND_OPTION) {
		return index == 0 ? 0 : SKD_ALIGN((*skd_slice_data(type->parts))->size, 4);
	}
	return index * skd_layout_stride(type);
}

SKD_EXTERN_C_END

#endif
