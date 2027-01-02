#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#include "rhi.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <float.h>

typedef struct MtlDevice  MtlDevice;
typedef struct MtlBuffer  MtlBuffer;
typedef struct MtlTexture MtlTexture;
typedef struct MtlProgram MtlProgram;

struct MtlBuffer {
	void*   buffer;
	RHIKind kind;
};

struct MtlTexture {
	void*          texture;
	RHIFormat      format;
	SKDUint32      width;
	SKDUint32      height;
	SKDUint32      array_layers;
	SKDUint32      levels;
	MTLPixelFormat pixel_format;
};

struct MtlProgram {
	void*      pipeline;
	SKDBool    compute;
	SKDUint32  workgroup[3];
	SKDUint32  n_bindings;
	RHIBinding bindings[RHI_BINDINGS];
};

struct MtlDevice {
	RHIDevice          rhi;
	void*              device;
	void*              queue;
	void*              samplers[RHI_FILTER_COUNT];
	SDL_MetalView      view;
	SKDVec(MtlProgram) programs;
	SKDVec(MtlBuffer)  buffers;
	SKDVec(MtlTexture) textures;
};

static const MTLPixelFormat MTL_FORMATS[] = {
	MTLPixelFormatRGBA8Unorm, MTLPixelFormatR8Unorm, MTLPixelFormatRGBA32Float,
	MTLPixelFormatDepth32Float, MTLPixelFormatR32Uint
};

static const MTLTextureType MTL_TEXTURE_TYPES[] = {
	MTLTextureType2D, MTLTextureType2DArray, MTLTextureTypeCube, MTLTextureTypeCubeArray
};

static void* mtl_retain(id object) {
	return object ? (void*)CFBridgingRetain(object) : SKD_NULLPTR;
}

static void mtl_release(void** slot) {
	if (*slot) {
		CFRelease(*slot);
		*slot = SKD_NULLPTR;
	}
}

static SKDString mtl_error_text(NSError* error) {
	const char* const text = error ? error.localizedDescription.UTF8String : "unknown error";
	return host_string(text ? text : "unknown error");
}

static SKDBool mtl_wait(MtlDevice* mtl, id<MTLCommandBuffer> command, const char* what) {
	(void)what;
	[command commit];
	[command waitUntilCompleted];
	if (command.error) {
		return rhi_fail(mtl, "Metal: {} failed: {}", host_string(what),
			mtl_error_text(command.error));
	}
	return true;
}

static SKDBool mtl_upload_texture(MtlDevice* mtl, id<MTLTexture> target, RHIFormat format,
                                  SKDUint32 width, SKDUint32 height, SKDUint32 array_layers,
                                  SKDUint32 levels, const void* texels)
{
	id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
	id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)mtl->queue;
	const SKDUint8* level = (const SKDUint8*)texels;
	SKDLength total = 0;
	for (SKDUint32 l = 0; l < levels; l++) {
		const SKDLength slice = rhi_level_size(format, width, height, l);
		total += SKD_ALIGN(slice, 16) * array_layers;
	}
	id<MTLBuffer> staging = [dev newBufferWithLength:SKD_MAX(total, 1)
	                                         options:MTLResourceStorageModeShared];
	if (!staging) {
		return rhi_fail(mtl, "Metal: out of memory allocating texture staging buffer");
	}
	id<MTLCommandBuffer> command = [queue commandBuffer];
	id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
	if (!command || !blit) {
		return rhi_fail(mtl, "Metal: failed to create blit command encoder");
	}
	SKDUint8* const dst = (SKDUint8*)staging.contents;
	SKDLength offset = 0;
	for (SKDUint32 l = 0; l < levels; l++) {
		const SKDUint32 w = rhi_extent(width, l);
		const SKDUint32 h = rhi_extent(height, l);
		const SKDLength row = (SKDLength)w * rhi_texel_size(format);
		const SKDLength slice = row * h;
		for (SKDUint32 f = 0; f < array_layers; f++) {
			skd_memory_copy(dst + offset, level, slice);
			[blit copyFromBuffer:staging
			        sourceOffset:offset
			   sourceBytesPerRow:row
			 sourceBytesPerImage:slice
			          sourceSize:MTLSizeMake(w, h, 1)
			           toTexture:target
			    destinationSlice:f
			    destinationLevel:l
			   destinationOrigin:MTLOriginMake(0, 0, 0)];
			level += slice;
			offset += SKD_ALIGN(slice, 16);
		}
	}
	[blit endEncoding];
	return mtl_wait(mtl, command, "texture upload");
}

