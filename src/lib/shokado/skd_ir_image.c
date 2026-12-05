#include "skd_ir_image.h"
#include "skd_context.h"
#include "skd_system.h"
#include "skd_table.h"
#include "skd_stream.h"
#include "skd_type.h"
#include "skd_ir.h"

// Magic of an IR image, "SKDB", and the alignment of every object in it. The first object is at
// this alignment since offset 0 is null.
#define SKD_IR_IMAGE_MAGIC     0x42444b53u
#define SKD_IR_IMAGE_ALIGNMENT 16u

typedef struct SKDIRImage         SKDIRImage;
typedef struct SKDIRImageObject   SKDIRImageObject;
typedef struct SKDIRImageFixup    SKDIRImageFixup;
typedef struct SKDIRImageBlock    SKDIRImageBlock;
typedef struct SKDIRImageLocation SKDIRImageLocation;

typedef SKDSlice(SKDIRImageLocation) SKDIRImageLocations;

struct SKDIRImageLocation {
	SKDUint32   offset;
	SKDLocation location;
};

struct SKDIRImageBlock {
	SKDWords            words;
	SKDIRImageLocations locations;
	SKDUint32           continues;
	SKDUint32           breaks;
	SKDUint8            fast;
};

struct SKDIRImageObject {
	SKDUint64 offset;
	SKDLength size;
};

struct SKDIRImageFixup {
	const void* field; // pointer field of a source object, written as the offset
	SKDUint64   offset;
};

struct SKDIRImage {
	SKDContext*                           ctx;          // The context for this image
	SKDBool                               writing;
	SKDLength                             depth;        // of the type being walked, in enclosing types
	SKDUint8*                             base;         // the bytes given to skd_ir_image_read, after the header
	SKDUint64                             size;         // bytes of the image when reading, counted from the start of base
	SKDUint64                             end;          // end of the last object placed, counted from the start of base
	SKDMap(const void*, SKDIRImageObject) objects;      // by source, in offset order, backed by a scratch arena of the context
	SKDVec(SKDIRImageFixup)               fixups;       // backed by a scratch arena of the context
	SKDArena*                             arena;        // the flattened blocks, on the stack of the execute
	SKDSet(const SKDType*)                types;        // claimed, backed by a scratch arena of the context
	SKDTable                              inst_offsets; // image offset of each instruction written, backed by a scratch arena of the context
	SKDIRModule*                          module;       // the module read into or written
	const SKDIRFunction*                  function;     // of that module, being written
	SKDStream*                            stream;       // of skd_ir_image_write
	SKDString                             bytes;        // of skd_ir_image_read
};

#define skd_ir_image_fail(image, ...) skd_fail((image)->ctx, SKD_STATUS_INVALID, __VA_ARGS__)
#define skd_ir_image_damaged(image) \
	skd_ir_image_fail((image), "the IR image is damaged: a pointer points outside it or into " \
		"another object, or types nest too deep")

static const SKDUint32 SKD_IR_IMAGE_LAYOUT[] = {
	SKD_IR_IMAGE_MAGIC,
	SKD_VERSION_MAJOR,
	SKD_VERSION_MINOR,
	SKD_VERSION_PATCH,
	(SKDUint32)sizeof(void*),
	(SKDUint32)sizeof(SKDLength),
	(SKDUint32)sizeof(SKDIRImageBlock),
	(SKDUint32)sizeof(SKDIRImageLocation),
	(SKDUint32)sizeof(SKDIRValueInfo),
	(SKDUint32)sizeof(SKDIRFunction),
	(SKDUint32)sizeof(SKDIRGlobal),
	(SKDUint32)sizeof(SKDIRAlias),
	(SKDUint32)sizeof(SKDIRFile),
	(SKDUint32)sizeof(SKDType)
};

static void skd_ir_image_visit(SKDIRImage* image, const SKDType** type);

// Give an object the next offset the first time it is seen. Later visits get the same offset.
static SKDUint64 skd_ir_image_place(SKDIRImage* image, const void* source, SKDLength size,
                                    SKDLength align)
{
	const SKDIRImageObject object = { SKD_ALIGN(image->end, align), size };
	SKDUint32 at = 0;
	if (skd_map_find(skd_pointer, &image->objects, source, &at)) {
		return image->objects.values[at].offset;
	}
	skd_map_insert(image->ctx, skd_pointer, &image->objects, source, object);
	image->end = object.offset + size;
	return object.offset;
}

