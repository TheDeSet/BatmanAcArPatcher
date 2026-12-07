#pragma once

#include "flag_inspector.h"

#include <cstdint>
#include <filesystem>

namespace patcher
{
	struct SaveReport
	{
		std::uint32_t saveCounter = 0;

		world::WorldFlagsInfo normal;
		world::WorldFlagsInfo ngPlus;

		bool needsPatch = false;
		bool patchedNormal = false;
		bool patchedNgPlus = false;

		std::filesystem::path backupPath;
	};

	SaveReport InspectSaveFile(const std::filesystem::path& filePath);
	SaveReport PatchSaveFile(const std::filesystem::path& filePath);
}
