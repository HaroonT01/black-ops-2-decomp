// enhanced/include/enhanced/gfx_dx12/dxbc_records.h: the game's shaders with every texture and material value in reach
// (P0234; the counterpart of SHADER_RECORDS in the Vulkan renderer's dxbc_spirv.h).
//
// The game's shader model 4 bytecode names what the draw has bound: cb1-cb3, t<n>, s<n>. This rewrites it as shader
// model 5.1, where a register can be an array that the shader indexes, so that a draw is told only one number:
//
// - The window (b3) is a 64 KiB piece of a context's constant memory. It holds the draws' records, each draw's or model's
//   cb3 and a row of links, and what the links lead to: cb1, cb2, and the table.
// - The table has a number for each register: t<n>'s place among all textures, s<n>'s among all samplers.
// - The number is the record's row in the window. It comes from a vertex stream that advances once an instance, so it is
//   the draw's first instance; the vertex shader hands it on in register 15, which no shader of the game uses.
//
// Everything else in the shader stays as it is, instruction by instruction. Freestanding: no C++ library.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace gfx {

enum : uint32_t
{
	WINDOW_BYTES = 65536,       // as much as a shader can index of a constant buffer
	WINDOW_REGISTER = 3,
	RECORD_LINKS_ROW = 12,      // of a record: LINK_*, after cb3
	TABLE_REGISTERS = 16,       // of the table: that many texture numbers, then as many samplers'
	TABLE_BYTES = TABLE_REGISTERS * 8,
	RECORD_REGISTER = 15,
	RECORD_TEXTURES = 65536,    // the arrays' sizes; register n's is in space n + 1
	RECORD_SAMPLERS = 256,
};
enum RecordLink : uint32_t { LINK_VERTEX_CB1, LINK_CB2, LINK_TABLE, LINK_PIXEL_CB1 };  // in rows of the window
#define RECORD_SEMANTIC "T6RECORD"

// The size written to `out`, or 0 with `error` naming what stands in the way (the shader is drawn with as before then).
size_t RecordShader(const void *dxbc, size_t size, void *out, size_t capacity, const char **error);
// The checksum a container has in its bytes 4 to 19.
void DxbcChecksum(const void *dxbc, size_t size, uint32_t checksum[4]);

}  // namespace gfx