static void skd_ir_image_fixup(SKDIRImage* image, const void* field, SKDUint64 offset) {
	const SKDIRImageFixup fixup = { field, offset };
	skd_vec_push(image->ctx, image->fixups, fixup);
}

// The writer places objects in the order the walk first reaches them, and an object is never
// reached through a borrowed field before its owner. Each object the reader claims must start
// where the last one ended, so no two objects overlap.
static SKDBool skd_ir_image_claim(SKDIRImage* image, SKDUint64 offset, SKDUint64 size,
                                  SKDLength align)
{
	const SKDBool next = offset == SKD_ALIGN(image->end, align);
	image->end = offset + size;
	return next;
}

// When writing, the field is noted with the offset of the object and the module is left as it is.
// When reading, the object is checked to lie within the image before the field is set to it. The
// room is divided instead of the count multiplied to keep a damaged length from overflowing past
// the check. Shared objects are rebased without being claimed, as something else owns them or many
// objects use them. They are claimed at the owner or on the first visit.
static void skd_ir_image_relocate_slice(SKDIRImage* image, void** field, SKDLength count,
                                        SKDLength size, SKDLength align, SKDBool shared)
{
	const SKDUint64 offset = (SKDUint64)(SKDAddress)*field;
	if (count != 0 && !*field) {
		skd_ir_image_damaged(image);
	} else if (image->writing) {
		const SKDUint64 at = count != 0 ? skd_ir_image_place(image, *field, count * size, align) : 0;
		skd_ir_image_fixup(image, field, at);
		return;
	} else if (count == 0) {
		*field = SKD_NULLPTR;
		return;
	} else if (offset >= image->size || count > (image->size - offset) / size
	        || (offset & (align - 1)) != 0
	        || (!shared && !skd_ir_image_claim(image, offset, count * size, align)))
	{
		skd_ir_image_damaged(image);
	}
	*field = image->base + offset;
}

#define SKD_IR_IMAGE_ARRAY(image, array, count, T) \
	skd_ir_image_relocate_slice((image), (void**)&(array), (count), sizeof(T), SKD_ALIGNOF(T), false)
#define SKD_IR_IMAGE_SLICE(image, slice, T) \
	SKD_IR_IMAGE_ARRAY((image), (slice).buffer, skd_slice_length((slice)), T)
#define SKD_IR_IMAGE_HEADER(X) \
	X(name, SKDUint8) X(imports, SKDString) X(aliases, SKDIRAlias) X(files, SKDIRFile) \
	X(templates, SKDIRFunction*) X(functions, SKDIRFunction*) X(globals, SKDIRGlobal*) \
	X(named, const SKDType*)
#define SKD_IR_IMAGE_READ(field, T) \
	module->field.buffer = (T*)(SKDAddress)skd_stream_read_u64(stream); \
	module->field.length = (SKDLength)skd_stream_read_u64(stream);
#define SKD_IR_IMAGE_WRITE(field, T) \
	skd_stream_write_u64(stream, skd_ir_image_target(image, &module->field.buffer)); \
	skd_stream_write_u64(stream, skd_slice_length(module->field));
#define SKD_IR_IMAGE_TAKE(image, field, T) SKD_IR_IMAGE_ARRAY((image), *(field), 1, T)

// Claim the bytes of a string, as a write to an object hidden under them would change the string
// after it is verified.
static void skd_ir_image_relocate_string(SKDIRImage* image, SKDString* string) {
	SKD_IR_IMAGE_SLICE(image, *string, SKDUint8);
}

