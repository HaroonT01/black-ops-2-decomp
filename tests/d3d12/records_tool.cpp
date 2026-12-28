// tests/d3d12/records_tool.cpp: every shader of a folder as the Direct3D 12 renderer rewrites it (dxbc_records.h).
//
//     records_tool <folder of .dxbc> <folder for the results>
//
// Also checks that DxbcChecksum gives each shader the checksum Microsoft's compiler gave it. Runs anywhere.
#include "enhanced/gfx_dx12/dxbc_records.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

int main(int argc, char **argv)
{
	if (argc < 3)
		return 2;
	std::filesystem::create_directories(argv[2]);
	unsigned made = 0, refused = 0, sums = 0;
	for (const auto &file : std::filesystem::directory_iterator(argv[1]))
	{
		if (file.path().extension() != ".dxbc")
			continue;
		std::ifstream in(file.path(), std::ios::binary);
		const std::vector<char> code((std::istreambuf_iterator<char>(in)), {});
		uint32_t checksum[4];
		gfx::DxbcChecksum(code.data(), code.size(), checksum);
		sums += memcmp(checksum, code.data() + 4, 16) != 0;
		std::vector<char> out(code.size() * 3 + 4096);
		const char *error = nullptr;
		const size_t size = gfx::RecordShader(code.data(), code.size(), out.data(), out.size(), &error);
		if (size == 0)
		{
			if (++refused <= 20)
				printf("refused %s: %s\n", file.path().filename().string().c_str(), error);
			continue;
		}
		++made;
		std::ofstream(std::filesystem::path(argv[2]) / file.path().filename(), std::ios::binary).write(out.data(), static_cast<std::streamsize>(size));
		// cut short, it is refused and nothing is read past its end (the sanitizers' part)
		for (size_t cut = 0; cut < code.size(); cut += code.size() / 7 + 1)
			gfx::RecordShader(code.data(), cut, out.data(), out.size(), &error);
	}
	printf("%u shaders rewritten, %u refused, %u with another checksum\n", made, refused, sums);
	return refused != 0 || sums != 0 || made == 0;
}
