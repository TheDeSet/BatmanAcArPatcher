#include "flag_inspector.h"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string_view>

using std::array;
using std::runtime_error;
using std::size_t;
using std::span;
using std::string;
using std::string_view;
using std::uint32_t;
using std::uint8_t;

namespace world
{
	namespace
	{
		constexpr size_t kWorldHeaderSize = 0x20;
		constexpr uint32_t kMaxSaneStringLen = 0x100000u;
		constexpr uint32_t kMaxSaneArrayCount = 0x100000u;

		uint32_t ReadU32BE(span<const uint8_t> data, size_t& pos)
		{
			if (pos > data.size() || 4 > data.size() - pos)
			{
				throw runtime_error("Unexpected end of world section while reading uint32 BE.");
			}

			const uint32_t value =
				(static_cast<uint32_t>(data[pos]) << 24) |
				(static_cast<uint32_t>(data[pos + 1]) << 16) |
				(static_cast<uint32_t>(data[pos + 2]) << 8) |
				static_cast<uint32_t>(data[pos + 3]);
			pos += 4;
			return value;
		}

		string ReadFString(span<const uint8_t> data, size_t& pos)
		{
			const uint32_t rawLen = ReadU32BE(data, pos);
			if (rawLen == 0)
			{
				return {};
			}

			if (rawLen > kMaxSaneStringLen || rawLen > data.size() - pos)
			{
				throw runtime_error("Invalid FString length in world section.");
			}

			const char* ptr = reinterpret_cast<const char*>(data.data() + pos);
			pos += rawLen;

			size_t strLen = rawLen;
			if (ptr[strLen - 1] == '\0')
			{
				--strLen;
			}
			return string(ptr, strLen);
		}

		void SkipFStringArray(span<const uint8_t> data, size_t& pos)
		{
			const uint32_t count = ReadU32BE(data, pos);
			if (count > kMaxSaneArrayCount)
			{
				throw runtime_error("Invalid FString array count in world section.");
			}

			for (uint32_t i = 0; i < count; ++i)
			{
				(void)ReadFString(data, pos);
			}
		}

		bool IsArProgressFlag(string_view flag)
		{
			if (flag == "ARChallenge_CaseFileOpened" ||
				flag == "ARChallenge_Grapple_Boost_Collected" ||
				flag == "ARChallenge4to8Unlocked")
			{
				return true;
			}

			return flag.starts_with("ARChallenge") &&
				(flag.ends_with("_Complete") || flag.ends_with("_ProgressSet"));
		}

		bool IsPastChapter2bFlag(string_view flag)
		{
			if (flag.size() >= 3 &&
				(flag.starts_with("Ch") || flag.starts_with("CH")) &&
				flag[2] >= '3' && flag[2] <= '9')
			{
				return true;
			}

			if (flag.starts_with("Chapter") && flag.size() >= 8 &&
				flag[7] >= '3' && flag[7] <= '9')
			{
				return true;
			}

			constexpr array<string_view, 15> kLateChapterFlags =
			{
				"ChapterB1_Start",
				"ChapterH2_Start",
				"ChapterP1_Start",
				"ChapterM3_Start",
				"Chapter9_Start",
				"Chapter9c_Start",
				"ChapterD4_Start",
				"ChapterN1_Start",
				"Chapter5_Start",
				"MuseumActive",
				"UnderActive",
				"ARChallengeCh7_ClearPOIs",
				"Batman_CH7_Start",
				"Catwoman_CH6_Start",
				"Catwoman_CH9_Start"
			};

			for (const string_view known : kLateChapterFlags)
			{
				if (flag == known)
				{
					return true;
				}
			}

			return false;
		}
	}

	WorldFlagsInfo InspectWorldSection(span<const uint8_t> uncompressed)
	{
		WorldFlagsInfo info;
		if (uncompressed.empty())
		{
			info.status = ModeStatus::NotStarted;
			return info;
		}

		if (uncompressed.size() < kWorldHeaderSize)
		{
			throw runtime_error("World section is smaller than fixed 32-byte header.");
		}

		size_t pos = kWorldHeaderSize;

		SkipFStringArray(uncompressed, pos);
		SkipFStringArray(uncompressed, pos);
		SkipFStringArray(uncompressed, pos);

		(void)ReadFString(uncompressed, pos);
		info.currentZone = ReadFString(uncompressed, pos);
		(void)ReadU32BE(uncompressed, pos);

		SkipFStringArray(uncompressed, pos);
		SkipFStringArray(uncompressed, pos);

		info.countOffset = pos;
		info.flagCount = ReadU32BE(uncompressed, pos);
		if (info.flagCount > kMaxSaneArrayCount)
		{
			throw runtime_error("Invalid GlobalFlags count in world section.");
		}

		for (uint32_t i = 0; i < info.flagCount; ++i)
		{
			const string flag = ReadFString(uncompressed, pos);

			if (flag == "ARChallengesActive")
			{
				info.hasArActive = true;
			}
			else if (flag == "SS_Zsasz_ARChallengeDelay")
			{
				info.hasZsaszDelay = true;
			}
			else if (flag == "ARChallengesStart")
			{
				info.hasArStart = true;
			}
			else if (IsArProgressFlag(flag))
			{
				info.hasArProgress = true;
			}

			if (IsPastChapter2bFlag(flag))
			{
				info.isPastChapter2b = true;
			}
		}

		info.endOffset = pos;

		if (info.hasArStart || info.hasArProgress)
		{
			info.status = ModeStatus::Healthy;
		}
		else if (info.hasZsaszDelay || (info.hasArActive && info.isPastChapter2b))
		{
			info.status = ModeStatus::Bugged;
		}
		else
		{
			info.status = ModeStatus::NotReachedYet;
		}

		return info;
	}
}
