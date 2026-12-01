#include <SDL3/SDL.h>
#include <assert.h>
#include <stddef.h>  // offsetof
#include "renderer.h"
#include "atlas.inl"
#include "shaders_compiled.h"

#define BUFFER_SIZE 16384
#define QUAD_VERT_NUM (4) // amout of verticies for a quad
#define QUAD_IDX_NUM  (6) // amout of indicies for a quad

// https://stackoverflow.com/questions/4415524/common-array-length-macro-for-c
#define COUNT_OF(x) ((sizeof(x)/sizeof(0[x])) / ((size_t)(!(sizeof(x) % sizeof(0[x])))))

typedef struct {
    float x, y; // position
    float u, v; // tex_coord
    uint8_t r, g, b, a; // color
} Vertex;


// cpu batch buffers
static Vertex   vert_buf[BUFFER_SIZE * QUAD_VERT_NUM];
static uint16_t index_buf[BUFFER_SIZE * QUAD_IDX_NUM];
static int buf_idx;

// window
static int width  = 800;
static int height = 600;
static SDL_Rect current_scissor = {0};

// renderer persistant state
static SDL_Window *global_window = NULL;
static SDL_GPUDevice *global_device = NULL;
static SDL_GPUGraphicsPipeline *pipeline = NULL;
static SDL_GPUTexture *atlas_tex = NULL;
static SDL_GPUSampler *sampler   = NULL;
static SDL_GPUTransferBuffer *gpu_transferbuffer = NULL;
static SDL_GPUBuffer *gpu_index_buf = NULL;
static SDL_GPUBuffer *gpu_vert_buf = NULL;

// per frame
static SDL_GPUCommandBuffer *cmd_buf = NULL;
static SDL_GPUTexture *swapchain_tex = NULL;
static SDL_GPURenderPass *render_pass = NULL;



// SHADER FUN

typedef struct ShaderBytecode {
    const uint8_t *code;
    size_t size;
} ShaderBytecode;

typedef struct EmbeddedShader {
    const char *name;
    SDL_GPUShaderStage stage;
    ShaderBytecode spirv;
    ShaderBytecode msl;
    ShaderBytecode dxil;
} EmbeddedShader;

#define BYTECODE(arr) { (arr), sizeof(arr) }

static const EmbeddedShader embedded_shaders[2] = {
    {
        .name  = "vert",
        .stage = SDL_GPU_SHADERSTAGE_VERTEX,
        .spirv = BYTECODE(ui_vert_spirv),
        .msl   = BYTECODE(ui_vert_msl),
        .dxil  = BYTECODE(ui_vert_dxil),
    },
    {
        .name  = "frag",
        .stage = SDL_GPU_SHADERSTAGE_FRAGMENT,
        .spirv = BYTECODE(ui_frag_spirv),
        .msl   = BYTECODE(ui_frag_msl),
        .dxil  = BYTECODE(ui_frag_dxil),
    },
};

#undef BYTECODE

static SDL_GPUShader *LoadShader(
    SDL_GPUDevice *device,
    const char *shaderName,
    Uint32 samplerCount,
    Uint32 uniformBufferCount,
    Uint32 storageBufferCount,
    Uint32 storageTextureCount
) {
    const EmbeddedShader *entry = NULL;
    size_t count = COUNT_OF(embedded_shaders);
    for (size_t i = 0; i < count; i++) {
        if (SDL_strcmp(embedded_shaders[i].name, shaderName) == 0) {
            entry = &embedded_shaders[i];
            break;
        }
    }

    if (!entry) {
        SDL_Log("Unknown embedded shader: '%s'", shaderName);
        return NULL;
    }

    // pick bytecode matching active gpu backend
    SDL_GPUShaderFormat backendFormats = SDL_GetGPUShaderFormats(device);
    SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
    ShaderBytecode bytecode = {0};
    const char *entrypoint = "main";

    if (backendFormats & SDL_GPU_SHADERFORMAT_SPIRV) {
        format = SDL_GPU_SHADERFORMAT_SPIRV;
        bytecode = entry->spirv;
    } else if (backendFormats & SDL_GPU_SHADERFORMAT_MSL) {
        format = SDL_GPU_SHADERFORMAT_MSL;
        bytecode = entry->msl;
        entrypoint = "main0";
    } else if (backendFormats & SDL_GPU_SHADERFORMAT_DXIL) {
        format = SDL_GPU_SHADERFORMAT_DXIL;
        bytecode = entry->dxil;
    } else {
        SDL_Log("Unrecognized backend shader format!");
        return NULL;
    }

    SDL_GPUShaderCreateInfo shaderInfo = {
        .code                 = bytecode.code,
        .code_size            = bytecode.size,
        .entrypoint           = entrypoint,
        .format               = format,
        .stage                = entry->stage,
        .num_samplers         = samplerCount,
        .num_uniform_buffers  = uniformBufferCount,
        .num_storage_buffers  = storageBufferCount,
        .num_storage_textures = storageTextureCount,
    };

    SDL_GPUShader *shader = SDL_CreateGPUShader(device, &shaderInfo);
    if (!shader) {
        SDL_Log("Failed to create shader '%s': %s", shaderName, SDL_GetError());
        return NULL;
    }

    return shader;
}

