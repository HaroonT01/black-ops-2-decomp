// enhanced/gfx_dx12/dxbc_records.cpp: shader model 4 bytecode to 5.1 with records (dxbc_records.h).
//
// The formats are d3d10TokenizedProgramFormat.hpp's and d3d12TokenizedProgramFormat.hpp's (Windows SDK). tests/d3d12/
// test_records.py has Microsoft's disassembler read every shader of the test zones after this, and compares.
#if defined(T6_D3D12) || defined(T6_HOST_TEST)
#include "enhanced/gfx_dx12/dxbc_records.h"

#include <string.h>

namespace gfx {
namespace {

enum Opcode : uint32_t
{
	OP_CUSTOM_DATA = 53,
	OP_MOV = 54,
	OP_DCL_RESOURCE = 88,
	OP_DCL_CONSTANTS = 89,
	OP_DCL_SAMPLER = 90,
	OP_DCL_INPUT = 95,
	OP_DCL_INPUT_PS = 98,
	OP_DCL_OUTPUT = 101,
	OP_DCL_TEMPS = 104,
	OP_DCL_GLOBAL_FLAGS = 106,
};
enum OperandType : uint32_t { OPERAND_INPUT = 1, OPERAND_OUTPUT = 2, OPERAND_IMMEDIATE = 4, OPERAND_IMMEDIATE64 = 5, OPERAND_SAMPLER = 6, OPERAND_RESOURCE = 7, OPERAND_CONSTANTS = 8 };
enum : uint32_t { INDEX_IMMEDIATE = 0, INDEX_RELATIVE = 2, INDEX_RELATIVE_PLUS = 3 };
enum : uint32_t { EXTENDED = 0x80000000u, NON_UNIFORM = 0x00020001u };
// operands whole: r<n>.<c> read alone; r<n>, its four written; the window
enum : uint32_t { READ_ONE = 0x0010000A, WRITE_ALL = 0x001000F2, WINDOW_ALL = 0x30308E46 };

uint32_t Read32(const uint8_t *p)
{
	uint32_t value;
	memcpy(&value, p, sizeof(value));
	return value;
}

struct Writer
{
	uint8_t *out;
	size_t size, capacity;
	bool full;

	void Bytes(const void *data, size_t count)
	{
		full = full || count > capacity - size;
		if (full)
			return;
		memcpy(out + size, data, count);
		size += count;
	}
	void Word(uint32_t value) { Bytes(&value, 4); }
	void Set(size_t at, uint32_t value)
	{
		if (!full)
			memcpy(out + at, &value, 4);
	}
};

struct Rewriter
{
	const uint8_t *code;
	uint32_t words;
	Writer *w;
	const char *error;
	bool vertex;
	uint32_t temps;                  // the shader's own, after which come this one's
	uint32_t record, links, table;   // registers: the record's row; its links; the table's rows, textures' and samplers' that are read
	uint32_t textures, samplers;     // bit n: t<n>, s<n> is declared
	bool cb[4];

	uint32_t Token(uint32_t at) const { return Read32(code + at * 4); }
	uint32_t Fail(const char *why)
	{
		if (error == nullptr)
			error = why;
		return 0;
	}

	uint32_t RowRegister(uint32_t row) const  // the temporary with the table's row
	{
		const uint32_t rows = Rows();
		return table + static_cast<uint32_t>(__builtin_popcount(rows & ((1u << row) - 1)));
	}
	uint32_t Rows() const
	{
		uint32_t rows = 0;
		for (uint32_t i = 0; i < TABLE_REGISTERS; ++i)
			rows |= (textures >> i & 1) << (i / 4) | (samplers >> i & 1) << (4 + i / 4);
		return rows;
	}
	bool ReadsRecord() const { return cb[1] || cb[2] || cb[3] || textures != 0 || samplers != 0; }

	// mov r<to>, window[r<from>.<component> + row]
	void LoadRow(uint32_t to, uint32_t from, uint32_t component, uint32_t row)
	{
		const uint32_t tokens[] = {OP_MOV, WRITE_ALL, to, WINDOW_ALL, 1, WINDOW_REGISTER, row, READ_ONE | component << 4, from};
		w->Word((sizeof(tokens) / 4) << 24 | OP_MOV);
		w->Bytes(tokens + 1, sizeof(tokens) - 4);
	}

