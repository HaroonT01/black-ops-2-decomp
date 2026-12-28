// tools/shaders/model_skin.hlsl: an animated model's surface moved to its bones' places (P0223; docs/gpu-skinning.md), as
// R_SkinXSurfaceRigid and R_SkinXSurfaceWeightSse do on the CPU, operation for operation. model_skin.comp is the same.
// Compiled into enhanced/include/enhanced/gfx_dx12/model_skin_dxbc.h by tools/shaders/compile_d3d12.py.

// 11 words a vertex: its GfxPackedVertex (position, binormal sign, colour, texture coordinates, normal, tangent), four
// bones a byte each, and the 16-bit weights of the second, third and fourth
ByteAddressBuffer models : register(t0);
// 12 floats a bone: the three axes and the place, each a row of three
ByteAddressBuffer bones : register(t1);
RWByteAddressBuffer vertices : register(u0);
cbuffer Job : register(b0)
{
	uint firstVertex;  // in models
	uint firstBone;    // in bones
	uint firstOut;     // in vertices
	uint count;
};

float3 Row(uint bone, uint row)
{
	return asfloat(bones.Load3((firstBone + bone) * 48 + row * 12));
}

float3 Blended(uint4 bone, float4 weight, uint row)
{
	precise float3 sum = Row(bone.z, row) * weight.z + Row(bone.w, row) * weight.w;
	sum = sum + Row(bone.y, row) * weight.y;
	sum = sum + Row(bone.x, row) * weight.x;
	return sum;
}

uint Turned(uint packed, float3 x, float3 y, float3 z)
{
	const uint3 MASK = uint3(0x3FF, 0xFFC00, 0x3FF00000);
	precise float3 v = float3(int3((packed.xxx & MASK) ^ uint3(0x200, 0x80000, 0x20000000)));
	v = (v + float3(-512.0, -524288.0, -536870912.0)) * float3(1.0 / 511.0, 1.0 / 523264.0, 1.0 / 535822336.0);
	precise float3 turned = x * v.x + y * v.y;
	turned = turned + z * v.z;
	turned = clamp(turned, -1.0, 1.0) * float3(511.0, 523264.0, 535822336.0);
	const uint3 bits = uint3(int3(round(turned))) & MASK;
	return bits.x | bits.y | bits.z;
}

[numthreads(64, 1, 1)]
void skin_cs(uint3 id : SV_DispatchThreadID)
{
	const uint i = id.x;
	if (i >= count)
		return;
	const uint from = (firstVertex + i) * 44, to = (firstOut + i) * 32;
	const uint4 place4 = models.Load4(from), rest = models.Load4(from + 16);
	const uint3 skin = models.Load3(from + 32);
	const uint4 bone = (skin.xxxx >> uint4(0, 8, 16, 24)) & 0xFF;
	precise float4 weight = float4(0.0, float(skin.y & 0xFFFF), float(skin.y >> 16), float(skin.z)) * (1.0 / 65536.0);
	weight.x = ((1.0 - weight.w) - weight.z) - weight.y;
	const float3 x = Blended(bone, weight, 0), y = Blended(bone, weight, 1), z = Blended(bone, weight, 2), place = Blended(bone, weight, 3);
	const float3 position = asfloat(place4.xyz);
	precise float3 xy = x * position.x + y * position.y;
	precise float3 zt = z * position.z + place;
	precise float3 moved = xy + zt;
	vertices.Store4(to, uint4(asuint(moved), place4.w));
	vertices.Store4(to + 16, uint4(rest.xy, Turned(rest.z, x, y, z), Turned(rest.w, x, y, z)));
}
