// ExtrudeHelpers.h : What an extrude goes up to (ExtrudeEnd): resolving, checking and
// selecting it.
//
// Shared by Extrude.cpp and Editing.cpp.
#pragma once

#include "Common.h"
#include "ReferenceHelpers.h"

namespace sld_mcp::service
{
	// Whether ending `offset` before a plane parallel to the sketch plane would
	// be at the sketch or behind it. SolidWorks doesn't refuse that: it goes on
	// through the plane and ends `offset` beyond it (seen 2026-12-25). Unknown
	// for a tilted plane.
	// shortcut: tilted and curved targets only get a warning in the reply;
	// measure the profile against the surface to refuse those too.
	inline std::optional<bool> OffsetReachesSketch(const Eigen::Vector3d& sketchOrigin, const Eigen::Vector3d& sketchNormal,
		const Eigen::Vector3d& planePoint, const Eigen::Vector3d& planeNormal, double offset)
	{
		if (offset <= 0.0)
			return false;
		if (std::abs(sketchNormal.normalized().dot(planeNormal.normalized())) < 1.0 - 1e-9)
			return std::nullopt;
		return offset > std::abs((planePoint - sketchOrigin).dot(sketchNormal.normalized())) - 1e-9;
	}

	struct ExtrudeTarget
	{
		int endCondition = swEndCondUpToSurface;  // or offset from surface, up to body
		double offset = 0.0;                      // >= 0
		bool beyond = false;                      // the offset goes past the surface
		bool offsetUnchecked = false;             // it may not fit before the surface
		Pick pick;                                // the face or plane ...
		ATL::CComQIPtr<IBody2> body;              // ... or the body
		[[nodiscard]] IDispatch* Object() const { return pick.obj; }
	};

	// Resolves `end`: a face, a reference plane or a body. With `sketch` (the
	// profile, when the extrude starts on its plane), an offset that wouldn't
	// leave anything before the surface is refused, or marked `offsetUnchecked`
	// where that can't be told.
	grpc::Status ResolveExtrudeEnd(ISldWorks* swApp, IModelDoc2* doc, IModelDocExtension* ext,
		const sld_mcp::v1::ExtrudeEnd& end, ISketch* sketch, ExtrudeTarget& out);
}