	// One operand from `at`, written as the new shader has it. Where the next one starts, 0 on failure.
	uint32_t Operand(uint32_t at, uint32_t end, uint32_t depth)
	{
		if (at >= end || depth > 3)
			return Fail("an operand runs past its instruction");
		const uint32_t token = Token(at++), type = token >> 12 & 0xFF, dimension = token >> 20 & 3;
		uint32_t modifier = 0;
		if (token & EXTENDED)
		{
			if (at >= end)
				return Fail("an operand runs past its instruction");
			modifier = Token(at++);
			if (modifier & EXTENDED)
				return Fail("an operand is extended twice");
		}
		const auto head = [&](uint32_t value) {
			w->Word(value);
			if (token & EXTENDED)
				w->Word(modifier);
		};
		if (type == OPERAND_IMMEDIATE)
		{
			const uint32_t count = (token & 3) == 2 ? 4 : 1;
			if (count > end - at)
				return Fail("an operand runs past its instruction");
			head(token);
			w->Bytes(code + at * 4, count * 4);
			return at + count;
		}
		if (type == OPERAND_IMMEDIATE64)
			return Fail("a 64-bit value");
		if (type == OPERAND_CONSTANTS || type == OPERAND_RESOURCE || type == OPERAND_SAMPLER)
		{
			const uint32_t indices = type == OPERAND_CONSTANTS ? 2 : 1;
			if (indices > end - at)
				return Fail("an operand runs past its instruction");
			const uint32_t reg = Token(at), kept = token & ~(EXTENDED | 0x7FF00000u), rowKind = token >> 25 & 7;
			if (type == OPERAND_CONSTANTS && dimension == 2 && (token >> 22 & 7) == INDEX_IMMEDIATE && reg == 0 &&
			    (rowKind == INDEX_RELATIVE || rowKind == INDEX_RELATIVE_PLUS))
			{
				// cb0 is bound as it was, whichever row is asked for
				head((token & EXTENDED) | kept | 3u << 20 | rowKind << 28);
				w->Word(0);
				w->Word(0);
				++at;
				if (rowKind == INDEX_RELATIVE_PLUS)
					w->Word(Token(at++));
				return Operand(at, end, depth + 1);
			}
			if (dimension != indices || (token >> 22 & 0x3F) != 0)
				return Fail("a constant buffer or texture indexed by a register");
			if (type == OPERAND_CONSTANTS)
			{
				const uint32_t row = Token(at + 1), extended = token & EXTENDED;
				if (reg == 0)
				{
					head(extended | kept | 3u << 20);
					w->Word(0);
					w->Word(0);
					w->Word(row);
					return at + 2;
				}
				if (reg > 3 || !cb[reg])
					return Fail("a constant buffer that was not declared");
				head(extended | kept | 3u << 20 | INDEX_RELATIVE_PLUS << 28);
				w->Word(1);
				w->Word(WINDOW_REGISTER);
				w->Word(row);
				if (reg == 3)
				{
					w->Word(READ_ONE);
					w->Word(record);
				}
				else
				{
					w->Word(READ_ONE | (reg == 2 ? LINK_CB2 : vertex ? LINK_VERTEX_CB1 : LINK_PIXEL_CB1) << 4);
					w->Word(links);
				}
				return at + 2;
			}
			const bool texture = type == OPERAND_RESOURCE;
			if (reg >= TABLE_REGISTERS || !((texture ? textures : samplers) >> reg & 1))
				return Fail("a texture or sampler that was not declared");
			if (token & EXTENDED)
				return Fail("a texture or sampler with a modifier");
			w->Word(EXTENDED | kept | 2u << 20 | INDEX_RELATIVE << 25);
			w->Word(NON_UNIFORM);  // (two draws' pixels can be shaded together)
			w->Word(reg);
			w->Word(READ_ONE | (reg & 3) << 4);
			w->Word(RowRegister(reg / 4 + (texture ? 0 : 4)));
			return at + 1;
		}
		head(token);
		for (uint32_t i = 0; i < dimension; ++i)
		{
			const uint32_t kind = token >> (22 + 3 * i) & 7;
			if (kind == INDEX_IMMEDIATE || kind == INDEX_RELATIVE_PLUS)
			{
				if (at >= end)
					return Fail("an operand runs past its instruction");
				w->Word(Token(at++));
			}
			else if (kind != INDEX_RELATIVE)
				return Fail("a 64-bit index");
			if (kind != INDEX_IMMEDIATE && (at = Operand(at, end, depth + 1)) == 0)
				return 0;
		}
		return at;
	}

	// The length of the instruction at `at`, 0 when it is malformed.
	uint32_t Length(uint32_t at)
	{
		const uint32_t token = Token(at), opcode = token & 0x7FF;
		const uint32_t count = opcode == OP_CUSTOM_DATA ? (at + 1 < words ? Token(at + 1) : 0) : token >> 24 & 0x7F;
		return count == 0 || count > words - at ? Fail("an instruction runs past the shader") : count;
	}
	static bool IsDeclaration(uint32_t opcode) { return opcode >= OP_DCL_RESOURCE && opcode <= OP_DCL_GLOBAL_FLAGS; }

