#include "lzo1x.h"

#include <cstddef>
#include <stdexcept>

using std::ptrdiff_t;
using std::runtime_error;
using std::size_t;
using std::span;
using std::uint16_t;
using std::uint8_t;
using std::vector;
using std::int32_t;
using std::uint32_t;

namespace lzo1x
{
	namespace
	{
		enum class State
		{
			Normal,
			AfterLongLit,
			MatchOnly
		};

		uint8_t ReadByte(span<const uint8_t> src, size_t& pos)
		{
			if (pos >= src.size())
			{
				throw runtime_error("Unexpected end of LZO1X stream.");
			}
			return src[pos++];
		}

		uint16_t ReadU16LE(span<const uint8_t> src, size_t& pos)
		{
			if (2 > src.size() - pos)
			{
				throw runtime_error("Unexpected end of LZO1X stream (16-bit offset).");
			}
			const uint16_t lo = src[pos];
			const uint16_t hi = src[pos + 1];
			pos += 2;
			return static_cast<uint16_t>(lo | (hi << 8));
		}

		size_t ReadExtendedLength(span<const uint8_t> src, size_t& pos, size_t base)
		{
			size_t extra = 0;
			while (pos < src.size() && src[pos] == 0)
			{
				extra += 255;
				++pos;
			}
			if (pos >= src.size())
			{
				throw runtime_error("Unexpected end of LZO1X stream (extended length).");
			}
			return base + extra + src[pos++];
		}

		void CopyLiterals(span<const uint8_t> src, size_t& pos, vector<uint8_t>& dst, size_t count)
		{
			if (count > src.size() - pos)
			{
				throw runtime_error("Unexpected end of LZO1X stream (literals).");
			}
			const auto first = src.begin() + static_cast<ptrdiff_t>(pos);
			const auto last = first + static_cast<ptrdiff_t>(count);
			dst.insert(dst.end(), first, last);
			pos += count;
		}

		void CopyMatch(vector<uint8_t>& dst, size_t dist, size_t len)
		{
			if (dist == 0 || dist > dst.size())
			{
				throw runtime_error("Invalid LZO1X match distance.");
			}
			size_t srcIdx = dst.size() - dist;
			for (size_t i = 0; i < len; ++i)
			{
				dst.push_back(dst[srcIdx++]);
			}
		}

		constexpr size_t kMinMatchLen = 3;
		constexpr size_t kMaxDistance = 49151;
		constexpr size_t kHashBits = 14;
		constexpr size_t kHashSize = size_t{1} << kHashBits;

		struct PendingMatch
		{
			bool active = false;
			size_t dist = 0;
			size_t len = 0;
		};

		uint32_t Hash3(span<const uint8_t> src, size_t i)
		{
			const uint32_t v =
				(static_cast<uint32_t>(src[i]) << 16) |
				(static_cast<uint32_t>(src[i + 1]) << 8) |
				static_cast<uint32_t>(src[i + 2]);
			return ((v * 2654435761u) >> (32 - kHashBits)) & (kHashSize - 1);
		}

		void WriteU16LE(vector<uint8_t>& out, uint16_t value)
		{
			out.push_back(static_cast<uint8_t>(value & 0xFFu));
			out.push_back(static_cast<uint8_t>(value >> 8));
		}

		void WriteExtendedLength(vector<uint8_t>& out, size_t rem)
		{
			while (rem > 255)
			{
				out.push_back(0);
				rem -= 255;
			}
			out.push_back(static_cast<uint8_t>(rem));
		}

		void AppendBytes(vector<uint8_t>& out, span<const uint8_t> bytes)
		{
			out.insert(out.end(), bytes.begin(), bytes.end());
		}

		void EmitLongLiteralRun(vector<uint8_t>& out, span<const uint8_t> literals)
		{
			const size_t n = literals.size() - 3;
			if (n <= 15)
			{
				out.push_back(static_cast<uint8_t>(n));
			}
			else
			{
				out.push_back(0);
				WriteExtendedLength(out, n - 15);
			}
			AppendBytes(out, literals);
		}

		void EmitInitialLiterals(vector<uint8_t>& out, span<const uint8_t> literals)
		{
			if (literals.empty())
			{
				return;
			}

			if (literals.size() <= 238)
			{
				out.push_back(static_cast<uint8_t>(17u + literals.size()));
				AppendBytes(out, literals);
			}
			else
			{
				EmitLongLiteralRun(out, literals);
			}
		}

		void EmitMatch(vector<uint8_t>& out, size_t dist, size_t len, size_t trail)
		{
			if (len <= 8 && dist <= 2048)
			{
				const size_t d = dist - 1;
				const uint8_t t = static_cast<uint8_t>(
					((len - 1) << 5) | ((d & 7u) << 2) | trail
				);
				out.push_back(t);
				out.push_back(static_cast<uint8_t>(d >> 3));
				return;
			}

			if (dist <= 16384)
			{
				const size_t n = len - 2;
				if (n <= 31)
				{
					out.push_back(static_cast<uint8_t>(32u | n));
				}
				else
				{
					out.push_back(32u);
					WriteExtendedLength(out, n - 31);
				}

				const uint16_t w = static_cast<uint16_t>(((dist - 1) << 2) | trail);
				WriteU16LE(out, w);
				return;
			}

			const size_t rawDist = dist - 0x4000u;
			const size_t hi = (rawDist & 0x4000u) ? 8u : 0u;
			const size_t n = len - 2;
			if (n <= 7)
			{
				out.push_back(static_cast<uint8_t>(16u | hi | n));
			}
			else
			{
				out.push_back(static_cast<uint8_t>(16u | hi));
				WriteExtendedLength(out, n - 7);
			}

			const uint16_t w = static_cast<uint16_t>(((rawDist & 0x3FFFu) << 2) | trail);
			WriteU16LE(out, w);
		}