static SKDBool skd_ir_image_fits_payload(const SKDType* object) {
	switch (object->kind) {
	case SKD_TYPE_KIND_SCALAR: return skd_type_scalar_builtin(object->as.scalar) != SKD_NULLPTR;
	case SKD_TYPE_KIND_STRUCT: return object->as.structure.layout < SKD_LAYOUT_COUNT;
	case SKD_TYPE_KIND_SPACE:  return object->as.space < SKD_SPACE_COUNT;
	case SKD_TYPE_KIND_PARAM:  return object->as.param.bound < SKD_BOUND_COUNT;
	case SKD_TYPE_KIND_SIGNATURE:
		return object->as.signature.arity < skd_slice_length(object->parts);
	case SKD_TYPE_KIND_IMAGE:
		return object->as.image.kind < SKD_IMAGE_KIND_COUNT
		    && skd_type_dimension_row(object->as.image.dimensions) != SKD_IMAGE_NONE;
	default: return true;
	}
}

static void skd_ir_image_walk_type(SKDIRImage* image, const SKDType** type) {
	const SKDLength align = SKD_ALIGNOF(SKDType);
	image->depth++;
	if (!image->writing && image->depth > SKD_TYPE_DEPTH) {
		skd_ir_image_damaged(image);
	} else if (*type) {
		skd_ir_image_relocate_slice(image, (void**)type, 1, sizeof(SKDType), align, true);
		skd_ir_image_visit(image, type);
	}
	image->depth--;
}

static void skd_ir_image_walk_types(SKDIRImage* image, SKDTypes* types) {
	SKD_IR_IMAGE_SLICE(image, *types, const SKDType*);
	for skd_slice_each(const SKDType*, elem, *types) {
		skd_ir_image_walk_type(image, elem);
		if (!*elem) {
			skd_ir_image_damaged(image);
		}
	}
}

static void skd_ir_image_walk_args(SKDIRImage* image, SKDArgs* args) {
	SKD_IR_IMAGE_SLICE(image, *args, SKDArg);
	for skd_slice_each(SKDArg, elem, *args) {
		skd_ir_image_walk_type(image, &elem->type);
		if (!elem->type) {
			skd_ir_image_damaged(image);
		}
		SKD_IR_IMAGE_SLICE(image, elem->value, SKDUint64);
	}
}

static void skd_ir_image_walk_members(SKDIRImage* image, SKDType* type) {
	skd_ir_image_walk_types(image, &type->parts);
	skd_ir_image_walk_args(image, &type->args);
	switch (type->kind) {
	case SKD_TYPE_KIND_ENUM: {
		SKDEnums* const enums = &type->as.enumeration.enums;
		skd_ir_image_relocate_string(image, &type->as.enumeration.name);
		SKD_IR_IMAGE_SLICE(image, *enums, SKDEnumerator);
		const SKDLength count = skd_slice_length(*enums);
		const SKDLength n_positions = count != 0 ? count + 1 : 0;
		SKD_IR_IMAGE_ARRAY(image, type->as.enumeration.order, count, SKDUint32);
		SKD_IR_IMAGE_ARRAY(image, type->as.enumeration.runs.buffer, count, SKDRange);
		SKD_IR_IMAGE_ARRAY(image, type->as.enumeration.positions, n_positions, SKDUint64);
		for skd_slice_each(SKDEnumerator, elem, *enums) {
			skd_ir_image_relocate_string(image, &elem->name);
		}
		break;
	}
	case SKD_TYPE_KIND_DOMAIN: {
		const SKDLength count = skd_slice_length(type->as.domain.ranges) + 1;
		skd_ir_image_relocate_string(image, &type->as.domain.name);
		SKD_IR_IMAGE_SLICE(image, type->as.domain.ranges, SKDRange);
		SKD_IR_IMAGE_ARRAY(image, type->as.domain.positions, count, SKDUint64);
		break;
	}
	case SKD_TYPE_KIND_STRUCT: {
		SKDStructType* const structure = &type->as.structure;
		const SKDLength count = skd_type_length(type);
		skd_ir_image_relocate_string(image, &structure->name);
		SKD_IR_IMAGE_ARRAY(image, structure->names, count, SKDString);
		SKD_IR_IMAGE_ARRAY(image, structure->inputs, structure->inputs ? count : 0, SKDUint8);
		SKD_IR_IMAGE_ARRAY(image, structure->offsets, count, SKDUint64);
		SKD_IR_IMAGE_ARRAY(image, structure->lanes, count, SKDLength);
		for (SKDLength i = 0; i < count; i++) {
			skd_ir_image_relocate_string(image, &structure->names[i]);
		}
		break;
	}
	case SKD_TYPE_KIND_PARAM:
		skd_ir_image_relocate_string(image, &type->as.param.name);
		SKD_IR_IMAGE_SLICE(image, type->as.param.values, SKDRange);
		break;
	case SKD_TYPE_KIND_FUNCTION: skd_ir_image_relocate_string(image, &type->as.function); break;
	case SKD_TYPE_KIND_SIGNATURE: {
		const SKDLength count = type->as.signature.arity + skd_slice_length(skd_type_results(type));
		SKD_IR_IMAGE_ARRAY(image, type->as.signature.frame, count, SKDUint32);
		break;
	}
	case SKD_TYPE_KIND_ARRAY: case SKD_TYPE_KIND_TABLE:
		if (image->writing) {
			skd_ir_image_fixup(image, &type->as.innermost, 0);
		}
		break;
	default: break;
	}
}