	bool Survey()
	{
		if (words < 2 || (Token(0) & 0xFFFF) != 0x40 || Token(0) >> 16 > 1 || Token(1) != words)
			return Fail("not a vertex or pixel shader of model 4.0"), false;
		vertex = Token(0) >> 16 == 1;
		for (uint32_t at = 2, count; at < words; at += count)
		{
			const uint32_t opcode = Token(at) & 0x7FF;
			if ((count = Length(at)) == 0)
				return false;
			if (opcode == OP_DCL_TEMPS && count == 2)
				temps = Token(at + 1);
			else if (opcode == OP_DCL_CONSTANTS || opcode == OP_DCL_RESOURCE || opcode == OP_DCL_SAMPLER)
			{
				if (count != (opcode == OP_DCL_SAMPLER ? 3u : 4u))
					return Fail("a declaration of another length"), false;
				const uint32_t reg = Token(at + 2);
				if (reg >= (opcode == OP_DCL_CONSTANTS ? 4u : static_cast<uint32_t>(TABLE_REGISTERS)))
					return Fail("a register out of range"), false;
				if (opcode == OP_DCL_CONSTANTS)
				{
					if (reg == 3 && Token(at + 3) > RECORD_LINKS_ROW)
						return Fail("cb3 is larger than a record has room for"), false;
					cb[reg] = true;
				}
				else
					(opcode == OP_DCL_RESOURCE ? textures : samplers) |= 1u << reg;
			}
			else if ((opcode == OP_DCL_INPUT || opcode == OP_DCL_INPUT_PS || opcode == OP_DCL_OUTPUT) && count == 3 && Token(at + 2) == RECORD_REGISTER)
				return Fail("register 15 is the shader's own"), false;
		}
		if (vertex && (textures != 0 || samplers != 0))
			return Fail("a texture in a vertex shader"), false;
		record = temps;
		links = record + 1;
		table = links + 1;
		return true;
	}

	void Declarations()
	{
		if (ReadsRecord())
		{
			const uint32_t window[] = {7u << 24 | 1u << 11 | OP_DCL_CONSTANTS, 0x00308E46, 1, WINDOW_REGISTER, WINDOW_REGISTER, WINDOW_BYTES / 16, 0};
			w->Bytes(window, sizeof(window));
		}
	}

	void Prologue()
	{
		if (vertex)
		{
			const uint32_t input[] = {3u << 24 | OP_DCL_INPUT, 0x00101012, RECORD_REGISTER, 3u << 24 | OP_DCL_OUTPUT, 0x00102012, RECORD_REGISTER};
			w->Bytes(input, sizeof(input));
		}
		else if (ReadsRecord())
		{
			const uint32_t input[] = {3u << 24 | 1u << 11 | OP_DCL_INPUT_PS, 0x00101012, RECORD_REGISTER};
			w->Bytes(input, sizeof(input));
		}
		const uint32_t count = temps + (ReadsRecord() ? 2 + static_cast<uint32_t>(__builtin_popcount(Rows())) : 0);
		if (count != 0)
		{
			w->Word(2u << 24 | OP_DCL_TEMPS);
			w->Word(count);
		}
		if (vertex)  // mov o15.x, v15.x
		{
			const uint32_t pass[] = {5u << 24 | OP_MOV, 0x00102012, RECORD_REGISTER, 0x0010100A, RECORD_REGISTER};
			w->Bytes(pass, sizeof(pass));
		}
		if (!ReadsRecord())
			return;
		const uint32_t row[] = {5u << 24 | OP_MOV, 0x00100012, record, 0x0010100A, RECORD_REGISTER};
		w->Bytes(row, sizeof(row));
		if (cb[1] || cb[2] || Rows() != 0)
			LoadRow(links, record, 0, RECORD_LINKS_ROW);
		for (uint32_t rows = Rows(); rows != 0; rows &= rows - 1)
		{
			const uint32_t i = static_cast<uint32_t>(__builtin_ctz(rows));
			LoadRow(RowRegister(i), links, LINK_TABLE, i);
		}
	}

