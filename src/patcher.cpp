#include "patcher.h"
#include "sgd_processing.h"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using std::copy;
using std::filesystem::copy_file;
using std::filesystem::copy_options;
using std::filesystem::exists;
using std::filesystem::path;
using std::filesystem::remove;
using std::filesystem::rename;
using std::ptrdiff_t;
using std::runtime_error;
using std::size_t;
using std::string_view;
using std::to_wstring;
using std::uint32_t;
using std::uint8_t;
using std::vector;

using world::InspectWorldSection;
using world::ModeStatus;
using world::WorldFlagsInfo;

namespace patcher
{
	namespace
	{
		constexpr string_view kArStartFlag = "ARChallengesStart";

		void WriteU32BE(vector<uint8_t>& dst, size_t offset, uint32_t value)
		{
			dst[offset] = static_cast<uint8_t>((value >> 24) & 0xFFu);
			dst[offset + 1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
			dst[offset + 2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
			dst[offset + 3] = static_cast<uint8_t>(value & 0xFFu);
		}

		void PatchWorldBuffer(vector<uint8_t>& unpacked, const WorldFlagsInfo& info)
		{
			if (info.status != ModeStatus::Bugged)
			{
				return;
			}

			constexpr auto rawLen = static_cast<uint32_t>(kArStartFlag.size() + 1);
			vector<uint8_t> entry(4 + rawLen, 0);
			WriteU32BE(entry, 0, rawLen);
			copy(kArStartFlag.begin(), kArStartFlag.end(), entry.begin() + 4);

			WriteU32BE(unpacked, info.countOffset, info.flagCount + 1);
			unpacked.insert(
				unpacked.begin() + static_cast<ptrdiff_t>(info.endOffset),
				entry.begin(),
				entry.end()
			);

			const WorldFlagsInfo verify = InspectWorldSection(unpacked);
			if (verify.status != ModeStatus::Healthy ||
				!verify.hasArStart ||
				verify.flagCount != info.flagCount + 1)
			{
				throw runtime_error("Patched world section failed verification.");
			}
		}

		path MakeUniqueBackupPath(const path& targetFile)
		{
			path candidate = targetFile;
			candidate += L".bak";
			if (!exists(candidate))
			{
				return candidate;
			}

			for (int i = 1; i <= 999; ++i)
			{
				candidate = targetFile;
				candidate += L".bak" + to_wstring(i);
				if (!exists(candidate))
				{
					return candidate;
				}
			}

			throw runtime_error("Too many backup files already exist.");
		}
	}

	SaveReport InspectSaveFile(const path& filePath)
	{
		const sgd::SgdSave save = sgd::LoadSgdFile(filePath);

		SaveReport report;
		report.saveCounter = save.header.saveCounter;

		const vector<uint8_t> mode0 = sgd::DecompressSection(save.modeRaw[0]);
		const vector<uint8_t> mode1 = sgd::DecompressSection(save.modeRaw[1]);

		report.normal = InspectWorldSection(mode0);
		report.ngPlus = InspectWorldSection(mode1);
		report.needsPatch =
			(report.normal.status == ModeStatus::Bugged) ||
			(report.ngPlus.status == ModeStatus::Bugged);

		return report;
	}

	SaveReport PatchSaveFile(const path& filePath)
	{
		sgd::SgdSave save = sgd::LoadSgdFile(filePath);

		vector<uint8_t> mode0 = sgd::DecompressSection(save.modeRaw[0]);
		vector<uint8_t> mode1 = sgd::DecompressSection(save.modeRaw[1]);

		const WorldFlagsInfo normalInfo = InspectWorldSection(mode0);
		const WorldFlagsInfo ngPlusInfo = InspectWorldSection(mode1);

		SaveReport report;
		report.saveCounter = save.header.saveCounter;
		report.normal = normalInfo;
		report.ngPlus = ngPlusInfo;
		report.needsPatch =
			(normalInfo.status == ModeStatus::Bugged) ||
			(ngPlusInfo.status == ModeStatus::Bugged);

		if (!report.needsPatch)
		{
			return report;
		}

		if (normalInfo.status == ModeStatus::Bugged)
		{
			PatchWorldBuffer(mode0, normalInfo);
			save.modeRaw[0] = sgd::CompressSection(mode0);
			save.header.modeSizes[0] = static_cast<uint32_t>(save.modeRaw[0].size());
			report.patchedNormal = true;
		}

		if (ngPlusInfo.status == ModeStatus::Bugged)
		{
			PatchWorldBuffer(mode1, ngPlusInfo);
			save.modeRaw[1] = sgd::CompressSection(mode1);
			save.header.modeSizes[1] = static_cast<uint32_t>(save.modeRaw[1].size());
			report.patchedNgPlus = true;
		}

		path tempPath = filePath;
		tempPath += L".tmp";

		try
		{
			sgd::SaveSgdFile(tempPath, save);

			const SaveReport diskVerify = InspectSaveFile(tempPath);
			if (diskVerify.needsPatch ||
				(report.patchedNormal && diskVerify.normal.status != ModeStatus::Healthy) ||
				(report.patchedNgPlus && diskVerify.ngPlus.status != ModeStatus::Healthy))
			{
				throw runtime_error("Written temporary .sgd file failed verification.");
			}

			const path backupPath = MakeUniqueBackupPath(filePath);
			copy_file(filePath, backupPath, copy_options::none);
			rename(tempPath, filePath);

			report.backupPath = backupPath;
			report.normal = diskVerify.normal;
			report.ngPlus = diskVerify.ngPlus;
		}
		catch (...)
		{
			if (exists(tempPath))
			{
				remove(tempPath);
			}
			throw;
		}

		return report;
	}
}