static void skd_ir_image_adopt(SKDIRImage* image, const SKDType** type) {
	const SKDType* const object = *type;
	if (image->writing) {
		return;
	} else if (object->depth > SKD_TYPE_DEPTH) {
		skd_ir_image_damaged(image);
	} else if (!skd_type_is_nominal(object)
	        && !skd_type_adopt(&image->module->types, image->ctx, type))
	{
		skd_ir_image_damaged(image);
	}
}

static void skd_ir_image_visit(SKDIRImage* image, const SKDType** type) {
	SKDType* const object = (SKDType*)*type;
	const SKDUint64 at = (SKDUint64)((SKDAddress)object - (SKDAddress)image->base);
	SKDUint32 found = 0;
	SKDUint32 context = 0;
	SKDUint8 bytes[2] = { 0, 0 };
	// Types are claimed on the first visit.
	if (skd_set_find(skd_pointer, &image->types, object, &found)) {
		skd_ir_image_adopt(image, type);
		return;
	}
	skd_set_insert(image->ctx, skd_pointer, &image->types, object);
	if (image->writing) {
		skd_ir_image_walk_members(image, object);
		return;
	} else if (!skd_ir_image_claim(image, at, sizeof *object, SKD_ALIGNOF(SKDType))) {
		skd_ir_image_damaged(image);
	} else if (object->kind == SKD_TYPE_KIND_STRUCT) {
		const SKDUint32 defined = SKD_STRUCT_BOUND | SKD_STRUCT_DATA | SKD_STRUCT_FEATURE;
		bytes[0] = (SKDUint8)(object->as.structure.flags & ~defined);
	} else if (object->kind == SKD_TYPE_KIND_IMAGE) {
		skd_memory_copy(&bytes[0], &object->as.image.layered, 1);
		skd_memory_copy(&bytes[1], &object->as.image.multisampled, 1);
	} else if (object->kind == SKD_TYPE_KIND_SIGNATURE) {
		skd_memory_copy(&bytes[0], &object->as.signature.constant, 1);
	}
	if ((bytes[0] | bytes[1]) > 1 || object->kind >= SKD_TYPE_KIND_COUNT
	 || (object->kind == SKD_TYPE_KIND_SIGNATURE && object->as.signature.implicits != 0)
	 || !skd_ir_image_fits_payload(object))
	{
		skd_ir_image_damaged(image);
	}
	object->depth = SKD_TYPE_DEPTH + 1;
	if (!skd_type_fits_kind(object)) {
		skd_ir_image_damaged(image);
	}
	skd_ir_image_walk_members(image, object);
	const SKDLength n_fields = object->kind == SKD_TYPE_KIND_STRUCT ? skd_type_length(object) : 0;
	for (SKDLength i = 0; i < n_fields; i++) {
		if (skd_type_input(object, i, &context) && context >= SKD_IR_CONTEXT_COUNT) {
			skd_ir_image_damaged(image);
		}
	}
	skd_type_derive(object);
	skd_ir_image_adopt(image, type);
}

