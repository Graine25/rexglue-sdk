# Graphics

The Xbox 360 GPU, Xenos, runs command buffers that the game writes into guest memory. The commands are PM4 packets: register writes, draws, copies, fences and frame swaps. The game hands them to the GPU through the ring buffer, a circular buffer in guest memory whose read and write positions are GPU registers.

The SDK's graphics system runs those commands on a host graphics API and presents the frames in the window. `App::GetGraphics()` returns it as `IGraphicsSystem`, and the `rexgpu` system library provides it. See [System Libraries](../app/modules.md#system-libraries) for what `rexgpu` requires.

## Drivers

The graphics system does not draw. A graphics driver, an `IGraphicsDriver` in a separate driver module, does the work on the host GPU. A driver for the Xenos command stream is an `IXenosGraphicsDriver`, which adds the ring buffer, the register reads and writes, and read pointer write back to `IGraphicsDriver`. With read pointer write back, the GPU copies its read position in the ring buffer to a guest address that the game chose, so the game can see how far the GPU has read.

Each driver belongs to a graphics family, the GPU command set it runs. The SDK has one family, `xenos`. A program states the family it requires in `AppSysRequirements::graphics_family`:

- `TitleApp` requires `GraphicsFamily::kXenos`, because recompiled code writes Xenos commands.
- `App` requires `GraphicsFamily::kNone` by default, and then no graphics driver starts.

