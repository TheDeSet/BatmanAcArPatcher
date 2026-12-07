#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace lzo1x
{
	std::vector<std::uint8_t> Decompress(
		std::span<const std::uint8_t> compressed,
		std::size_t expectedSize = 0
	);

	std::vector<std::uint8_t> Compress(std::span<const std::uint8_t> uncompressed);
}