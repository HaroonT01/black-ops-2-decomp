# The Direct3D 12 renderer

The third renderer of the enhanced build, beside Direct3D 11 and Vulkan: picked in Settings > Graphics > Renderer
(docs/enhanced-build.md, "Renderers"). `tools/build_recon.py --enhanced --d3d12` builds it alone;
`tools/build_runtime.py --all-renderers` puts it in the one DLL with the others.

## What is shared

- The game's side of the renderer is the Vulkan renderer's: the `r_*` and `rb_*` files of `enhanced/gfx_vk/`, compiled
  again (`T6_EXPLICIT` is set for both, `T6_VULKAN` and `T6_D3D12` for one). So are the stores of textures, targets,
  buffers, shaders, queries and state objects, the memory allocator, and what a context has bound (`vk_bindings.cpp`).
- `enhanced/gfx_dx12/` has the rest, under the same names as the `vk_*` files' (each `vk_*.h` of an API's own part
  includes its `dx_*.h` in this build): device and swap chain, resources and uploads, command contexts, pipelines, passes and
  draws, the late latch.

Everything is chosen when compiling. No code asks which renderer it is.

## How it differs from the Vulkan renderer

- **Shaders** are the game's own bytecode, never compiled again: as it is, or rewritten so that a draw's textures and values
  are found through a number (below). `tests/d3d12/shader_probe.cpp` has Microsoft's runtime make a pipeline of every one in the
  test zones, both ways.
- **Bindings**, for a draw without a record: b0-b3 are root constant buffers. Each texture and sampler register is a table of one descriptor that
  points at the texture's own, so a draw sets only what changed and copies no descriptors.
- **Workers' lists** run between the render thread's: executing one closes the render thread's list and opens another, and
  the frame is submitted as all of them in order.
- **The late latch** turns the camera's matrices in the constant buffers, not in the shaders: a draw whose camera may
  still turn gives its vertex shader a copy, and the copies are written as the frame is submitted (`dx_latch.h`). There is
  no GPU mode.
- **Presentation** is DXGI's: flip model, tearing when v-sync is off, at most one frame waiting, real exclusive fullscreen.
- **GenerateMips** (the automatic exposure's) is a shader here (`tools/shaders/mips.hlsl`), as Direct3D 12 has none.

## Checked

- In the game under Wine with vkd3d-proton on Mesa's software Vulkan: the menus, exclusive fullscreen, and a multiplayer
  match, beside the Vulkan renderer's picture of the same.
- Microsoft's runtime (WARP): every shader of the multiplayer and Tranzit zones.

## Every texture within reach (P0234)

The counterpart of the Vulkan renderer's P0227. A draw used to be told its textures, samplers and constant buffers one by one on
the command list, so two objects with different materials could never be one command, and on the user's Intel Arc laptop the
render thread took 5-6.6 ms a frame to say it all, where Vulkan took 1.8-2.6 ms for the same picture. Now:

- `dxbc_records.cpp` rewrites each shader, when its zone loads, from shader model 4.0 to 5.1, where registers can be arrays the
  shader indexes. Every texture and sampler register is an array of the whole descriptor heap (in a register space of its own,
  as a register can be any kind of texture); cb1-cb3 are read from the **window**, a 64 KiB piece of the frame's constant
  memory. Nothing else in the shader changes: Microsoft's disassembler reads every shader of the test zones before and after,
  and with the lookups put back they are the same, instruction by instruction (`tests/d3d12/test_records.py`).
- A draw or model has a **record** in the window (`LinkRecords`, dx_pass.cpp): its cb3, and where its cb1, cb2 and table are.
  The table has the numbers of its textures and samplers. The record's number is the draw's first instance: a vertex stream
  that advances once an instance hands it to the vertex shader, so a batch of models is one instanced draw.
- The root signature of these draws has five parameters: cb0 for each stage, the window, all textures, all samplers. Between draws
  only the window's address changes, once 64 KiB are full.
- Draws with nothing recorded between them are kept back and go out as one `ExecuteIndirect` (four or more; fewer are recorded
  as they are). What separates draws is another pipeline, vertex buffer or window.

`r_dxAllResources` (kept in `t6_enhanced.cfg`): 1 the default; 0 binds everything for each draw, as before; 2 looks everything
up but records each draw by itself, to tell the two parts' gains apart. A card below resource binding tier 2 keeps the old way,
and so does a draw with a shader that can't be rewritten (none so far: cb1-cb3 indexed by a register would be one).

## Pipelines made in advance (P0236)

Direct3D 12 compiles a shader when a pipeline is made of it, which was when something was first drawn with it: 274 pipelines and
117 ms in the first frames of a match on that laptop. What each pipeline is made of is now kept in
`t6_enhanced_d3d12.pipelines` beside the DLL (`t6_enhanced_zm_...` for Zombies): the shaders by their checksums, the vertex
layout, the drawing state and the targets' formats. A thread of its own looks which of them can be made with the shaders loaded
so far and makes them, during the loading screen (`dx_warm.cpp`). A draw that needs one that isn't ready makes it itself and
waits for nothing else. The first time a map is played there is nothing to go by yet. Measured here (Wine, software
Vulkan) from the start of the game into a match on mp_la: about 560 pipelines made by draws the first time, 5 the second. The file can be deleted at any time.

## Batches of static models, and pipelines that go (P0195)

(With `r_dxAllResources 0`; otherwise a batch is one instanced draw.)

Vulkan draws a run of the same model as one instanced draw, with a variant of the vertex shader that it makes itself. The shaders
here are the game's own and read one model's constants (cb3), so a batch is one binding of everything, then for each model
its constants' address and its draw: two calls, with nothing looked up or compared between them. In a match on Aftermath about 270
batches a frame cover 1,240 models.

A pipeline is known by its shaders' and layout's ids, which are never given out twice, and not by handles or addresses, which
are. When a map unloads, the pipelines of its shaders are destroyed in one sweep of the table, once the GPU has finished every
frame that could have used them (`CollectReleasedPipelines`, B0410; Vulkan too). Leaving Aftermath destroys 175 of 311.

## Still to do

- P0234 and P0236 on a real graphics card (their gain is not measured yet), and Microsoft's debug layer over whole frames.
- Reflex, Anti-Lag 2 and XeLL on the vendors' real drivers (docs/low-latency.md; checked against stand-ins).
