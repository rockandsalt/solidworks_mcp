#include "pch.h"
#include "service/ThreadHelpers.h"
#include <catch2/catch_test_macros.hpp>

using sld_mcp::service::BlocksRunOut;
using sld_mcp::service::EndIsFree;
using sld_mcp::service::MaxThreadLength;

TEST_CASE("a thread runs out of a shaft's end but not into a shoulder")
{
	CHECK(EndIsFree(false, 0.005, { 0.005, 0.005 }) == true); // a flat end: only its rim has points
	CHECK(EndIsFree(false, 0.005, { 0.005, 0.004 }) == true); // chamfered or rounded
	CHECK(EndIsFree(false, 0.005, { 0.005, 0.02 }) == false); // a plate, or a fillet towards it
}

TEST_CASE("a thread runs out of a hole's mouth but not into its bottom")
{
	CHECK(EndIsFree(true, 0.005, { 0.005, 0.02 }) == true);
	CHECK(EndIsFree(true, 0.005, { 0.005, 0.005 }) == false); // flat
	CHECK(EndIsFree(true, 0.005, { 0.005, 0.0 }) == false);   // a drill point
}

TEST_CASE("an end without points is unknown, not a shoulder")
{
	CHECK_FALSE(EndIsFree(false, 0.005, {}).has_value());
}

TEST_CASE("a thread stops one pitch before a shoulder")
{
	CHECK(MaxThreadLength(0.02, true, 0.0015) == 0.02);
	CHECK(MaxThreadLength(0.02, false, 0.0015) == 0.02 - 0.0015);
	CHECK(MaxThreadLength(0.001, false, 0.0015) < 0.0);
}

TEST_CASE("a shoulder less than a pitch past the end is in the way")
{
	CHECK(BlocksRunOut(0.005, 0.0015, { { 0.001, 0.004 }, { 0.001, 0.02 } }));       // behind a 1 mm groove
	CHECK_FALSE(BlocksRunOut(0.005, 0.0015, { { 0.0015, 0.004 }, { 0.0015, 0.02 } })); // a pitch wide
	CHECK_FALSE(BlocksRunOut(0.005, 0.0015, { { 0.001, 0.006 }, { 0.001, 0.02 } }));   // a rim around it
	CHECK_FALSE(BlocksRunOut(0.005, 0.0015, { { 0.0, 0.004 }, { 0.001, 0.004 } }));    // the groove's own floor
	CHECK_FALSE(BlocksRunOut(0.005, 0.0015, { { -0.02, 0.004 }, { -0.02, 0.02 } }));   // before the end
}
