// tests/vulkan/skin_reference.h: a surface moved to its bones' places in plain C++, the reference between the engine's own
// kernels (tests/enhanced/test_model_skin.py) and the shaders (tests/vulkan/device_runner.cpp). Build without FMA.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

struct SkinInput  // the shader's vertex (tools/shaders/model_skin.comp)
{
	float xyz[3], sign;
	uint32_t color, texCoord, normal, tangent;
	uint32_t bones, weights, lastWeight;
};
struct SkinOutput
{
	float xyz[3], sign;
	uint32_t color, texCoord, normal, tangent;
};
static_assert(sizeof(SkinInput) == 44 && sizeof(SkinOutput) == 32, "vertices");

inline uint32_t TurnPacked(uint32_t packed, const float (*m)[3])
{
	const uint32_t mask[3] = {0x3FF, 0xFFC00, 0x3FF00000}, flip[3] = {0x200, 0x80000, 0x20000000};
	const float add[3] = {-512.0f, -524288.0f, -536870912.0f}, mul[3] = {1.0f / 511.0f, 1.0f / 523264.0f, 1.0f / 535822336.0f},
	            scale[3] = {511.0f, 523264.0f, 535822336.0f};
	float v[3];
	for (int i = 0; i < 3; ++i)
		v[i] = (static_cast<float>(static_cast<int32_t>((packed & mask[i]) ^ flip[i])) + add[i]) * mul[i];
	uint32_t out = 0;
	for (int i = 0; i < 3; ++i)
	{
		float turned = m[0][i] * v[0] + m[1][i] * v[1];
		turned = turned + m[2][i] * v[2];
		turned = turned > -1.0f ? turned : -1.0f;
		turned = turned < 1.0f ? turned : 1.0f;
		out |= static_cast<uint32_t>(static_cast<int32_t>(std::nearbyintf(turned * scale[i]))) & mask[i];
	}
	return out;
}

// `bones`: 12 floats each (three axes and the place)
inline void SkinVertex(const SkinInput &in, const float *bones, SkinOutput *out)
{
	const uint32_t bone[4] = {in.bones & 255, in.bones >> 8 & 255, in.bones >> 16 & 255, in.bones >> 24};
	float weight[4] = {0.0f, (in.weights & 0xFFFF) * (1.0f / 65536.0f), (in.weights >> 16) * (1.0f / 65536.0f), in.lastWeight * (1.0f / 65536.0f)};
	weight[0] = ((1.0f - weight[3]) - weight[2]) - weight[1];
	float m[4][3];
	for (int row = 0; row < 4; ++row)
		for (int i = 0; i < 3; ++i)
		{
			const int at = row * 3 + i;
			float sum = bones[bone[2] * 12 + at] * weight[2] + bones[bone[3] * 12 + at] * weight[3];
			sum = sum + bones[bone[1] * 12 + at] * weight[1];
			m[row][i] = sum + bones[bone[0] * 12 + at] * weight[0];
		}
	for (int i = 0; i < 3; ++i)
	{
		const float xy = m[0][i] * in.xyz[0] + m[1][i] * in.xyz[1];
		const float zt = m[2][i] * in.xyz[2] + m[3][i];
		out->xyz[i] = xy + zt;
	}
	out->sign = in.sign;
	out->color = in.color;
	out->texCoord = in.texCoord;
	out->normal = TurnPacked(in.normal, m);
	out->tangent = TurnPacked(in.tangent, m);
}