static void skd_ir_image_flatten(SKDIRImage* image, SKDIRBlock** field) {
	SKDContext* const ctx = image->ctx;
	const SKDAllocator* const allocator = &image->arena->allocator;
	const SKDIRBlock* const block = *field;
	const SKDLength align = SKD_ALIGNOF(SKDIRImageBlock);
	SKDIRImageBlock* const flat = SKD_ALLOC(ctx, allocator, SKDIRImageBlock, true);
	const SKDUint64 head = skd_ir_image_place(image, flat, sizeof *flat, align);
	const SKDUint64 start = SKD_ALIGN(head + sizeof *flat, SKD_ALIGNOF(SKDUint32));
	SKDLength length = 0, count = 0;
	SKDLength n_words = 0, n_locations = 0;
	skd_ir_image_fixup(image, field, head);
	for skd_slice_each(const SKDIRSlot, slot, block->insts) {
		length += skd_ir_inst_size(slot->inst);
		count += slot->location != SKD_LOCATION_NONE;
	}
	skd_slice_new(ctx, &flat->words, allocator, SKD_NULLPTR, length);
	skd_slice_new(ctx, &flat->locations, allocator, SKD_NULLPTR, count);
	flat->continues = block->continues;
	flat->breaks = block->breaks;
	flat->fast = block->fast;
	for skd_slice_each(const SKDIRSlot, slot, block->insts) {
		const SKDIRInst* const inst = slot->inst;
		SKDIRInst* const word = (SKDIRInst*)skd_slice_addr(flat->words, n_words);
		SKDIROperand operands[SKD_IR_LIMIT];
		const SKDIRImageLocation location = { (SKDUint32)n_words, slot->location };
		const SKDUint64 at = start + sizeof(SKDUint32) * n_words;
		skd_table_insert(ctx, &image->inst_offsets, skd_hash_key(inst), (SKDUint32)at);
		if (slot->location != SKD_LOCATION_NONE) {
			skd_slice_store(flat->locations, n_locations++, location);
		}
		const SKDBool wide = (inst->word & SKD_IR_WIDE) != 0;
		if (wide && skd_ir_narrow(image->module, image->function, inst, operands)) {
			const SKDIRValue result = skd_ir_result(inst);
			const SKDUint32 arity = (SKDUint32)skd_slice_length(skd_ir_operands(inst));
			skd_ir_encode(word, skd_ir_opcode(inst), skd_ir_flags(inst), result, operands, arity);
		} else {
			skd_memory_copy(word, inst, sizeof(SKDUint32) * skd_ir_inst_size(inst));
		}
		n_words += skd_ir_inst_size(word);
	}
	flat->words = skd_agg(SKDWords){ skd_slice_data(flat->words), n_words };
	SKD_IR_IMAGE_SLICE(image, flat->words, SKDUint32);
	SKD_IR_IMAGE_SLICE(image, flat->locations, SKDIRImageLocation);
}

static void skd_ir_image_unflatten(SKDIRImage* image, SKDIRBlock** field) {
	const SKDAllocator* const allocator = &image->module->arena.allocator;
	SKD_IR_IMAGE_TAKE(image, field, SKDIRImageBlock);
	SKDIRImageBlock* const flat = (SKDIRImageBlock*)*field;
	SKD_IR_IMAGE_SLICE(image, flat->words, SKDUint32);
	SKD_IR_IMAGE_SLICE(image, flat->locations, SKDIRImageLocation);
	const SKDIRImageLocations locations = flat->locations;
	const SKDLength n_locations = skd_slice_length(locations);
	SKDIRBlock* const block = SKD_ALLOC(image->ctx, allocator, SKDIRBlock, true);
	SKDLength count = 0, next = 0;
	for (SKDLength n = skd_slice_length(flat->words), at = 0; at < n; count++) {
		const SKDIRInst* const inst = (const SKDIRInst*)skd_slice_addr(flat->words, at);
		const SKDLength room = n - at;
		if ((inst->word & SKD_IR_OPCODE_MASK) >= SKD_IR_OPCODE_COUNT
		 || skd_ir_head(inst->word) > room || skd_ir_inst_size(inst) > room)
		{
			skd_ir_image_damaged(image);
		}
		at += skd_ir_inst_size(inst);
	}
	skd_slice_new(image->ctx, &block->insts, allocator, SKD_NULLPTR, count);
	for (SKDLength at = 0, i = 0; i < count; i++) {
		SKDIRSlot* const slot = skd_slice_addr(block->insts, i);
		const SKDBool located = next < n_locations && skd_slice_load(locations, next).offset == at;
		slot->inst = (SKDIRInst*)skd_slice_addr(flat->words, at);
		slot->location = located ? skd_slice_load(locations, next++).location : SKD_LOCATION_NONE;
		if (next < n_locations && skd_slice_load(locations, next).offset <= at) {
			skd_ir_image_damaged(image);
		}
		at += skd_ir_inst_size(slot->inst);
	}
	block->continues = flat->continues;
	block->breaks = flat->breaks;
	block->fast = flat->fast;
	*field = block;
	if (next != n_locations) {
		skd_ir_image_damaged(image);
	}
}