static RHITexture mtl_create_texture(RHIDevice* device, RHIFormat format, RHIViewType view_type,
                                     SKDUint32 width, SKDUint32 height, SKDUint32 layers,
                                     SKDUint32 levels, const void* texels)
{
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		const SKDBool arrayed = view_type == RHI_VIEW_TYPE_2D_ARRAY
		                     || view_type == RHI_VIEW_TYPE_CUBE_ARRAY;
		const SKDUint32 array_layers = rhi_array_layers(view_type, layers);
		MTLTextureDescriptor* desc = [[MTLTextureDescriptor alloc] init];
		desc.textureType = MTL_TEXTURE_TYPES[view_type];
		desc.pixelFormat = MTL_FORMATS[format];
		desc.width = width;
		desc.height = height;
		desc.depth = 1;
		desc.mipmapLevelCount = levels;
		desc.arrayLength = arrayed ? layers : 1;
		desc.storageMode = MTLStorageModePrivate;
		desc.usage = (texels != SKD_NULLPTR || format == RHI_FORMAT_D32F)
			? MTLTextureUsageShaderRead
			: (MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite
			   | MTLTextureUsageRenderTarget);
		id<MTLTexture> tex = [dev newTextureWithDescriptor:desc];
		if (!tex) {
			(void)rhi_fail(mtl, "Metal: newTextureWithDescriptor failed");
			return 0;
		}
		if (texels && !mtl_upload_texture(mtl, tex, format, width, height, array_layers, levels,
		                                  texels))
		{
			return 0;
		}
		MtlTexture entry = {
			mtl_retain(tex), format, width, height, array_layers, levels, MTL_FORMATS[format]
		};
		if (!skd_vec_push(device->ctx, mtl->textures, entry)) {
			mtl_release(&entry.texture);
			return 0;
		}
		return (RHITexture)skd_vec_length(mtl->textures);
	}
}

static void mtl_destroy_texture(RHIDevice* device, RHITexture texture) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		mtl_release(&mtl->textures[texture - 1].texture);
	}
}

static void mtl_fini(RHIDevice* device) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		for skd_vec_each(MtlProgram, program, mtl->programs) {
			mtl_release(&program->pipeline);
		}
		for skd_vec_each(MtlBuffer, buffer, mtl->buffers) {
			mtl_release(&buffer->buffer);
		}
		for skd_vec_each(MtlTexture, texture, mtl->textures) {
			mtl_release(&texture->texture);
		}
		for (SKDUint32 i = 0; i < RHI_FILTER_COUNT; i++) {
			mtl_release(&mtl->samplers[i]);
		}
		skd_vec_delete(mtl->programs);
		skd_vec_delete(mtl->buffers);
		skd_vec_delete(mtl->textures);
		if (mtl->view) {
			SDL_Metal_DestroyView(mtl->view);
			mtl->view = SKD_NULLPTR;
		}
		mtl_release(&mtl->queue);
		mtl_release(&mtl->device);
	}
}