	bool Program()
	{
		const size_t start = w->size;
		w->Word((Token(0) & 0xFFFF0000u) | 0x51);
		w->Word(0);
		bool body = false, window = false;
		for (uint32_t at = 2, count; at < words; at += count)
		{
			const uint32_t token = Token(at), opcode = token & 0x7FF;
			count = Length(at);
			// the window's place is after the shader's flags and its table of values, if it has them
			if (!window && opcode != OP_DCL_GLOBAL_FLAGS && opcode != OP_CUSTOM_DATA)
			{
				window = true;
				Declarations();
			}
			if (!body && !IsDeclaration(opcode) && opcode != OP_CUSTOM_DATA)
			{
				body = true;
				Prologue();
			}
			else if (body && (IsDeclaration(opcode)))
				return Fail("a declaration after the first instruction"), false;
			if (opcode == OP_DCL_TEMPS || (opcode == OP_DCL_CONSTANTS && Token(at + 2) != 0))
				continue;
			if (opcode == OP_DCL_CONSTANTS)
			{
				const uint32_t constants[] = {(token & 0x00FFFFFFu) | 7u << 24, 0x00308E46, 0, 0, 0, Token(at + 3), 0};
				w->Bytes(constants, sizeof(constants));
			}
			else if (opcode == OP_DCL_RESOURCE)
			{
				const uint32_t reg = Token(at + 2), resource[] = {(token & 0x00FFFFFFu) | 7u << 24, 0x00307E46, reg, 0, RECORD_TEXTURES - 1, Token(at + 3), reg + 1};
				w->Bytes(resource, sizeof(resource));
			}
			else if (opcode == OP_DCL_SAMPLER)
			{
				const uint32_t reg = Token(at + 2), sampler[] = {(token & 0x00FFFFFFu) | 6u << 24, 0x00306E46, reg, 0, RECORD_SAMPLERS - 1, reg + 1};
				w->Bytes(sampler, sizeof(sampler));
			}
			else if (IsDeclaration(opcode) || opcode == OP_CUSTOM_DATA)
				w->Bytes(code + at * 4, count * 4);
			else
			{
				const size_t first = w->size;
				uint32_t from = at + 1;
				w->Word(token);
				for (uint32_t extended = token; extended & EXTENDED;)
				{
					if (from >= at + count)
						return Fail("an instruction runs past the shader"), false;
					extended = Token(from++);
					w->Word(extended);
				}
				while (from < at + count)
					if ((from = Operand(from, at + count, 0)) == 0)
						return false;
				const size_t length = (w->size - first) / 4;
				if (length > 0x7F)
					return Fail("an instruction is too long"), false;
				w->Set(first, (token & 0x80FFFFFFu) | static_cast<uint32_t>(length) << 24);
			}
		}
		w->Set(start + 4, static_cast<uint32_t>((w->size - start) / 4));
		return !w->full || (Fail("no room for the shader"), false);
	}
};

// A signature chunk's contents with the record's number at its end.
bool AddToSignature(const uint8_t *chunk, uint32_t length, bool output, Writer *w)
{
	const uint32_t ELEMENT = 24;
	if (length < 8 || Read32(chunk) > (length - 8) / ELEMENT)
		return false;
	const uint32_t count = Read32(chunk), elements = 8 + count * ELEMENT;
	w->Word(count + 1);
	w->Word(8);
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint8_t *const element = chunk + 8 + i * ELEMENT;
		if (Read32(element + 16) == RECORD_REGISTER || Read32(element) < elements || Read32(element) >= length)
			return false;
		w->Word(Read32(element) + ELEMENT);  // (the names move)
		w->Bytes(element + 4, ELEMENT - 4);
	}
	// the name's place, index 0, no system value, unsigned, the register, and its x written or read
	const uint32_t added[] = {length + ELEMENT, 0, 0, 1, RECORD_REGISTER, output ? 0x0E01u : 0x0101u};
	w->Bytes(added, sizeof(added));
	w->Bytes(chunk + elements, length - elements);
	const char name[12] = RECORD_SEMANTIC;
	w->Bytes(name, sizeof(name));
	return true;
}

inline uint32_t Rotate(uint32_t x, uint32_t by) { return x << by | x >> (32 - by); }

// MD5's step over one block
void Block(uint32_t state[4], const uint32_t block[16])
{
	static const uint32_t SINES[64] = {
		0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
		0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
		0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
		0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
		0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
		0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
	static const uint8_t TURNS[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	for (uint32_t i = 0; i < 64; ++i)
	{
		const uint32_t round = i / 16;
		const uint32_t f = round == 0 ? (b & c) | (~b & d) : round == 1 ? (d & b) | (~d & c) : round == 2 ? b ^ c ^ d : c ^ (b | ~d);
		const uint32_t word = round == 0 ? i : round == 1 ? (5 * i + 1) & 15 : round == 2 ? (3 * i + 5) & 15 : (7 * i) & 15;
		const uint32_t next = b + Rotate(a + f + SINES[i] + block[word], TURNS[round][i & 3]);
		a = d;
		d = c;
		c = b;
		b = next;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
}

}  // namespace

// MD5 of everything after the checksum, but for how the last block tells the length
void DxbcChecksum(const void *dxbc, size_t size, uint32_t checksum[4])
{
	const uint8_t *data = static_cast<const uint8_t *>(dxbc) + 20;
	const uint32_t length = static_cast<uint32_t>(size - 20), rest = length % 64;
	uint32_t state[4] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476}, block[16];
	for (uint32_t at = 0; at + 64 <= length; at += 64)
	{
		memcpy(block, data + at, 64);
		Block(state, block);
	}
	uint8_t *const last = reinterpret_cast<uint8_t *>(block);
	memset(block, 0, sizeof(block));
	const uint8_t *const tail = data + (length - rest);
	if (rest >= 56)
	{
		memcpy(last, tail, rest);
		last[rest] = 0x80;
		Block(state, block);
		memset(block, 0, sizeof(block));
	}
	else
	{
		memcpy(last + 4, tail, rest);
		last[4 + rest] = 0x80;
	}
	block[0] = length * 8;
	block[15] = length * 2 | 1;
	Block(state, block);
	memcpy(checksum, state, sizeof(state));
}

size_t RecordShader(const void *dxbcData, size_t size, void *out, size_t capacity, const char **error)
{
	const uint8_t *const dxbc = static_cast<const uint8_t *>(dxbcData);
	*error = "not a shader's container";
	if (size < 36 || memcmp(dxbc, "DXBC", 4) != 0 || Read32(dxbc + 24) > size || Read32(dxbc + 24) < 36)
		return 0;
	size = Read32(dxbc + 24);
	const uint32_t chunks = Read32(dxbc + 28);
	if (chunks > (size - 32) / 4)
		return 0;
	const uint8_t *found[3] = {};
	uint32_t lengths[3] = {};
	for (uint32_t i = 0; i < chunks; ++i)
	{
		const size_t at = Read32(dxbc + 32 + i * 4);
		if (at + 8 > size || Read32(dxbc + at + 4) > size - at - 8)
			return 0;
		const int which = memcmp(dxbc + at, "ISGN", 4) == 0 ? 0 : memcmp(dxbc + at, "OSGN", 4) == 0 ? 1 : memcmp(dxbc + at, "SHDR", 4) == 0 ? 2 : -1;
		if (which >= 0)
		{
			found[which] = dxbc + at + 8;
			lengths[which] = Read32(dxbc + at + 4);
		}
	}
	if (found[0] == nullptr || found[1] == nullptr || found[2] == nullptr)
		return 0;
	Writer w = {static_cast<uint8_t *>(out), 0, capacity, false};
	Rewriter shader = {};
	shader.code = found[2];
	shader.words = lengths[2] / 4;
	shader.w = &w;
	if (!shader.Survey())
	{
		*error = shader.error;
		return 0;
	}
	w.Bytes("DXBC", 4);
	for (uint32_t i = 0; i < 4; ++i)
		w.Word(0);  // the checksum
	w.Word(1);
	w.Word(0);  // the size
	w.Word(3);
	for (uint32_t i = 0; i < 3; ++i)
		w.Word(0);  // the chunks' places
	for (uint32_t i = 0; i < 3; ++i)
	{
		static const char TAGS[3][5] = {"ISGN", "OSGN", "SHEX"};
		w.Set(32 + i * 4, static_cast<uint32_t>(w.size));
		w.Bytes(TAGS[i], 4);
		const size_t length = w.size;
		w.Word(0);
		if (i == 2 ? !shader.Program() : (i == 0 ? shader.vertex || shader.ReadsRecord() : shader.vertex) ? !AddToSignature(found[i], lengths[i], i == 1, &w)
		                                                                                                : (w.Bytes(found[i], lengths[i]), false))
		{
			*error = shader.error != nullptr ? shader.error : "a signature that can't be added to";
			return 0;
		}
		while (w.size % 4 != 0 && !w.full)
			w.Bytes("\xAB", 1);
		w.Set(length, static_cast<uint32_t>(w.size - length - 4));
	}
	if (w.full)
	{
		*error = "no room for the shader";
		return 0;
	}
	w.Set(24, static_cast<uint32_t>(w.size));
	uint32_t checksum[4];
	DxbcChecksum(out, w.size, checksum);
	memcpy(w.out + 4, checksum, sizeof(checksum));
	*error = nullptr;
	return w.size;
}

}  // namespace gfx
#endif  // T6_D3D12 || T6_HOST_TEST