static void skd_ir_image_walk_blocks(SKDIRImage* image, SKDIRBlocks* blocks) {
	SKD_IR_IMAGE_SLICE(image, *blocks, SKDIRBlock*);
	for skd_slice_each(SKDIRBlock*, elem, *blocks) {
		if (image->writing) {
			skd_ir_image_flatten(image, elem);
		} else {
			skd_ir_image_unflatten(image, elem);
		}
	}
}

static void skd_ir_image_walk_functions(SKDIRImage* image, SKDIRFunctions functions) {
	for skd_slice_each(SKDIRFunction*, fn, functions) {
		image->function = *fn;
		SKD_IR_IMAGE_TAKE(image, fn, SKDIRFunction);
		SKDIRFunction* const function = *fn;
		SKDIRValueInfos* const values = &function->values;
		SKDUint32 at = 0;
		if (!image->writing && function->opcode >= SKD_IR_OPCODE_COUNT) {
			skd_ir_image_damaged(image);
		}
		skd_ir_image_relocate_string(image, &function->symbol.name);
		skd_ir_image_walk_type(image, &function->symbol.type);
		SKD_IR_IMAGE_SLICE(image, function->callees, SKDIRCallee);
		skd_ir_image_walk_type(image, &function->instance);
		for skd_slice_each(SKDIRCallee, elem, function->callees) {
			skd_ir_image_walk_type(image, &elem->type);
		}
		SKD_IR_IMAGE_SLICE(image, function->inputs, SKDIRBinding);
		SKD_IR_IMAGE_SLICE(image, function->outputs, SKDIRBinding);
		SKD_IR_IMAGE_SLICE(image, function->args, SKDIRValue);
		skd_ir_image_walk_blocks(image, &function->blocks);
		SKD_IR_IMAGE_SLICE(image, *values, SKDIRValueInfo);
		for skd_slice_each(SKDIRValueInfo, info, *values) {
			const SKDUint64 offset = (SKDUint64)(SKDAddress)info->def;
			skd_ir_image_walk_type(image, &info->type);
			if (!info->def) {
				continue;
			} else if (image->writing) {
				skd_table_find_key(&image->inst_offsets, skd_hash_key(info->def), &at);
				skd_ir_image_fixup(image, &info->def, at);
			} else if (offset >= image->size) {
				skd_ir_image_damaged(image);
			} else {
				info->def = (SKDIRInst*)(image->base + offset);
			}
		}
	}
}

static void skd_ir_image_walk_module(SKDIRImage* image, SKDIRModule* module) {
	skd_ir_image_relocate_string(image, &module->name);
	SKD_IR_IMAGE_SLICE(image, module->imports, SKDString);
	SKD_IR_IMAGE_SLICE(image, module->aliases, SKDIRAlias);
	SKD_IR_IMAGE_SLICE(image, module->files, SKDIRFile);
	for skd_slice_each(SKDIRFile, elem, module->files) {
		skd_ir_image_relocate_string(image, &elem->name);
		skd_ir_image_relocate_string(image, &elem->path);
	}
	for skd_slice_each(SKDString, elem, module->imports) {
		skd_ir_image_relocate_string(image, elem);
	}
	for skd_slice_each(SKDIRAlias, elem, module->aliases) {
		skd_ir_image_relocate_string(image, &elem->symbol.name);
		skd_ir_image_walk_type(image, &elem->symbol.type);
	}
	SKD_IR_IMAGE_SLICE(image, module->functions, SKDIRFunction*);
	SKD_IR_IMAGE_SLICE(image, module->templates, SKDIRFunction*);
	SKD_IR_IMAGE_SLICE(image, module->globals, SKDIRGlobal*);
	skd_ir_image_walk_types(image, &module->named);
	skd_ir_image_walk_functions(image, module->functions);
	skd_ir_image_walk_functions(image, module->templates);
	for (SKDLength n = image->writing ? 0 : skd_slice_length(module->templates), i = 0; i < n; i++) {
		skd_slice_load(module->templates, i)->untrusted = true;
	}
	for skd_slice_each(SKDIRGlobal*, global, module->globals) {
		SKD_IR_IMAGE_TAKE(image, global, SKDIRGlobal);
		skd_ir_image_relocate_string(image, &(*global)->symbol.name);
		skd_ir_image_walk_type(image, &(*global)->symbol.type);
		SKD_IR_IMAGE_SLICE(image, (*global)->data, SKDUint64);
	}
}