static SKDBool mtl_init(RHIDevice* device, SKDUint32 width, SKDUint32 height,
                        SKDGenOptions* options)
{
	@autoreleasepool {
		SKDContext* const ctx = device->ctx;
		MtlDevice* const mtl = (MtlDevice*)device;
		(void)options;
		id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
		if (!dev) {
			return rhi_fail(mtl, "Metal: no default device");
		}
		id<MTLCommandQueue> queue = [dev newCommandQueue];
		if (!queue) {
			return rhi_fail(mtl, "Metal: newCommandQueue failed");
		}
		mtl->device = mtl_retain(dev);
		mtl->queue = mtl_retain(queue);
		if (!skd_vec_new(ctx, mtl->programs, device->allocator, 4)
		 || !skd_vec_new(ctx, mtl->buffers, device->allocator, 4)
		 || !skd_vec_new(ctx, mtl->textures, device->allocator, 4))
		{
			return rhi_fail(mtl, "out of memory");
		}
		for (SKDUint32 i = 0; i < RHI_FILTER_COUNT; i++) {
			MTLSamplerDescriptor* desc = [[MTLSamplerDescriptor alloc] init];
			const MTLSamplerMinMagFilter filter = i == RHI_FILTER_LINEAR
				? MTLSamplerMinMagFilterLinear
				: MTLSamplerMinMagFilterNearest;
			desc.minFilter = filter;
			desc.magFilter = filter;
			desc.mipFilter = i == RHI_FILTER_LINEAR
				? MTLSamplerMipFilterLinear
				: MTLSamplerMipFilterNearest;
			desc.sAddressMode = MTLSamplerAddressModeClampToEdge;
			desc.tAddressMode = MTLSamplerAddressModeClampToEdge;
			desc.rAddressMode = MTLSamplerAddressModeClampToEdge;
			desc.lodMinClamp = 0.0f;
			desc.lodMaxClamp = FLT_MAX;
			desc.compareFunction = i == RHI_FILTER_COMPARE
				? MTLCompareFunctionLessEqual
				: MTLCompareFunctionNever;
			id<MTLSamplerState> sampler = [dev newSamplerStateWithDescriptor:desc];
			if (!sampler) {
				return rhi_fail(mtl, "Metal: newSamplerStateWithDescriptor failed");
			}
			mtl->samplers[i] = mtl_retain(sampler);
		}
		device->languages = 1u << RHI_LANGUAGE_AIR;
		device->backbuffer = mtl_create_texture(device, RHI_FORMAT_RGBA8, RHI_VIEW_TYPE_2D, width,
			height, 1, 1, SKD_NULLPTR);
		return device->backbuffer != 0;
	}
}

static id<MTLFunction> mtl_load_function(MtlDevice* mtl, const RHIShader* shader) {
	id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
	const SKDString code = shader->code;
	const SKDString name = shader->entry;
	if (skd_string_length(code) == 0) {
		(void)rhi_fail(mtl, "Metal: empty metallib for {}", name);
		return nil;
	}
	dispatch_data_t data = dispatch_data_create(skd_slice_data(code), skd_string_length(code),
		dispatch_get_main_queue(), DISPATCH_DATA_DESTRUCTOR_DEFAULT);
	NSError* err = nil;
	id<MTLLibrary> library = [dev newLibraryWithData:data error:&err];
	if (!library) {
		(void)rhi_fail(mtl, "Metal: newLibraryWithData({}) failed: {}", name, mtl_error_text(err));
		return nil;
	}
	NSString* entry = [[NSString alloc] initWithBytes:skd_slice_data(name)
	                                           length:skd_string_length(name)
	                                         encoding:NSUTF8StringEncoding];
	id<MTLFunction> fn = [library newFunctionWithName:entry];
	if (!fn) {
		(void)rhi_fail(mtl, "Metal: missing function {}", name);
	}
	return fn;
}

static RHIProgram mtl_create_program(RHIDevice* device, const RHIShader* shaders, SKDLength count,
                                     const RHIBinding* bindings, SKDLength n_bindings)
{
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		MtlProgram program;
		skd_memory_fill(&program, 0, sizeof program);
		program.n_bindings = (SKDUint32)n_bindings;
		skd_memory_copy(program.bindings, bindings, sizeof *bindings * n_bindings);
		NSError* err = nil;
		if (count == 1 && shaders[0].stage == RHI_STAGE_COMPUTE) {
			id<MTLFunction> fn = mtl_load_function(mtl, &shaders[0]);
			if (!fn) {
				return 0;
			}
			id<MTLComputePipelineState> pso = [dev newComputePipelineStateWithFunction:fn
			                                                                     error:&err];
			if (!pso) {
				(void)rhi_fail(mtl, "Metal: newComputePipelineStateWithFunction failed: {}",
					mtl_error_text(err));
				return 0;
			}
			program.pipeline = mtl_retain(pso);
			program.compute = true;
			skd_memory_copy(program.workgroup, shaders[0].workgroup, sizeof program.workgroup);
		} else {
			MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
			desc.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
			for (SKDLength i = 0; i < count; i++) {
				id<MTLFunction> fn = mtl_load_function(mtl, &shaders[i]);
				if (!fn) {
					return 0;
				}
				if (shaders[i].stage == RHI_STAGE_VERTEX) {
					desc.vertexFunction = fn;
				} else if (shaders[i].stage == RHI_STAGE_FRAGMENT) {
					desc.fragmentFunction = fn;
				}
			}
			id<MTLRenderPipelineState> pso = [dev newRenderPipelineStateWithDescriptor:desc
			                                                                     error:&err];
			if (!pso) {
				(void)rhi_fail(mtl, "Metal: newRenderPipelineStateWithDescriptor failed: {}",
					mtl_error_text(err));
				return 0;
			}
			program.pipeline = mtl_retain(pso);
		}
		if (!skd_vec_push(device->ctx, mtl->programs, program)) {
			mtl_release(&program.pipeline);
			return 0;
		}
		return (RHIProgram)skd_vec_length(mtl->programs);
	}
}

