// SplitHelpers.h : Which pieces of a split to keep, and the files they go to.
//
// Plain values only, tested in tests/SplitPieces.cpp.
#pragma once

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace sld_mcp::service
{
	// A body PreSplitBody2 hands back: the name of the body it comes from, and
	// whether it is a solid.
	struct SplitPiece
	{
		std::string body;
		bool solid = true;
	};

	struct SplitChoice
	{
		std::vector<size_t> pieces; // indices of the pieces to make bodies of
		std::vector<size_t> uncut;  // indices of the wanted bodies that weren't cut
	};

	// The pieces of the `wanted` bodies (none given: of every solid body) that
	// were cut. A body that comes back in one piece wasn't.
	inline SplitChoice ChoosePieces(const std::vector<SplitPiece>& all, const std::vector<std::string>& wanted)
	{
		std::map<std::string, int> count;
		for (const SplitPiece& piece : all)
			++count[piece.body];
		SplitChoice choice;
		for (size_t i = 0; i < all.size(); ++i)
		{
			const bool chosen =
				wanted.empty() ? all[i].solid : std::find(wanted.begin(), wanted.end(), all[i].body) != wanted.end();
			if (chosen && count[all[i].body] > 1)
				choice.pieces.push_back(i);
		}
		for (size_t i = 0; i < wanted.size(); ++i)
			if (count[wanted[i]] < 2)
				choice.uncut.push_back(i);
		return choice;
	}

	// "<folder>\<part> 1.SLDPRT", ...
	inline std::vector<std::filesystem::path> PieceFiles(const std::filesystem::path& folder,
		const std::filesystem::path& part, size_t count)
	{
		std::vector<std::filesystem::path> files;
		for (size_t i = 1; i <= count; ++i)
			files.push_back(folder / (part.stem().wstring() + L" " + std::to_wstring(i) + L".SLDPRT"));
		return files;
	}
}
