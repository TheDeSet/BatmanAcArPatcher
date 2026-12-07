#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace sgd
{
	struct SgdHeader
	{
		std::uint32_t version = 0;
		std::uint32_t validFlag = 0;
		std::uint32_t saveCounter = 0;
		std::uint32_t summarySize = 0;
		std::uint32_t sharedSize = 0;
		std::uint32_t modeCount = 0;
		std::uint32_t modeSizes[4]{};
	};

	struct SgdSave
	{
		SgdHeader header;
		std::size_t originalFileSize = 0;

		std::vector<std::uint8_t> summaryRaw;
		std::vector<std::uint8_t> sharedRaw;
		std::vector<std::uint8_t> modeRaw[4];
	};

	SgdSave LoadSgdFile(const std::filesystem::path& filePath);
	std::vector<std::uint8_t> DecompressSection(std::span<const std::uint8_t> sectionRaw);
	std::vector<std::uint8_t> CompressSection(std::span<const std::uint8_t> uncompressed);
	void SaveSgdFile(const std::filesystem::path& filePath, const SgdSave& save);
}