static void mtl_destroy_program(RHIDevice* device, RHIProgram program) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		mtl_release(&mtl->programs[program - 1].pipeline);
	}
}

static RHIBuffer mtl_create_buffer(RHIDevice* device, RHIKind kind, const void* data,
                                   SKDLength size)
{
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		id<MTLBuffer> buf = [dev newBufferWithLength:SKD_MAX(size, 1)
		                                     options:MTLResourceStorageModeShared];
		if (!buf) {
			(void)rhi_fail(mtl, "Metal: newBufferWithLength failed");
			return 0;
		}
		if (data && size > 0) {
			skd_memory_copy(buf.contents, data, size);
		}
		MtlBuffer entry = { mtl_retain(buf), kind };
		if (!skd_vec_push(device->ctx, mtl->buffers, entry)) {
			mtl_release(&entry.buffer);
			return 0;
		}
		return (RHIBuffer)skd_vec_length(mtl->buffers);
	}
}

static void mtl_destroy_buffer(RHIDevice* device, RHIBuffer buffer) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		mtl_release(&mtl->buffers[buffer - 1].buffer);
	}
}

static SKDBool mtl_upload_buffer(RHIDevice* device, RHIBuffer buffer, const void* data,
                                 SKDLength size)
{
	MtlDevice* const mtl = (MtlDevice*)device;
	id<MTLBuffer> buf = (__bridge id<MTLBuffer>)mtl->buffers[buffer - 1].buffer;
	if (size > 0) {
		skd_memory_copy(buf.contents, data, size);
	}
	return true;
}

static SKDBool mtl_download_buffer(RHIDevice* device, RHIBuffer buffer, void* data, SKDLength size)
{
	MtlDevice* const mtl = (MtlDevice*)device;
	id<MTLBuffer> buf = (__bridge id<MTLBuffer>)mtl->buffers[buffer - 1].buffer;
	if (size > 0) {
		skd_memory_copy(data, buf.contents, size);
	}
	return true;
}

static SKDBool mtl_download_texture(RHIDevice* device, RHITexture texture, SKDUint8* rgba) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)mtl->queue;
		const MtlTexture* const made = &mtl->textures[texture - 1];
		id<MTLTexture> tex = (__bridge id<MTLTexture>)made->texture;
		const SKDLength row = (SKDLength)made->width * 4;
		const SKDLength size = row * made->height;
		id<MTLBuffer> staging = [dev newBufferWithLength:SKD_MAX(size, 1)
		                                         options:MTLResourceStorageModeShared];
		id<MTLCommandBuffer> command = [queue commandBuffer];
		id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
		if (!staging || !command || !blit) {
			return rhi_fail(mtl, "Metal: failed to prepare texture download");
		}
		[blit copyFromTexture:tex
		          sourceSlice:0
		          sourceLevel:0
		         sourceOrigin:MTLOriginMake(0, 0, 0)
		           sourceSize:MTLSizeMake(made->width, made->height, 1)
		             toBuffer:staging
		    destinationOffset:0
		destinationBytesPerRow:row
		destinationBytesPerImage:size];
		[blit endEncoding];
		if (!mtl_wait(mtl, command, "texture download")) {
			return false;
		}
		skd_memory_copy(rgba, staging.contents, size);
		return true;
	}
}

