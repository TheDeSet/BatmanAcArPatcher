#include "sgd_processing.h"
#include "lzo1x.h"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <stdexcept>

using std::copy;
using std::equal;
using std::filesystem::path;
using std::ifstream;
using std::ios;
using std::max;
using std::min;
using std::ofstream;
using std::ptrdiff_t;
using std::runtime_error;
using std::size_t;
using std::span;
using std::streamoff;
using std::streamsize;
using std::uint32_t;
using std::uint8_t;
using std::vector;

namespace sgd
{
	namespace
	{
		constexpr size_t kHeaderSize = 40;
		constexpr size_t kChunkHeaderSize = 24;
		constexpr uint32_t kMaxChunkSize = 0x20000u;
		constexpr uint32_t kUe3Tag = 0x9E2A83C1u;

		void WriteU32BE(vector<uint8_t>& dst, size_t offset, uint32_t value)
		{
			dst[offset] = static_cast<uint8_t>((value >> 24) & 0xFFu);
			dst[offset + 1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
			dst[offset + 2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
			dst[offset + 3] = static_cast<uint8_t>(value & 0xFFu);
		}

		uint32_t ReadU32BE(span<const uint8_t> data, size_t offset)
		{
			if (offset > data.size() || 4 > data.size() - offset)
			{
				throw runtime_error("Unexpected end of data while reading uint32 BE.");
			}

			return (static_cast<uint32_t>(data[offset]) << 24) |
				(static_cast<uint32_t>(data[offset + 1]) << 16) |
				(static_cast<uint32_t>(data[offset + 2]) << 8) |
				static_cast<uint32_t>(data[offset + 3]);
		}

		vector<uint8_t> SliceSection(span<const uint8_t> fileBytes, size_t& cursor, uint32_t size)
		{
			if (size == 0)
			{
				return {};
			}

			if (cursor > fileBytes.size() || size > fileBytes.size() - cursor)
			{
				throw runtime_error("SGD section extends past end of file.");
			}

			const auto first = fileBytes.begin() + static_cast<ptrdiff_t>(cursor);
			const auto last = first + static_cast<ptrdiff_t>(size);
			vector<uint8_t> out(first, last);
			cursor += size;
			return out;
		}
	}

	SgdSave LoadSgdFile(const path& filePath)
	{
		ifstream file(filePath, ios::binary | ios::ate);
		if (!file)
		{
			throw runtime_error("Failed to open .sgd file.");
		}

		const streamoff endPos = file.tellg();
		if (endPos < static_cast<streamoff>(kHeaderSize))
		{
			throw runtime_error("File is too small to be a valid .sgd save.");
		}

		const auto fileSize = static_cast<size_t>(endPos);
		vector<uint8_t> bytes(fileSize);

		file.seekg(0);
		if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<streamsize>(fileSize)))
		{
			throw runtime_error("Failed to read .sgd file bytes.");
		}

		SgdSave save;
		save.originalFileSize = fileSize;

		save.header.version = ReadU32BE(bytes, 0x00);
		save.header.validFlag = ReadU32BE(bytes, 0x04);
		save.header.saveCounter = ReadU32BE(bytes, 0x08);
		save.header.summarySize = ReadU32BE(bytes, 0x0C);
		save.header.sharedSize = ReadU32BE(bytes, 0x10);
		save.header.modeCount = ReadU32BE(bytes, 0x14);

		if (save.header.version != 3 || save.header.modeCount != 4)
		{
			throw runtime_error("Unsupported .sgd header version or mode count.");
		}

		for (size_t i = 0; i < 4; ++i)
		{
			save.header.modeSizes[i] = ReadU32BE(bytes, 0x18 + i * 4);
		}

		size_t cursor = kHeaderSize;
		save.summaryRaw = SliceSection(bytes, cursor, save.header.summarySize);
		save.sharedRaw = SliceSection(bytes, cursor, save.header.sharedSize);

		for (size_t i = 0; i < 4; ++i)
		{
			save.modeRaw[i] = SliceSection(bytes, cursor, save.header.modeSizes[i]);
		}

		return save;
	}