static void skd_ir_image_init(SKDIRImage* image, SKDContext* ctx, SKDIRModule* module,
                              SKDBool writing)
{
	skd_memory_fill(image, 0, sizeof *image);
	image->ctx = ctx;
	image->writing = writing;
	image->module = module;
	image->end = SKD_IR_IMAGE_ALIGNMENT;
}

static void skd_ir_image_acquire(SKDIRImage* image, SKDStack* stack) {
	skd_acquire_scratch_set(image->ctx, &image->types, 64);
	if (image->writing) {
		image->arena = stack->arena;
		image->inst_offsets = skd_acquire_scratch_table(image->ctx);
		skd_acquire_scratch_map(image->ctx, &image->objects, 256);
		image->fixups = skd_acquire_scratch_vec(image->ctx, SKDIRImageFixup, 256);
	}
}

static void skd_ir_image_release(SKDIRImage* image) {
	SKDContext* const ctx = image->ctx;
	skd_release_scratch_set(ctx, &image->types);
	skd_release_scratch_vec(ctx, image->fixups);
	skd_release_scratch_table(ctx, &image->inst_offsets);
	skd_release_scratch_map(ctx, &image->objects);
}

static SKDSint32 skd_ir_image_compare(const void* udata, const void* a, const void* b) {
	const SKDAddress x = (SKDAddress)((const SKDIRImageFixup*)a)->field;
	const SKDAddress y = (SKDAddress)((const SKDIRImageFixup*)b)->field;
	(void)udata;
	return SKD_COMPARE(x, y);
}

static SKDLength skd_ir_image_first(const SKDIRImage* image, const void* address) {
	SKDLength low = 0, high = skd_vec_length(image->fixups);
	while (low < high) {
		const SKDLength middle = low + (high - low) / 2;
		if ((SKDAddress)image->fixups[middle].field < (SKDAddress)address) {
			low = middle + 1;
		} else {
			high = middle;
		}
	}
	return low;
}

static SKDUint64 skd_ir_image_target(const SKDIRImage* image, const void* field) {
	return image->fixups[skd_ir_image_first(image, field)].offset;
}

// Write the image straight from the module, with each noted field written as the offset of the
// object it refers to.
static void skd_ir_image_emit(const SKDIRImage* image, const SKDIRModule* module, SKDStream* stream)
{
	static const SKDUint8 ZEROS[SKD_IR_IMAGE_ALIGNMENT] = { 0 };
	const SKDLength n_fixups = skd_vec_length(image->fixups);
	const SKDAllocator* const allocator = &image->arena->allocator;
	SKDIRImageFixup* const spare =
		SKD_ALLOC_ARRAY(image->ctx, allocator, SKDIRImageFixup, n_fixups, false);
	SKDUint64 at = SKD_IR_IMAGE_ALIGNMENT;
	skd_sort(image->fixups, spare, n_fixups, sizeof *spare, skd_ir_image_compare, SKD_NULLPTR);
	for (SKDLength n = SKD_COUNTOF(SKD_IR_IMAGE_LAYOUT), i = 0; i < n; i++) {
		skd_stream_write_u32(stream, SKD_IR_IMAGE_LAYOUT[i]);
	}
	skd_stream_write_u64(stream, image->end);
	SKD_IR_IMAGE_HEADER(SKD_IR_IMAGE_WRITE)
	skd_stream_write(stream, ZEROS, SKD_IR_IMAGE_ALIGNMENT);
	for skd_vec_enumerate(i, image->objects.values) {
		const SKDIRImageObject* const object = &image->objects.values[i];
		const SKDUint8* const bytes = (const SKDUint8*)image->objects.keys[i];
		const SKDAddress end = (SKDAddress)(bytes + object->size);
		SKDLength done = 0;
		skd_stream_write(stream, ZEROS, object->offset - at);
		for (SKDLength f = skd_ir_image_first(image, bytes); f < n_fixups; f++) {
			const SKDIRImageFixup* const fixup = &image->fixups[f];
			if ((SKDAddress)fixup->field >= end) {
				break;
			}
			const SKDLength place = (SKDLength)((const SKDUint8*)fixup->field - bytes);
			const SKDAddress offset = (SKDAddress)fixup->offset;
			skd_stream_write(stream, bytes + done, place - done);
			skd_stream_write(stream, &offset, sizeof offset);
			done = place + sizeof offset;
		}
		skd_stream_write(stream, bytes + done, object->size - done);
		at = object->offset + object->size;
	}
}

