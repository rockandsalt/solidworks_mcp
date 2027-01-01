// ThreadHelpers.h : Where a modeled thread may run out of its cylinder.
//
// Plain values only, tested in tests/ThreadEnds.cpp.
#pragma once

#include <algorithm>
#include <optional>
#include <vector>

namespace sld_mcp::service
{
	// Whether a thread can run out past an end of its cylinder: beyond a shaft's
	// end nothing may stick out further than the shaft, beyond a hole's end
	// something must (else it's the bottom). `distances` are those of the points
	// of the face next to the cylinder there from its axis; without any it's
	// unknown.
	inline std::optional<bool> EndIsFree(bool internal, double radius, const std::vector<double>& distances)
	{
		if (distances.empty())
			return std::nullopt;
		constexpr double tolerance = 1e-6; // meters
		const bool wider = *std::max_element(distances.begin(), distances.end()) > radius + tolerance;
		return wider == internal;
	}

	// A point of a face: how far past the cylinder's end, and from its axis.
	struct PointPast
	{
		double past = 0.0;
		double distance = 0.0;
	};

	// Whether a face, by its points, is in the way of a thread that runs out past
	// an end by up to a pitch: it crosses the cylinder's surface there, as the
	// shoulder behind a relief groove narrower than that does. A wall around the
	// cylinder doesn't.
	// shortcut: only the face's mesh points are looked at; intersect with the
	// run-out's volume if a large sloped face gets missed.
	inline bool BlocksRunOut(double radius, double pitch, const std::vector<PointPast>& face)
	{
		constexpr double tolerance = 1e-6; // meters
		bool inside = false;
		bool outside = false;
		for (const PointPast& p : face)
		{
			inside = inside || p.distance <= radius + tolerance;
			outside = outside || (p.distance > radius + tolerance && p.past > tolerance && p.past < pitch - tolerance);
		}
		return inside && outside;
	}

	// The groove is up to a pitch wide, so it stops that much before a shoulder
	// or a hole's bottom. Not positive: no room for a thread.
	inline double MaxThreadLength(double cylinderLength, bool endFree, double pitch)
	{
		return endFree ? cylinderLength : cylinderLength - pitch;
	}
}