static void mtl_bind_render(MtlDevice* mtl, id<MTLRenderCommandEncoder> enc,
                            const MtlProgram* program,
                            const SKDUint32 bound[RHI_KIND_SAMPLED][RHI_BINDINGS])
{
	for (SKDUint32 i = 0; i < program->n_bindings; i++) {
		const RHIBinding binding = program->bindings[i];
		if (binding.kind == RHI_KIND_CONSTANT || binding.kind == RHI_KIND_STORAGE) {
			const SKDUint32 handle = bound[binding.kind][binding.number];
			id<MTLBuffer> buf = handle
				? (__bridge id<MTLBuffer>)mtl->buffers[handle - 1].buffer
				: nil;
			[enc setVertexBuffer:buf offset:0 atIndex:binding.slot];
			[enc setFragmentBuffer:buf offset:0 atIndex:binding.slot];
		} else if (binding.kind == RHI_KIND_IMAGE) {
			const SKDUint32 handle = bound[RHI_KIND_IMAGE][binding.number];
			id<MTLTexture> tex = handle
				? (__bridge id<MTLTexture>)mtl->textures[handle - 1].texture
				: nil;
			[enc setVertexTexture:tex atIndex:binding.slot];
			[enc setFragmentTexture:tex atIndex:binding.slot];
		} else if (binding.kind == RHI_KIND_SAMPLED) {
			const SKDUint32 handle = bound[RHI_KIND_TEXTURE][binding.number];
			id<MTLTexture> tex = handle
				? (__bridge id<MTLTexture>)mtl->textures[handle - 1].texture
				: nil;
			id<MTLSamplerState> sampler =
				(__bridge id<MTLSamplerState>)mtl->samplers[binding.filter];
			[enc setVertexTexture:tex atIndex:binding.slot];
			[enc setFragmentTexture:tex atIndex:binding.slot];
			[enc setVertexSamplerState:sampler atIndex:binding.number];
			[enc setFragmentSamplerState:sampler atIndex:binding.number];
		}
	}
}

static void mtl_bind_compute(MtlDevice* mtl, id<MTLComputeCommandEncoder> enc,
                             const MtlProgram* program,
                             const SKDUint32 bound[RHI_KIND_SAMPLED][RHI_BINDINGS])
{
	for (SKDUint32 i = 0; i < program->n_bindings; i++) {
		const RHIBinding binding = program->bindings[i];
		if (binding.kind == RHI_KIND_CONSTANT || binding.kind == RHI_KIND_STORAGE) {
			const SKDUint32 handle = bound[binding.kind][binding.number];
			id<MTLBuffer> buf = handle
				? (__bridge id<MTLBuffer>)mtl->buffers[handle - 1].buffer
				: nil;
			[enc setBuffer:buf offset:0 atIndex:binding.slot];
		} else if (binding.kind == RHI_KIND_IMAGE) {
			const SKDUint32 handle = bound[RHI_KIND_IMAGE][binding.number];
			id<MTLTexture> tex = handle
				? (__bridge id<MTLTexture>)mtl->textures[handle - 1].texture
				: nil;
			[enc setTexture:tex atIndex:binding.slot];
		} else if (binding.kind == RHI_KIND_SAMPLED) {
			const SKDUint32 handle = bound[RHI_KIND_TEXTURE][binding.number];
			id<MTLTexture> tex = handle
				? (__bridge id<MTLTexture>)mtl->textures[handle - 1].texture
				: nil;
			id<MTLSamplerState> sampler =
				(__bridge id<MTLSamplerState>)mtl->samplers[binding.filter];
			[enc setTexture:tex atIndex:binding.slot];
			[enc setSamplerState:sampler atIndex:binding.number];
		}
	}
}