	vector<uint8_t> DecompressSection(span<const uint8_t> sectionRaw)
	{
		vector<uint8_t> full;
		size_t pos = 0;

		while (pos < sectionRaw.size())
		{
			if (kChunkHeaderSize > sectionRaw.size() - pos)
			{
				throw runtime_error("Truncated UE3 chunk header.");
			}

			const uint32_t tag = ReadU32BE(sectionRaw, pos + 0x00);
			const uint32_t maxChunk = ReadU32BE(sectionRaw, pos + 0x04);
			const uint32_t compSize = ReadU32BE(sectionRaw, pos + 0x08);
			const uint32_t uncompSz = ReadU32BE(sectionRaw, pos + 0x0C);
			const uint32_t compSize2 = ReadU32BE(sectionRaw, pos + 0x10);
			const uint32_t uncompSz2 = ReadU32BE(sectionRaw, pos + 0x14);

			if (tag != kUe3Tag || compSize != compSize2 || uncompSz != uncompSz2 || maxChunk == 0)
			{
				throw runtime_error("Invalid UE3 chunk header.");
			}

			pos += kChunkHeaderSize;
			if (compSize > sectionRaw.size() - pos)
			{
				throw runtime_error("UE3 compressed chunk extends past section end.");
			}

			const span<const uint8_t> chunkSpan(sectionRaw.data() + pos, compSize);
			vector<uint8_t> chunkOut = lzo1x::Decompress(chunkSpan, uncompSz);
			full.insert(full.end(), chunkOut.begin(), chunkOut.end());

			pos += compSize;
		}

		return full;
	}

	vector<uint8_t> CompressSection(span<const uint8_t> uncompressed)
	{
		if (uncompressed.empty())
		{
			return {};
		}

		vector<uint8_t> sectionRaw;
		size_t pos = 0;

		while (pos < uncompressed.size())
		{
			const size_t chunkUncompSize = min<size_t>(kMaxChunkSize, uncompressed.size() - pos);
			const span<const uint8_t> slice = uncompressed.subspan(pos, chunkUncompSize);
			const vector<uint8_t> compChunk = lzo1x::Compress(slice);

			const vector<uint8_t> verify = lzo1x::Decompress(compChunk, chunkUncompSize);
			if (!equal(slice.begin(), slice.end(), verify.begin(), verify.end()))
			{
				throw runtime_error("LZO1X round-trip verification failed.");
			}

			const size_t headerOffset = sectionRaw.size();
			sectionRaw.resize(headerOffset + kChunkHeaderSize);

			const auto compSize32 = static_cast<uint32_t>(compChunk.size());
			const auto uncompSize32 = static_cast<uint32_t>(chunkUncompSize);

			WriteU32BE(sectionRaw, headerOffset + 0x00, kUe3Tag);
			WriteU32BE(sectionRaw, headerOffset + 0x04, kMaxChunkSize);
			WriteU32BE(sectionRaw, headerOffset + 0x08, compSize32);
			WriteU32BE(sectionRaw, headerOffset + 0x0C, uncompSize32);
			WriteU32BE(sectionRaw, headerOffset + 0x10, compSize32);
			WriteU32BE(sectionRaw, headerOffset + 0x14, uncompSize32);

			sectionRaw.insert(sectionRaw.end(), compChunk.begin(), compChunk.end());
			pos += chunkUncompSize;
		}

		return sectionRaw;
	}

	void SaveSgdFile(const path& filePath, const SgdSave& save)
	{
		const size_t payloadSize =
			kHeaderSize +
			save.summaryRaw.size() +
			save.sharedRaw.size() +
			save.modeRaw[0].size() +
			save.modeRaw[1].size() +
			save.modeRaw[2].size() +
			save.modeRaw[3].size();

		const size_t totalSize = max(save.originalFileSize, payloadSize);
		vector<uint8_t> out(totalSize, 0);

		WriteU32BE(out, 0x00, save.header.version);
		WriteU32BE(out, 0x04, save.header.validFlag);
		WriteU32BE(out, 0x08, save.header.saveCounter);
		WriteU32BE(out, 0x0C, static_cast<uint32_t>(save.summaryRaw.size()));
		WriteU32BE(out, 0x10, static_cast<uint32_t>(save.sharedRaw.size()));
		WriteU32BE(out, 0x14, save.header.modeCount);

		for (size_t i = 0; i < 4; ++i)
		{
			WriteU32BE(out, 0x18 + i * 4, static_cast<uint32_t>(save.modeRaw[i].size()));
		}

		size_t cursor = kHeaderSize;
		auto appendRaw = [&](const vector<uint8_t>& raw)
		{
			if (!raw.empty())
			{
				copy(raw.begin(), raw.end(), out.begin() + static_cast<ptrdiff_t>(cursor));
				cursor += raw.size();
			}
		};

		appendRaw(save.summaryRaw);
		appendRaw(save.sharedRaw);
		for (size_t i = 0; i < 4; ++i)
		{
			appendRaw(save.modeRaw[i]);
		}

		ofstream file(filePath, ios::binary | ios::trunc);
		if (!file)
		{
			throw runtime_error("Failed to open .sgd file for writing.");
		}

		if (!file.write(reinterpret_cast<const char*>(out.data()), static_cast<streamsize>(out.size())))
		{
			throw runtime_error("Failed to write .sgd file bytes.");
		}
	}
}