static void skd_ir_image_execute_write(SKDStack* stack, void* udata) {
	SKDIRImage* const image = (SKDIRImage*)udata;
	skd_ir_image_acquire(image, stack);
	skd_ir_image_walk_module(image, image->module);
	skd_ir_image_emit(image, image->module, image->stream);
	skd_ir_image_release(image);
	const SKDStatus wrote = skd_stream_status(image->stream);
	if (wrote != SKD_STATUS_OK) {
		skd_raise(image->ctx, wrote);
	}
}

SKDStatus skd_ir_image_write(const SKDIRModule* module, SKDStream* stream, SKDContext* ctx) {
	SKDIRImage image;
	skd_profile_begin(ctx, SKD_STRING("write image"));
	skd_ir_image_init(&image, ctx, (SKDIRModule*)module, true);
	image.stream = stream;
	return skd_profile_end(ctx, skd_context_execute(ctx, skd_ir_image_execute_write, &image));
}

static void skd_ir_image_execute_read(SKDStack* stack, void* udata) {
	SKDIRImage* const image = (SKDIRImage*)udata;
	SKDIRModule* const module = image->module;
	const SKDString bytes = image->bytes;
	SKDMemoryStream memory;
	SKDStream* const stream = skd_memory_stream_init(&memory, bytes);
	SKDBool same = true;
	skd_ir_image_acquire(image, stack);
	for (SKDLength n = SKD_COUNTOF(SKD_IR_IMAGE_LAYOUT), i = 0; i < n; i++) {
		same &= skd_stream_read_u32(stream) == SKD_IR_IMAGE_LAYOUT[i];
	}
	// Anything read from a truncated stream past this point is zero. The error is reported once
	// below.
	if (!same && skd_stream_status(stream) == SKD_STATUS_OK) {
		skd_ir_image_fail(image, "not an IR image from this build of Shokado");
	}
	const SKDUint64 size = skd_stream_read_u64(stream);
	SKD_IR_IMAGE_HEADER(SKD_IR_IMAGE_READ)
	const SKDLength at = (SKDLength)skd_stream_tell(stream);
	if (skd_stream_status(stream) != SKD_STATUS_OK || size < SKD_IR_IMAGE_ALIGNMENT
	 || size != skd_string_length(bytes) - at)
	{
		skd_ir_image_fail(image, "the IR image is not as long as its header says");
	}
	image->size = size;
	image->base = skd_slice_data(bytes) + at;
	skd_ir_image_walk_module(image, module);
	skd_ir_image_release(image);
}

SKDStatus skd_ir_image_read(SKDIRModule* module, SKDString bytes, SKDContext* ctx) {
	SKDIRImage image;
	skd_profile_begin(ctx, SKD_STRING("read image"));
	skd_ir_image_init(&image, ctx, module, false);
	image.bytes = bytes;
	const SKDStatus status = skd_context_execute(ctx, skd_ir_image_execute_read, &image);
	if (status != SKD_STATUS_OK) {
		skd_ir_module_reset(module, ctx);
	}
	return skd_profile_end(ctx, status);
}
