# Animated models on the graphics card (P0223)

The original moves every vertex of every animated model on the CPU, each frame: the engine's workers work out where the
bones are and then bend each surface (`R_SkinXSurfaceRigid`, `R_SkinXSurfaceWeightSse`) into the frame's skinned vertex
cache, which the render thread uploads and all the draws read. In the Vulkan and Direct3D 12 renderers a compute shader
fills that cache instead. `r_gpuSkinning 0` gives the work back to the CPU at any time. The Direct3D 11 renderer is as it was.

## How a frame goes

1. The workers run `R_SkinXModelCmd` (`enhanced/gfx_vk/r_model_skin.cpp`) as before. They compose the bones with the
   engine's own functions, copy them for the GPU (12 floats each) and add a job for each surface: which vertices, which
   bones, where in the cache.
2. The render thread records the jobs ahead of the frame's draws (`vk_skin.cpp`, `RecordSkinning`): a dispatch each, with
   one barrier before them and one after.
3. The draws read the cache where they always did. Nothing after it knows the difference, so shadows, the depth prepass
   and the scene all use the same vertices.

A surface's vertices in their base pose, with their bones and weights, are uploaded once, the first time the surface is
bent: 44 bytes a vertex, in pages of 4 MiB. When a zone unloads a model its room is given back, and a page is used again
once no frame can still read it.

There are two caches, for the two frames the engine has in the making, so the last frame's vertices are still there: what
motion vectors will need.

## What the CPU still bends

- Surfaces with tension data (`XSurfaceVertexInfo::tensionData`: how much a face's skin is stretched, for its wrinkles)
  while `r_tension_enable` is on. It is worked out from the surface's triangles after bending.
- Everything, on a device whose graphics queue runs no compute shaders, and with `r_gpuSkinning 0`.
- What finds no room for its job, bones or vertices.

These go into the engine's own copy of the cache, and those parts of it are copied into the buffer before the jobs run.

## The same vertices

The shader (`tools/shaders/model_skin.comp`, and `model_skin.hlsl` for Direct3D 12) does the original's operations in the
original's order, so its vertices are the same to the last bit, and models that are drawn over each other still agree:

- `tests/enhanced/test_model_skin.py`: the game's own function against a reference in C++, and the replaced function
  against the game's.
- `tests/vulkan/test_device.py`: the shader through the renderer's code against that reference, 426,210 vertices.
- `tests/d3d12/model_skin.cpp`: the Direct3D 12 shader on Microsoft's own Direct3D 12.
- In a match on mp_la, each surface bent both ways: 258,980 vertices, none different.

## What it saves

In a match on mp_la, seen by one player with nobody else there (about 4,200 vertices a frame), on the two-core test machine:
3.7 ms a frame of the workers' and the main thread's time with `r_gpuSkinning 0`, 0.02 ms with it. More players and zombies
cost the CPU more in proportion. What it costs a real graphics card is the `models` part of `com_frameTiming 1`.
