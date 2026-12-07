#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace world
{
	enum class ModeStatus
	{
		NotStarted,
		NotReachedYet,
		Healthy,
		Bugged
	};

	struct WorldFlagsInfo
	{
		ModeStatus status = ModeStatus::NotStarted;

		std::size_t countOffset = 0;
		std::size_t endOffset = 0;
		std::uint32_t flagCount = 0;

		bool hasArActive = false;
		bool hasZsaszDelay = false;
		bool hasArStart = false;
		bool hasArProgress = false;
		bool isPastChapter2b = false;

		std::string currentZone;
	};

	WorldFlagsInfo InspectWorldSection(std::span<const std::uint8_t> uncompressed);
}
