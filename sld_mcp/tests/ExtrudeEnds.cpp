#include "pch.h"
#include "service/ExtrudeHelpers.h"
#include <catch2/catch_test_macros.hpp>

using sld_mcp::service::OffsetReachesSketch;

TEST_CASE("an offset before a plane must leave room to the sketch")
{
	const Eigen::Vector3d sketch(0.0, 0.0, 0.01);
	const Eigen::Vector3d z(0.0, 0.0, 1.0);
	const Eigen::Vector3d above(0.005, 0.0, 0.04);   // 30 mm up
	const Eigen::Vector3d below(0.005, 0.0, -0.02);  // 30 mm down

	CHECK_FALSE(OffsetReachesSketch(sketch, z, above, -z, 0.029));
	CHECK(OffsetReachesSketch(sketch, z, above, -z, 0.03));
	CHECK(OffsetReachesSketch(sketch, z, above, z, 0.04));
	CHECK_FALSE(OffsetReachesSketch(sketch, z, below, z, 0.029));
	CHECK(OffsetReachesSketch(sketch, z, below, z, 0.04));
	// Beyond the plane, or at it, always has room.
	CHECK_FALSE(OffsetReachesSketch(sketch, z, above, z, -0.04));
	CHECK_FALSE(OffsetReachesSketch(sketch, z, sketch, z, 0.0));
	// Tilted planes aren't judged.
	CHECK_FALSE(OffsetReachesSketch(sketch, z, above, Eigen::Vector3d(0.0, 1.0, 1.0), 0.04));
}