// END SHADER FUN


int r_init(void) {
    SDL_Log("SDL version: %d", SDL_VERSION);

    // basics
    SDL_GPUDevice *device = SDL_CreateGPUDevice(
        SDL_GPU_SHADERFORMAT_SPIRV |   // Vulkan    
        SDL_GPU_SHADERFORMAT_DXIL  |   // D3D12     
        SDL_GPU_SHADERFORMAT_MSL,      // Metal     
        true,                          // debug on  
        NULL                           // no backend preference 
    );
    if (!device) {
        SDL_Log("Failed to create GPU device: %s", SDL_GetError());
        return 0;
    }

    SDL_Log("GPU backend: %s", SDL_GetGPUDeviceDriver(device));

    int sdl_ver = SDL_GetVersion();
    char title[128];
    SDL_snprintf(
        title,
        sizeof(title),
        "microui %s | SDL %d.%d.%d | %s",
        MU_VERSION,
        SDL_VERSIONNUM_MAJOR(sdl_ver),
        SDL_VERSIONNUM_MINOR(sdl_ver),
        SDL_VERSIONNUM_MICRO(sdl_ver),
        SDL_GetGPUDeviceDriver(device)
    );

    SDL_WindowFlags window_flags = 0;
    SDL_Window *window = SDL_CreateWindow(
        title,
        width,
        height,
        window_flags
    );
    if (!window) {
        SDL_Log("Failed to create window: %s", SDL_GetError());
        SDL_DestroyGPUDevice(device);
        return 0;
    }

    if (!SDL_ClaimWindowForGPUDevice(device, window)) {
        SDL_Log("Failed to claim window: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_DestroyGPUDevice(device);
        return 0;
    }

    if (SDL_WindowSupportsGPUSwapchainComposition(device, window, 
        SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR)) {
        SDL_SetGPUSwapchainParameters(
            device, window,
            SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR,
            SDL_GPU_PRESENTMODE_VSYNC);
    }


    // resources

    // create font atlas texture
    SDL_GPUTextureCreateInfo tex_info = {
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
        .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
        .width = ATLAS_WIDTH,
        .height = ATLAS_HEIGHT,
        .layer_count_or_depth = 1,
        .num_levels = 1,
    };
    atlas_tex = SDL_CreateGPUTexture(device, &tex_info);

    // expand 1-byte alpha atlas into rgba8 and upload via one-off copy pass
    uint32_t atlas_bytes = ATLAS_WIDTH * ATLAS_HEIGHT * 4;
    SDL_GPUTransferBuffer *tex_tbuf = SDL_CreateGPUTransferBuffer(device, &(SDL_GPUTransferBufferCreateInfo){
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size = atlas_bytes,
    });
    uint8_t *pixels = SDL_MapGPUTransferBuffer(device, tex_tbuf, false);

    // expand 1-byte alpha mask from atlas.inl into white rgba8 pixels so shader can tint via vertex color
    const int bytes_per_pixel = 4;
    for (int i = 0; i < ATLAS_WIDTH * ATLAS_HEIGHT; i++) {
        pixels[i * bytes_per_pixel + 0] = 255;
        pixels[i * bytes_per_pixel + 1] = 255;
        pixels[i * bytes_per_pixel + 2] = 255;
        pixels[i * bytes_per_pixel + 3] = atlas_texture[i];
    }
    SDL_UnmapGPUTransferBuffer(device, tex_tbuf);

    SDL_GPUCommandBuffer *init_cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(init_cmd);
    SDL_UploadToGPUTexture(copy_pass,
        &(SDL_GPUTextureTransferInfo){ .transfer_buffer = tex_tbuf },
        &(SDL_GPUTextureRegion){ .texture = atlas_tex, .w = ATLAS_WIDTH, .h = ATLAS_HEIGHT, .d = 1 },
        false);
    SDL_EndGPUCopyPass(copy_pass);
    SDL_SubmitGPUCommandBuffer(init_cmd);
    SDL_ReleaseGPUTransferBuffer(device, tex_tbuf);

    // crisp pixel-art sampler for ui text and icons
    sampler = SDL_CreateGPUSampler(device, &(SDL_GPUSamplerCreateInfo){
        .min_filter = SDL_GPU_FILTER_NEAREST,
        .mag_filter = SDL_GPU_FILTER_NEAREST,
        .mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST,
    });


    // graphics pipeline with alpha blending
    SDL_GPUShader *vert_shader = LoadShader(device, "vert", 0, 1, 0, 0);
    if (!vert_shader) { SDL_Log("Failed to load vertex shader: %s", SDL_GetError()); return 0;}
    SDL_GPUShader *frag_shader = LoadShader(device, "frag", 1, 0, 0, 0);
    if (!frag_shader) { SDL_Log("Failed to load fragment shader: %s", SDL_GetError()); return 0;}

    SDL_GPUColorTargetDescription target_desc = {
        .format = SDL_GetGPUSwapchainTextureFormat(device, window),
        .blend_state = {
            .enable_blend = true,
            .src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
            .dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
            .color_blend_op = SDL_GPU_BLENDOP_ADD,
            .src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
            .dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
            .alpha_blend_op = SDL_GPU_BLENDOP_ADD,
        },
    };

    SDL_GPUVertexAttribute attributes[3] = {
        { .location = 0, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,      .offset = offsetof(Vertex, x) },
        { .location = 1, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,      .offset = offsetof(Vertex, u) },
        { .location = 2, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, .offset = offsetof(Vertex, r) },
    };

    SDL_GPUVertexBufferDescription vbuf_desc = {
        .slot = 0,
        .pitch = sizeof(Vertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
    };

    SDL_GPUGraphicsPipelineCreateInfo pipe_info = {
        .vertex_shader = vert_shader,
        .fragment_shader = frag_shader,
        .vertex_input_state = {
            .vertex_buffer_descriptions = &vbuf_desc,
            .num_vertex_buffers = 1,
            .vertex_attributes = attributes,
            .num_vertex_attributes = COUNT_OF(attributes),
        },
        .primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST,
        .target_info = {
            .color_target_descriptions = &target_desc,
            .num_color_targets = 1,
        },
    };


    pipeline = SDL_CreateGPUGraphicsPipeline(device, &pipe_info);
    SDL_ReleaseGPUShader(device, vert_shader);
    SDL_ReleaseGPUShader(device, frag_shader);
    if (!pipeline) {
        SDL_Log("Failed to create graphics pipeline: %s", SDL_GetError());
        return 0;
    }

    // buffers
    SDL_GPUTransferBufferCreateInfo tbuff_config = {
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size = sizeof(vert_buf) + sizeof(index_buf),
    };
    SDL_GPUTransferBuffer *tbuffer = SDL_CreateGPUTransferBuffer(device, &tbuff_config);
    if (!tbuffer) {
        SDL_Log("Failed create transfer buffeer: %s", SDL_GetError());
        return 0;
    }

    SDL_GPUBufferCreateInfo vb_info = {0};
    vb_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb_info.size  = sizeof(vert_buf);
    SDL_GPUBuffer *vertex_buffer = SDL_CreateGPUBuffer(device, &vb_info);
    if (!vertex_buffer) { SDL_Log("Failed create index buffeer: %s", SDL_GetError()); return 0; }
    
    SDL_GPUBufferCreateInfo ib_info = {0};
    ib_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    ib_info.size  = sizeof(index_buf);
    SDL_GPUBuffer *index_buffer = SDL_CreateGPUBuffer(device, &ib_info);
    if (!index_buffer) { SDL_Log("Failed create index buffeer: %s", SDL_GetError()); return 0; }

    global_window = window;
    global_device = device;
    gpu_transferbuffer = tbuffer;
    gpu_index_buf = index_buffer;
    gpu_vert_buf = vertex_buffer;


    return 1; // ok
}

SDL_Window *r_get_window(void) {
    return global_window;
}



static void flush(void) {
    if (buf_idx == 0) { return; }

    // end active render pass before uploading
    // sdl_gpu forbids copy passes inside an active render pass
    if (render_pass) {
        SDL_EndGPURenderPass(render_pass);
        render_pass = NULL;
    }

    uint32_t vert_bytes  = buf_idx * QUAD_VERT_NUM * sizeof(Vertex);
    uint32_t index_bytes = buf_idx * QUAD_IDX_NUM  * sizeof(uint16_t);

    // stage vertices and indices into transfer buffer 
    // (cycle = true prevents overwriting in-flight batches)
    uint8_t *dst = SDL_MapGPUTransferBuffer(global_device, gpu_transferbuffer, true);
    memcpy(dst             , vert_buf,  vert_bytes);  
    memcpy(dst + vert_bytes, index_buf, index_bytes); 
    SDL_UnmapGPUTransferBuffer(global_device, gpu_transferbuffer);

    // upload staged batch to gpu vertex and index buffers
    SDL_GPUCopyPass *copy_pass = SDL_BeginGPUCopyPass(cmd_buf);
    SDL_UploadToGPUBuffer(copy_pass, &(SDL_GPUTransferBufferLocation){ gpu_transferbuffer,          0 }, &(SDL_GPUBufferRegion){ gpu_vert_buf,  0, vert_bytes },  true);
    SDL_UploadToGPUBuffer(copy_pass, &(SDL_GPUTransferBufferLocation){ gpu_transferbuffer, vert_bytes }, &(SDL_GPUBufferRegion){ gpu_index_buf, 0, index_bytes }, true);
    SDL_EndGPUCopyPass(copy_pass);

    // resume render pass without clearing previous quads
    SDL_GPUColorTargetInfo color_target = {
        .texture = swapchain_tex,
        .load_op = SDL_GPU_LOADOP_LOAD,
        .store_op = SDL_GPU_STOREOP_STORE
    };
    render_pass = SDL_BeginGPURenderPass(cmd_buf, &color_target, 1, NULL);

    // BIND
    SDL_BindGPUGraphicsPipeline(render_pass, pipeline);

    SDL_GPUBufferBinding vbindings[1] = {
        { .buffer = gpu_vert_buf,  .offset = 0 },
    };
    SDL_BindGPUVertexBuffers(render_pass, 0, vbindings, COUNT_OF(vbindings));
    SDL_BindGPUIndexBuffer(render_pass, &(SDL_GPUBufferBinding){ .buffer = gpu_index_buf }, SDL_GPU_INDEXELEMENTSIZE_16BIT);
    SDL_BindGPUFragmentSamplers(render_pass, 0, &(SDL_GPUTextureSamplerBinding){ .texture = atlas_tex, .sampler = sampler }, 1);
    SDL_SetGPUScissor(render_pass, &current_scissor);

    // pixel coords to ndc
    float ortho[4*4] = {
        2.0f / width,  0.0f,           0.0f, 0.0f,
        0.0f,         -2.0f / height,  0.0f, 0.0f,
        0.0f,          0.0f,           1.0f, 0.0f,
       -1.0f,          1.0f,           0.0f, 1.0f
    };
    SDL_PushGPUVertexUniformData(cmd_buf, 0, ortho, sizeof(ortho));

    SDL_DrawGPUIndexedPrimitives(render_pass, buf_idx * QUAD_IDX_NUM, 1, 0, 0, 0);

    buf_idx = 0;
}


static void push_quad(mu_Rect dst, mu_Rect src, mu_Color color) {
  if (buf_idx == BUFFER_SIZE) { flush(); }

  int vert_idx  = buf_idx * QUAD_VERT_NUM;
  int index_idx = buf_idx * QUAD_IDX_NUM;

  buf_idx++;

  float x = src.x / (float) ATLAS_WIDTH;
  float y = src.y / (float) ATLAS_HEIGHT;
  float w = src.w / (float) ATLAS_WIDTH;
  float h = src.h / (float) ATLAS_HEIGHT;

  vert_buf[vert_idx + 0] = (Vertex){ dst.x,         dst.y,         x,     y,     color.r, color.g, color.b, color.a };
  vert_buf[vert_idx + 1] = (Vertex){ dst.x + dst.w, dst.y,         x + w, y,     color.r, color.g, color.b, color.a };
  vert_buf[vert_idx + 2] = (Vertex){ dst.x,         dst.y + dst.h, x,     y + h, color.r, color.g, color.b, color.a };
  vert_buf[vert_idx + 3] = (Vertex){ dst.x + dst.w, dst.y + dst.h, x + w, y + h, color.r, color.g, color.b, color.a };

  index_buf[index_idx + 0] = vert_idx + 0;
  index_buf[index_idx + 1] = vert_idx + 1;
  index_buf[index_idx + 2] = vert_idx + 2;
  index_buf[index_idx + 3] = vert_idx + 2;
  index_buf[index_idx + 4] = vert_idx + 3;
  index_buf[index_idx + 5] = vert_idx + 1;
}


void r_draw_rect(mu_Rect rect, mu_Color color) {
  push_quad(rect, atlas[ATLAS_WHITE], color);
}


void r_draw_text(const char *text, mu_Vec2 pos, mu_Color color) {
  mu_Rect dst = { pos.x, pos.y, 0, 0 };
  for (const char *p = text; *p; p++) {
    if ((*p & 0xc0) == 0x80) { continue; }
    int chr = mu_min((unsigned char) *p, 127);
    mu_Rect src = atlas[ATLAS_FONT + chr];
    dst.w = src.w;
    dst.h = src.h;
    push_quad(dst, src, color);
    dst.x += dst.w;
  }
}


void r_draw_icon(int id, mu_Rect rect, mu_Color color) {
  mu_Rect src = atlas[id];
  int x = rect.x + (rect.w - src.w) / 2;
  int y = rect.y + (rect.h - src.h) / 2;
  push_quad(mu_rect(x, y, src.w, src.h), src, color);
}


int r_get_text_width(const char *text, int len) {
  int res = 0;
  for (const char *p = text; *p && len--; p++) {
    if ((*p & 0xc0) == 0x80) { continue; }
    int chr = mu_min((unsigned char) *p, 127);
    res += atlas[ATLAS_FONT + chr].w;
  }
  return res;
}


int r_get_text_height(void) {
  return 18;
}


void r_set_clip_rect(mu_Rect rect) {
  flush();

  // sdl_gpu asserts if scissor exceeds swapchain bounds 
  int x1 = mu_max(0, rect.x);
  int y1 = mu_max(0, rect.y);
  int x2 = mu_min(width,  rect.x + rect.w);
  int y2 = mu_min(height, rect.y + rect.h);

  current_scissor = (SDL_Rect){
    .x = x1,
    .y = y1,
    .w = mu_max(0, x2 - x1),
    .h = mu_max(0, y2 - y1),
  };
}


void r_clear(mu_Color clr) {
  flush();

  current_scissor = (SDL_Rect){ 0, 0, width, height };

  cmd_buf = SDL_AcquireGPUCommandBuffer(global_device);
  if (!cmd_buf) {
    SDL_Log("Failed to acquire command buffer: %s", SDL_GetError());
    return;
  }

    uint32_t w;
    uint32_t h;
  if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd_buf, global_window, &swapchain_tex, &w, &h)) {
    SDL_Log("Failed to acquire swapchain texture: %s", SDL_GetError());
    SDL_CancelGPUCommandBuffer(cmd_buf);
    cmd_buf = NULL;
    return;
  }

  if (!swapchain_tex || !w || !h) { // on minimize
    SDL_CancelGPUCommandBuffer(cmd_buf);
    cmd_buf = NULL;
    return;
  }

  width = (int)w; 
  height = (int)h;

  // clear swapchain by starting the initial render pass with loadop_clear
  SDL_GPUColorTargetInfo color_target = {0};
  color_target.texture = swapchain_tex;
  color_target.clear_color = (SDL_FColor){
    clr.r / 255.0f,
    clr.g / 255.0f,
    clr.b / 255.0f,
    clr.a / 255.0f
  };
  color_target.load_op = SDL_GPU_LOADOP_CLEAR;
  color_target.store_op = SDL_GPU_STOREOP_STORE;

  render_pass = SDL_BeginGPURenderPass(cmd_buf, &color_target, 1, NULL);
  // need to end it right away for a clear?

}


void r_present(void) {
  flush();

  if (render_pass) {
    SDL_EndGPURenderPass(render_pass);
    render_pass = NULL;
  }

  if (cmd_buf) {
    SDL_SubmitGPUCommandBuffer(cmd_buf);
    cmd_buf = NULL;
    swapchain_tex = NULL;
  }
}