static id<MTLRenderCommandEncoder> mtl_begin_render(MtlDevice* mtl, id<MTLCommandBuffer> command,
                                                    const RHIPass* pass)
{
	MTLRenderPassDescriptor* desc = [MTLRenderPassDescriptor renderPassDescriptor];
	for (SKDLength i = 0; i < pass->n_colors; i++) {
		const RHIAttachment* const att = &pass->colors[i];
		const MtlTexture* const tex = &mtl->textures[att->texture - 1];
		MTLRenderPassColorAttachmentDescriptor* color = desc.colorAttachments[i];
		color.texture = (__bridge id<MTLTexture>)tex->texture;
		color.loadAction = att->load_op == RHI_LOAD_OP_CLEAR
			? MTLLoadActionClear
			: MTLLoadActionLoad;
		color.storeAction = MTLStoreActionStore;
		color.clearColor = MTLClearColorMake(att->clear[0], att->clear[1], att->clear[2],
			att->clear[3]);
	}
	id<MTLRenderCommandEncoder> enc = [command renderCommandEncoderWithDescriptor:desc];
	const MtlTexture* const first = &mtl->textures[pass->colors[0].texture - 1];
	MTLViewport viewport = { 0.0, 0.0, (double)first->width, (double)first->height, 0.0, 1.0 };
	MTLScissorRect scissor = { 0, 0, first->width, first->height };
	[enc setViewport:viewport];
	[enc setScissorRect:scissor];
	return enc;
}

static SKDBool mtl_submit(RHIDevice* device, const RHICommand* commands, SKDLength count) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)mtl->queue;
		const SKDLength errors = device->errors;
		const MtlProgram* program = SKD_NULLPTR;
		id<MTLRenderCommandEncoder> render_enc = nil;
		id<MTLComputeCommandEncoder> compute_enc = nil;
		SKDUint32 bound[RHI_KIND_SAMPLED][RHI_BINDINGS];
		skd_memory_fill(bound, 0, sizeof bound);
		id<MTLCommandBuffer> command_buf = [queue commandBuffer];
		if (!command_buf) {
			return rhi_fail(mtl, "Metal: failed to create command buffer");
		}
		for (SKDLength i = 0; i < count; i++) {
			const RHICommand* const command = &commands[i];
			switch (command->op) {
			case RHI_OP_RENDER_PASS:
				render_enc = mtl_begin_render(mtl, command_buf, command->pass);
				break;
			case RHI_OP_COMPUTE_PASS:
				compute_enc = [command_buf computeCommandEncoder];
				break;
			case RHI_OP_END_PASS:
				if (render_enc) {
					[render_enc endEncoding];
					render_enc = nil;
				}
				if (compute_enc) {
					[compute_enc endEncoding];
					compute_enc = nil;
				}
				break;
			case RHI_OP_BIND_PROGRAM:
				program = &mtl->programs[command->a - 1];
				if (program->compute && compute_enc) {
					id<MTLComputePipelineState> pso =
						(__bridge id<MTLComputePipelineState>)program->pipeline;
					[compute_enc setComputePipelineState:pso];
				} else if (!program->compute && render_enc) {
					id<MTLRenderPipelineState> pso =
						(__bridge id<MTLRenderPipelineState>)program->pipeline;
					[render_enc setRenderPipelineState:pso];
				}
				break;
			case RHI_OP_BIND_BUFFER:
				bound[mtl->buffers[command->a - 1].kind][command->b] = command->a;
				break;
			case RHI_OP_BIND_IMAGE:
				bound[RHI_KIND_IMAGE][command->b] = command->a;
				break;
			case RHI_OP_BIND_TEXTURE:
				bound[RHI_KIND_TEXTURE][command->b] = command->a;
				break;
			case RHI_OP_DRAW:
				if (render_enc && program) {
					mtl_bind_render(mtl, render_enc, program, bound);
					[render_enc drawPrimitives:MTLPrimitiveTypeTriangle
					               vertexStart:command->b
					               vertexCount:command->a
					             instanceCount:1
					              baseInstance:command->c];
				}
				break;
			case RHI_OP_DISPATCH:
				if (compute_enc && program) {
					mtl_bind_compute(mtl, compute_enc, program, bound);
					[compute_enc dispatchThreadgroups:MTLSizeMake(command->a, command->b,
					                                              command->c)
					            threadsPerThreadgroup:MTLSizeMake(program->workgroup[0],
					                                              program->workgroup[1],
					                                              program->workgroup[2])];
				}
				break;
			default:
				break;
			}
		}
		if (render_enc) {
			[render_enc endEncoding];
		}
		if (compute_enc) {
			[compute_enc endEncoding];
		}
		return mtl_wait(mtl, command_buf, "submit") && device->errors == errors;
	}
}