The `gpu.driver` setting selects the driver. The value `any` selects `d3d12` on Windows and `vulkan` elsewhere. See [Graphics Driver Values](../appendix/binaries-and-modules.md#graphics-driver-values) for every value and [Driver Modules](../appendix/binaries-and-modules.md#driver-modules) for the modules.

The driver is selected in two steps:

1. Before the systems start, the app loads the driver module of the family and the driver name, such as `rexgpu-xenos-vulkan` for `gpu.driver = vulkan`.
2. When the graphics system starts, it creates the driver of that name from the loaded modules.

In a program that requires `xenos`, startup fails when the selection finds no driver, or finds a driver that is not a Xenos driver. [`rexglue_configure_target`](../reference/cmake.md#runtime-files) copies every built graphics driver module next to the executable, so each value of `gpu.driver` can load.

`gpu.d3d12.adapter` and `gpu.vulkan.device` choose the host GPU when the machine has more than one.

## Xenos Drivers

The Xenos drivers, for Direct3D 12, Vulkan, Metal and no GPU, derive from `XenosGraphicsDriverBase` in the static library `rexgpu-xenos-base`. The base class holds what they all share:

- The current values of the GPU registers.
- The command processor, which reads the ring buffer and runs the PM4 packets on the `GPU Commands` thread.
- The `GPU VSync` thread.
- The `gpu.xenos.*` settings.
- The shader cache.

When a game attaches, the driver starts the `GPU Commands` and `GPU VSync` threads, and when it detaches, the driver stops them. The shader cache opens at attach for the [title](../reference/glossary.md#title) ID, under `app.cache_root`, when that setting is not empty and `gpu.xenos.store_shaders` is on. See [Shader Cache](../filesystem/folders-and-storage.md#shader-cache) for its files.

### Vulkan Xenos Driver

`VulkanXenosGraphicsDriver`, selected with `gpu.driver = vulkan`, runs on Vulkan, and on macOS on MoltenVK. Its GPU code follows [xenia-edge](https://github.com/has207/xenia-edge):

- Guest shaders are translated to SPIR-V in `rexgpu-xenos-base`, and the host shaders are SPIR-V compiled at build time from the sources in `src/gpu/xenos/shaders` and `src/gpu/xenos/host/shaders` with `scripts/compile_shaders.py`.
- With `gpu.xenos.async_shader_compilation`, pipelines compile on background threads. While a vertex shader compiles, a stand in pipeline interprets its ucode, so the geometry shows (`gpu.xenos.async_shader_vs_interpreter`).
- With `gpu.xenos.shared_memory_zero_copy`, guest memory is imported as the shared memory buffer through `VK_EXT_external_memory_host`, so the GPU reads it in place. Without it, the pages that change are uploaded. With `gpu.xenos.enable_host_buffer`, a second import of guest memory receives memory export and resolve readback.
- `gpu.xenos.occlusion_query` selects how occlusion queries are answered.

The runtime commits the physical view of guest memory read write once and never protects it again, which a GPU import of it requires.

### Metal Xenos Driver

`MetalXenosGraphicsDriver`, selected with `gpu.driver = metal`, runs on Metal directly instead of through MoltenVK. It exists in macOS builds configured with `REXGLUE_GPU_METAL` (see [SDK Build Options](../reference/cmake.md#sdk-build-options)) and needs macOS 14 or later. Its GPU code follows the Metal driver of [xenia-edge](https://github.com/has207/xenia-edge), and it shares the guest shader translator, asynchronous compilation, zero-copy shared memory and occlusion queries of the Vulkan driver:

- Guest shaders are translated to SPIR-V, as for Vulkan. [spirv2air](https://github.com/xenios-jp/spirv2air), the compiler of [XeniOS](https://github.com/xenios-jp/XeniOS), compiles the SPIR-V to AIR and writes the Metal library itself, with no shader compiler at run time. It compiles the render target cache's own shaders the same way.
- A draw that must use the guest's exact shaders, such as one a strict occlusion query counts, waits for its own shader and pipeline compiles, moved to the front of the queue. Other draws skip or draw through a stand in while their shaders compile.
- Render targets are Metal textures. When a game places another render target over the same EDRAM, the driver moves the contents between them in render and compute passes.
- Tessellated draws use the tessellator of Metal. The domain shader, compiled by spirv2air, is the post-tessellation vertex function of the pipeline, and the control point indices and adaptive tessellation factors are read from the index data of the guest on the CPU.
- With `gpu.xenos.shared_memory_zero_copy`, guest memory is wrapped as the shared memory buffer without a copy, so the GPU reads it in place.
- At a swap, the front buffer goes through the gamma ramp of the game into the guest output texture, which the presenter draws into the `CAMetalLayer` of the window with the overlays.

The host shaders are Metal libraries compiled at build time from the sources in `src/gpu/xenos/shaders` and `src/gpu/xenos/host/shaders` with `scripts/compile_shaders.py --metal`.

### Null Xenos Driver

`NullXenosGraphicsDriver`, selected with `gpu.driver = null`, runs the command stream with no host GPU. It executes fences, memory writes, register writes and interrupts, and skips draws, copies and swaps. It draws nothing, even when a window is open.

The null driver runs a game's GPU commands on a machine without a usable GPU. To run without a window as well, a program sets `ui.driver = none`. A `TitleApp` needs a window, so it fails startup with that setting.

## Without a Driver

In a program that requires no graphics family, the graphics system starts no driver. If such a program launches a game, the graphics system handles the GPU register accesses of the game:

- A few registers return fixed values, and the video mode registers return the size of the current video mode. Any other register returns the last value written to it.
- After `EnableReadPointerWriteBack`, each write to the ring buffer write pointer is copied to the write back address that the game gave, as if the GPU had read every command immediately.

No PM4 packet runs. A game that waits for a fence that a PM4 packet writes waits forever.

## Presenting

A driver presents frames through two objects. The provider holds the connection to the host GPU, and the presenter shows the finished frames in the window.

- With a window, the driver creates both in `SetSurface`, when the graphics system starts. If either cannot be created, graphics fails to start.
- Without a window, the driver creates only the provider, when a game attaches.

The graphics system makes the present calls of a driver from one thread, the present thread. The ring buffer and register calls of a Xenos driver come from guest threads. The present thread runs this loop:

```mermaid
flowchart TD
    W["WaitForFrame"] --> Z{"Resize pending?"}
    Z -- yes --> R["ResizeSurface"]
    Z -- no --> B{"BeginPresent"}
    R --> B
    B -- true --> O["Draw overlays"]
    B -- false --> S["Sleep 5 ms"] --> W
    O --> E["EndPresent"]
    E --> L{"Frame limit?"}
    L -- yes --> T["Sleep to next present"] --> W
    L -- no --> W
```

`BeginPresent` returns false while the window is minimized or the surface is lost, and the loop then waits 5 ms before it tries again. The overlays are the UI system's debug, settings, achievements and console windows, which it draws on top of the frame. `gpu.frame_limit` sets the most presents per second, and 0 means no limit.

`gpu.xenos.present_aspect` sets the aspect ratio of the presented image in place of the one of the video mode, such as `16:9`. The Xenos presenter reads it with each swap, so a change applies on the next frame.

`IGraphicsSystem::GetFrameStats` returns `frame_time_ms` and `fps` over the last second, and `frame_count` since launch. A program that presents with its own renderer instead of a driver calls `IGraphicsSystem::ReportFrame` once per present, so these counts stay correct.

## MMIO Block

Recompiled code reaches the GPU registers through the MMIO block at `0x7FC80000`. `TitleRuntime::Launch` attaches the block, as `MMIOBlock::kGPU`, after the graphics system accepts the game. The block passes each access to the graphics system, which passes it to the driver. See [MMIO Blocks](../runtime/memory.md#mmio-blocks).

## Threads

| Thread | Started by | Runs |
|---|---|---|
| Present thread | `IGraphicsSystem` | The present calls and the overlays. |
| `GPU Commands` | A Xenos driver when a game attaches | The PM4 command stream. |
| `GPU VSync` | A Xenos driver when a game attaches | A vblank at `gpu.vblank_rate`, or at the refresh rate of the video mode when that is 0, or every millisecond when `gpu.vsync` is off. It can call into the game. |

The `GPU VSync` thread calls into the game because the game registers a graphics interrupt callback that runs at each vblank. See [Driver Context](driver-context.md#host-threads) for how a driver thread raises it, and [Startup Order](../app/app-lifecycle.md#startup-order) for when the graphics system starts.

## Xenos Helpers

The public Xenos headers help a title-specific renderer interpret guest textures and draw state before mapping them to host graphics resources.

| API reference | Use in a title-specific renderer |
| --- | --- |
| [Texture layout and tiling](https://docs.rexglue.com/api/texture_8h.html) | Use `rex::xenos::GuestTextureLayout`, `GetGuestTextureLayout`, and `GetPackedMipOffset` to locate texture data. Use `GetTiledOffset2D` or `GetTiledOffset3D` to read tiled blocks and `CopySwapBlock` to convert their byte order. |
| [Fetch constants](https://docs.rexglue.com/api/fetch_8h.html) | Read `rex::xenos::TextureFetch` for the guest texture descriptor and sampler fields such as filtering, clamping, and border color. |
| [GPU formats](https://docs.rexglue.com/api/format_8h.html) | Map `TextureFormat` and render target formats to host equivalents. `rex::xenos::FormatInfo` provides texture block dimensions and size. |
| [Draw state](https://docs.rexglue.com/api/state_8h.html) | Translate Primitive Types, blend factors and operations, depth comparisons, and stencil operations to host draw state. |