		void FlushPending(
			vector<uint8_t>& out,
			PendingMatch& pending,
			span<const uint8_t> literals)
		{
			if (!pending.active)
			{
				EmitInitialLiterals(out, literals);
				return;
			}

			if (literals.size() <= 3)
			{
				EmitMatch(out, pending.dist, pending.len, literals.size());
				AppendBytes(out, literals);
			}
			else
			{
				EmitMatch(out, pending.dist, pending.len, 0);
				EmitLongLiteralRun(out, literals);
			}

			pending.active = false;
		}
	}

	vector<uint8_t> Decompress(span<const uint8_t> compressed, size_t expectedSize)
	{
		using State::Normal;
		using State::MatchOnly;
		using State::AfterLongLit;

		if (compressed.empty())
		{
			throw runtime_error("Compressed LZO1X buffer is empty.");
		}

		vector<uint8_t> dst;
		if (expectedSize > 0)
		{
			dst.reserve(expectedSize);
		}

		size_t pos = 0;
		State state = Normal;

		const uint8_t first = ReadByte(compressed, pos);
		if (first > 17)
		{
			const size_t lit = first - 17;
			CopyLiterals(compressed, pos, dst, lit);
			state = (lit < 4) ? MatchOnly : AfterLongLit;
		}
		else
		{
			pos = 0;
		}

		while (true)
		{
			const uint8_t t = ReadByte(compressed, pos);

			if (state == Normal && t < 16)
			{
				const size_t baseLit = (t == 0)
					? ReadExtendedLength(compressed, pos, 15)
					: t;
				CopyLiterals(compressed, pos, dst, baseLit + 3);
				state = AfterLongLit;
				continue;
			}

			if (state == AfterLongLit && t < 16)
			{
				const uint8_t next = ReadByte(compressed, pos);
				const size_t dist = 2049u + (t >> 2) + (static_cast<size_t>(next) << 2);
				CopyMatch(dst, dist, 3);

				const size_t trail = t & 3u;
				CopyLiterals(compressed, pos, dst, trail);
				state = (trail == 0) ? Normal : MatchOnly;
				continue;
			}

			size_t dist = 0;
			size_t len = 0;
			size_t trail = 0;

			if (t >= 64)
			{
				const uint8_t next = ReadByte(compressed, pos);
				len = (t >> 5) + 1;
				dist = 1u + ((t >> 2) & 7u) + (static_cast<size_t>(next) << 3);
				trail = t & 3u;
			}
			else if (t >= 32)
			{
				const size_t low5 = t & 31u;
				len = 2u + ((low5 == 0) ? ReadExtendedLength(compressed, pos, 31) : low5);
				const uint16_t w = ReadU16LE(compressed, pos);
				dist = 1u + (w >> 2);
				trail = w & 3u;
			}
			else if (t >= 16)
			{
				const size_t hiBit = static_cast<size_t>(t & 8u) << 11;
				const size_t low3 = t & 7u;
				len = 2u + ((low3 == 0) ? ReadExtendedLength(compressed, pos, 7) : low3);
				const uint16_t w = ReadU16LE(compressed, pos);
				const size_t rawDist = hiBit + (w >> 2);

				if (rawDist == 0)
				{
					break;
				}

				dist = rawDist + 0x4000u;
				trail = w & 3u;
			}
			else
			{
				const uint8_t next = ReadByte(compressed, pos);
				dist = 1u + (t >> 2) + (static_cast<size_t>(next) << 2);
				len = 2;
				trail = t & 3u;
			}

			CopyMatch(dst, dist, len);
			CopyLiterals(compressed, pos, dst, trail);
			state = (trail == 0) ? Normal : MatchOnly;
		}

		if (expectedSize > 0 && dst.size() != expectedSize)
		{
			throw runtime_error("Decompressed LZO1X size mismatch.");
		}

		return dst;
	}

	vector<uint8_t> Compress(span<const uint8_t> uncompressed)
	{
		vector<uint8_t> out;
		out.reserve(uncompressed.size() / 2 + 16);

		vector<int32_t> head(kHashSize, -1);
		PendingMatch pending;

		size_t litStart = 0;
		size_t i = 0;

		while (i + kMinMatchLen <= uncompressed.size())
		{
			const uint32_t h = Hash3(uncompressed, i);
			const int32_t cand = head[h];
			head[h] = static_cast<int32_t>(i);

			if (cand >= 0)
			{
				const auto candIdx = static_cast<size_t>(cand);
				const size_t dist = i - candIdx;

				if (dist >= 1 && dist <= kMaxDistance &&
					uncompressed[candIdx] == uncompressed[i] &&
					uncompressed[candIdx + 1] == uncompressed[i + 1] &&
					uncompressed[candIdx + 2] == uncompressed[i + 2])
				{
					size_t matchLen = kMinMatchLen;
					while (i + matchLen < uncompressed.size() &&
						uncompressed[candIdx + matchLen] == uncompressed[i + matchLen])
					{
						++matchLen;
					}

					FlushPending(out, pending, uncompressed.subspan(litStart, i - litStart));
					pending = { true, dist, matchLen };

					i += matchLen;
					litStart = i;
					continue;
				}
			}

			++i;
		}

		FlushPending(out, pending, uncompressed.subspan(litStart));

		out.push_back(0x11);
		out.push_back(0x00);
		out.push_back(0x00);
		return out;
	}
}