static SKDBool mtl_present(RHIDevice* device) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)mtl->queue;
		const MtlTexture* const backing = &mtl->textures[device->backbuffer - 1];
		if (!mtl->view) {
			mtl->view = SDL_Metal_CreateView(device->window);
			if (!mtl->view) {
				return rhi_fail(mtl, "SDL: {}", host_string(SDL_GetError()));
			}
			CAMetalLayer* layer = (__bridge CAMetalLayer*)SDL_Metal_GetLayer(mtl->view);
			if (!layer) {
				return rhi_fail(mtl, "SDL: no CAMetalLayer for view");
			}
			layer.device = dev;
			layer.pixelFormat = MTLPixelFormatRGBA8Unorm;
			layer.framebufferOnly = NO;
			layer.drawableSize = CGSizeMake(backing->width, backing->height);
		}
		CAMetalLayer* layer = (__bridge CAMetalLayer*)SDL_Metal_GetLayer(mtl->view);
		id<CAMetalDrawable> drawable = [layer nextDrawable];
		if (!drawable) {
			return rhi_fail(mtl, "Metal: nextDrawable returned nil");
		}
		id<MTLCommandBuffer> command = [queue commandBuffer];
		id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
		if (!command || !blit) {
			return rhi_fail(mtl, "Metal: failed to create present blit");
		}
		id<MTLTexture> source = (__bridge id<MTLTexture>)backing->texture;
		id<MTLTexture> target = drawable.texture;
		const SKDUint32 w = SKD_MIN(backing->width, (SKDUint32)target.width);
		const SKDUint32 h = SKD_MIN(backing->height, (SKDUint32)target.height);
		[blit copyFromTexture:source
		          sourceSlice:0
		          sourceLevel:0
		         sourceOrigin:MTLOriginMake(0, 0, 0)
		           sourceSize:MTLSizeMake(w, h, 1)
		            toTexture:target
		     destinationSlice:0
		     destinationLevel:0
		    destinationOrigin:MTLOriginMake(0, 0, 0)];
		[blit endEncoding];
		[command presentDrawable:drawable];
		[command commit];
		return true;
	}
}

static void mtl_describe(RHIDevice* device, SKDStream* stream) {
	@autoreleasepool {
		MtlDevice* const mtl = (MtlDevice*)device;
		id<MTLDevice> dev = (__bridge id<MTLDevice>)mtl->device;
		const char* tier = "unknown";
		if ([dev supportsFamily:(MTLGPUFamily)5002]) {
			tier = "Metal 4";
		} else if ([dev supportsFamily:(MTLGPUFamily)5001]) {
			tier = "Metal 3";
		} else if ([dev supportsFamily:(MTLGPUFamily)2002]) {
			tier = "Mac2";
		} else if ([dev supportsFamily:(MTLGPUFamily)1005]) {
			tier = "Apple5";
		}
		skd_fmt(stream, "Metal, {}, {}", host_string(dev.name.UTF8String), host_string(tier));
	}
}

static SKDBool mtl_available(void) {
	@autoreleasepool {
		return MTLCreateSystemDefaultDevice() != nil;
	}
}

const RHI MTL_RHI = {
	SDL_WINDOW_METAL, 1u << RHI_LANGUAGE_AIR, sizeof(MtlDevice), SKD_ALIGNOF(MtlDevice), mtl_init,
	mtl_fini, mtl_create_program, mtl_destroy_program, mtl_create_buffer, mtl_destroy_buffer,
	mtl_create_texture, mtl_destroy_texture, mtl_upload_buffer, mtl_download_buffer,
	mtl_download_texture, mtl_submit, mtl_present, mtl_describe, mtl_available,
	{ { SKD_NULLPTR, 0 }, { SKD_NULLPTR, 0 }, SKD_STRING_INIT("macos15") }
};
