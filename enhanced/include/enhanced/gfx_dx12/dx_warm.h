// enhanced/include/enhanced/gfx_dx12/dx_warm.h: pipelines made before something is drawn with them (P0236).
//
// Direct3D 12 compiles a shader when a pipeline is made of it, and what pipelines a map needs is only known as it is drawn:
// the first frames of a match, and the first look at anything new, wait for the compiler. So what every pipeline was made
// of is kept in a file beside the game's DLL, and a thread of its own makes them again as soon as a map's zones have loaded
// their shaders, which is during the loading screen. A pipeline it hasn't got to yet is made by the draw, as before.
#pragma once
#ifdef T6_D3D12
#include "enhanced/gfx_dx12/dx_pipeline.h"

namespace gfx {

struct ShaderStore;
struct PipelineWarmer;

// Null without the memory or the thread: nothing is made in advance then.
PipelineWarmer *StartPipelineWarmer(const PipelineLayout *layout, ShaderStore *shaders);
// Stops the thread, writes the file and lets the pipelines go.
void StopPipelineWarmer(PipelineWarmer *warmer);
// The pipeline for a description that is new to the table: the one made in advance, or null (the caller makes it, and the
// description is kept for the next time).
ID3D12PipelineState *TakeWarmPipeline(PipelineWarmer *warmer, const PipelineDesc *desc, const ShaderCode *vertex, const ShaderCode *pixel,
                                      const VertexLayout *layout);

// (dx_pipeline.cpp)
bool CreatePipeline(const PipelineLayout *root, const PipelineDesc *desc, const ShaderCode *vertex, const ShaderCode *pixel,
                    const VertexLayout *layout, ID3D12PipelineState **pipeline);

}  // namespace gfx
#endif  // T6_D3D12
