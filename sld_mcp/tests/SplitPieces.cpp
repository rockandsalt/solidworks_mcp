#include "pch.h"
#include "service/SplitHelpers.h"
#include <catch2/catch_test_macros.hpp>

using sld_mcp::service::ChoosePieces;
using sld_mcp::service::SplitPiece;
using Indices = std::vector<size_t>;

TEST_CASE("a split keeps the pieces of the bodies it cut")
{
	// A and the surface S in two pieces each, C whole.
	const std::vector<SplitPiece> all{ {"A"}, {"C"}, {"S", false}, {"A"}, {"S", false} };

	SECTION("no bodies given: every solid that was cut")
	{
		const auto choice = ChoosePieces(all, {});
		CHECK(choice.pieces == Indices{ 0, 3 });
		CHECK(choice.uncut.empty());
	}
	SECTION("a given body that wasn't cut is reported beside one that was")
	{
		const auto choice = ChoosePieces(all, { "A", "C" });
		CHECK(choice.pieces == Indices{ 0, 3 });
		CHECK(choice.uncut == Indices{ 1 });
	}
	SECTION("a given body that didn't come back at all is uncut")
	{
		const auto choice = ChoosePieces(all, { "B" });
		CHECK(choice.pieces.empty());
		CHECK(choice.uncut == Indices{ 0 });
	}
}

TEST_CASE("pieces are saved under the part's name, numbered from 1")
{
	const auto files = sld_mcp::service::PieceFiles(L"C:\\out", L"D:\\parts\\v1.2 bracket.SLDPRT", 2);
	REQUIRE(files.size() == 2);
	CHECK(files[0] == std::filesystem::path(L"C:\\out\\v1.2 bracket 1.SLDPRT"));
	CHECK(files[1] == std::filesystem::path(L"C:\\out\\v1.2 bracket 2.SLDPRT"));
}
