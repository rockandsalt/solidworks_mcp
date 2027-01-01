// Extrude.cpp : ExtrudeSketch (boss and cut extrudes).
#include "pch.h"
#include "Common.h"
#include "ExtrudeHelpers.h"
#include "FeatureTreeHelpers.h"
#include "SeedHelpers.h"
#include "SketchHelpers.h"

using namespace sld_mcp::service;

namespace
{
	// FeatureExtrusion3 / FeatureCut4 read what direction 1 goes up to from
	// the selection with this mark. With it missing or marked 0, SolidWorks
	// crashes (seen 2026-12-25).
	constexpr long kExtrudeEndMark = 1;

	// A point and the normal of a planar face or a reference plane.
	bool PlaneOf(IModelDocExtension* ext, IDispatch* obj, Eigen::Vector3d& point, Eigen::Vector3d& normal)
	{
		if (const ATL::CComQIPtr<IFeature> feature(obj); feature)
		{
			sld_mcp::v1::ReferenceGeometry plane;
			if (!DescribeReferenceGeometry(ext, feature, "RefPlane", &plane))
				return false;
			point = ToVector(plane.origin());
			normal = ToVector(plane.direction());
			return true;
		}
		const ATL::CComQIPtr<IFace2> face(obj);
		ATL::CComPtr<ISurface> surface;
		VARIANT_BOOL planar = VARIANT_FALSE;
		ATL::CComVariant params;  // [normal, root point]
		std::vector<double> p;
		if (!face || FAILED(face->IGetSurface(&surface)) || !surface || FAILED(surface->IsPlane(&planar)) || !planar ||
			FAILED(surface->get_PlaneParams(&params)) || (p = comvariant::ToDoubles(params)).size() < 6)
			return false;
		normal = Eigen::Vector3d(p[0], p[1], p[2]);
		point = Eigen::Vector3d(p[3], p[4], p[5]);
		return true;
	}

	// Clears the selection, then selects the target for direction 1.
	grpc::Status SelectExtrudeEnd(IModelDoc2* doc, IModelDocExtension* ext, const ExtrudeTarget& target)
	{
		if (target.body)
		{
			doc->ClearSelection2(VARIANT_TRUE);
			return SelectSeedBodies(doc, { ATL::CComPtr<IBody2>(target.body.p) }, kExtrudeEndMark);
		}
		Selection selection;
		selection.picks.push_back(target.pick);
		selection.marks.push_back(kExtrudeEndMark);
		return selection.Select(doc, ext);
	}

	// What FeatureExtrusion3 / FeatureCut4 get, besides the direction.
	struct ExtrudeArgs
	{
		bool cut = false;
		bool separateBody = false;
		long endCondition = swEndCondBlind;
		double depth = 0.0;
		bool offsetBeyond = false;
		const ExtrudeTarget* target = nullptr;  // what it goes up to, if anything
	};

	// Extrudes `sketch`. OK with `made` null if SolidWorks makes no feature.
	grpc::Status CreateExtrude(IModelDoc2* doc, IFeatureManager* featureManager, IFeature* sketch,
		const ExtrudeArgs& args, VARIANT_BOOL reverse, ATL::CComPtr<IFeature>& made)
	{
		// Both extrude whatever profile is selected.
		HRESULT hr = doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IModelDoc2::ClearSelection2", hr);
		if (args.target)
		{
			ATL::CComPtr<IModelDocExtension> ext;
			if (grpc::Status status = GetExtension(doc, ext); !status.ok())
				return status;
			if (grpc::Status status = SelectExtrudeEnd(doc, ext, *args.target); !status.ok())
				return status;
		}
		VARIANT_BOOL selected = VARIANT_FALSE;
		hr = sketch->Select2(VARIANT_TRUE, 0, &selected);
		if (FAILED(hr))
			return ComError("IFeature::Select2", hr);
		if (!selected)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks wouldn't select the sketch");
		if (args.cut)
			hr = featureManager->FeatureCut4(
				VARIANT_TRUE,       // Sd: one direction only
				VARIANT_FALSE,      // Flip: keep the material outside the profile
				reverse,            // Dir: reverse direction 1
				args.endCondition,  // T1
				swEndCondBlind,     // T2 (unused, single direction)
				args.depth,         // D1
				0.0,                // D2
				VARIANT_FALSE,      // Dchk1: no draft
				VARIANT_FALSE,      // Dchk2
				VARIANT_FALSE,      // Ddir1
				VARIANT_FALSE,      // Ddir2
				0.0,                // Dang1
				0.0,                // Dang2
				args.offsetBeyond ? VARIANT_TRUE : VARIANT_FALSE, // OffsetReverse1: past the surface
				VARIANT_FALSE,      // OffsetReverse2
				VARIANT_FALSE,      // TranslateSurface1
				VARIANT_FALSE,      // TranslateSurface2
				VARIANT_FALSE,      // NormalCut (sheet metal only)
				VARIANT_TRUE,       // UseFeatScope
				VARIANT_TRUE,       // UseAutoSelect: all bodies in scope
				VARIANT_FALSE,      // AssemblyFeatureScope (assemblies only)
				VARIANT_FALSE,      // AutoSelectComponents
				VARIANT_FALSE,      // PropagateFeatureToParts
				swStartSketchPlane, // T0: start at the sketch plane
				0.0,                // StartOffset
				VARIANT_FALSE,      // FlipStartOffset
				VARIANT_FALSE,      // OptimizeGeometry
				&made);
		else
			hr = featureManager->FeatureExtrusion3(
				VARIANT_TRUE,       // Sd: one direction only
				VARIANT_FALSE,      // Flip: side to cut (cuts only)
				reverse,            // Dir: reverse direction 1
				args.endCondition,  // T1
				swEndCondBlind,     // T2 (unused, single direction)
				args.depth,         // D1
				0.0,                // D2
				VARIANT_FALSE,      // Dchk1: no draft
				VARIANT_FALSE,      // Dchk2
				VARIANT_FALSE,      // Ddir1
				VARIANT_FALSE,      // Ddir2
				0.0,                // Dang1
				0.0,                // Dang2
				args.offsetBeyond ? VARIANT_TRUE : VARIANT_FALSE, // OffsetReverse1: past the surface
				VARIANT_FALSE,      // OffsetReverse2
				VARIANT_FALSE,      // TranslateSurface1
				VARIANT_FALSE,      // TranslateSurface2
				args.separateBody ? VARIANT_FALSE : VARIANT_TRUE, // Merge with existing bodies
				VARIANT_TRUE,       // UseFeatScope
				VARIANT_TRUE,       // UseAutoSelect: all bodies in scope
				swStartSketchPlane, // T0: start at the sketch plane
				0.0,                // StartOffset
				VARIANT_FALSE,      // FlipStartOffset
				&made);
		doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError(args.cut ? "IFeatureManager::FeatureCut4" : "IFeatureManager::FeatureExtrusion3", hr);
		return grpc::Status::OK;
	}
}

grpc::Status sld_mcp::service::ResolveExtrudeEnd(ISldWorks* swApp, IModelDoc2* doc, IModelDocExtension* ext,
	const sld_mcp::v1::ExtrudeEnd& end, ISketch* sketch, ExtrudeTarget& out)
{
	using End = sld_mcp::v1::ExtrudeEnd;
	if (!std::isfinite(end.offset()))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "the offset must be a finite number");
	if (end.target_case() == End::TARGET_NOT_SET)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "give a face, a plane or a body to go up to");
	if (end.target_case() == End::kBody)
	{
		if (end.offset() != 0.0)
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "an offset needs a face or plane, not a body");
		if (const grpc::Status status = ResolvePersistId(ext, end.body(), out.pick.obj); !status.ok())
			return grpc::Status(status.error_code(), "up_to: " + status.error_message());
		out.body = out.pick.obj.p;
		if (!out.body)
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "up_to: that isn't a body");
		out.endCondition = swEndCondUpToBody;
		return grpc::Status::OK;
	}

	if (const grpc::Status status = ResolvePick(doc, ext, end.surface(), out.pick); !status.ok())
		return grpc::Status(status.error_code(), "up_to: " + status.error_message());
	const ATL::CComQIPtr<IFeature> feature(out.pick.obj.p);
	if (feature ? FeatureTypeName(feature) != "RefPlane" : !ATL::CComQIPtr<IFace2>(out.pick.obj.p))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"up_to: " + out.pick.what + " isn't a face, a plane or a body");
	out.endCondition = end.offset() == 0.0 ? swEndCondUpToSurface : swEndCondOffsetFromSurface;
	out.offset = std::abs(end.offset());
	out.beyond = end.offset() < 0.0;

	if (end.offset() <= 0.0)
		return grpc::Status::OK;
	std::optional<bool> reaches;
	SketchSpace space;
	sld_mcp::v1::SketchFrame frame;
	Eigen::Vector3d point;
	Eigen::Vector3d normal;
	if (sketch && PlaneOf(ext, out.pick.obj, point, normal) && space.Init(swApp).ok())
	{
		space.Attach(sketch);
		if (space.Frame(frame))
			reaches = OffsetReachesSketch(ToVector(frame.origin()), ToVector(frame.normal()), point, normal, end.offset());
	}
	if (reaches.value_or(false))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"the offset reaches back to the sketch plane or behind it, so nothing is left before " +
			out.pick.what + " -- give a smaller one, or a negative one to end beyond it");
	out.offsetUnchecked = !reaches.has_value();
	return grpc::Status::OK;
}

grpc::Status SolidWorksService::ExtrudeSketch(grpc::ServerContext* context,
	const sld_mcp::v1::ExtrudeSketchRequest* request,
	sld_mcp::v1::ExtrudeSketchResponse* response)
{
	// Validate before touching SolidWorks.
	const bool cut = request->cut();
	const bool throughAll = request->through_all();
	if (throughAll && !cut)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "through_all only applies to cuts");
	if (cut && request->separate_body())
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "separate_body doesn't apply to cuts");
	const bool upTo = request->has_up_to();
	if (upTo && (throughAll || request->mid_plane()))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "up_to doesn't go with through_all or mid_plane");
	const double depth = throughAll || upTo ? 0.0 : request->depth();
	if (!throughAll && !upTo && (!std::isfinite(depth) || depth <= 0.0))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "depth must be positive");

	return m_executor.Execute(context, "ExtrudeSketch", ExecutionPolicy::CompleteOperation,
		[&](RequestControl&, ISldWorks* swApp) -> grpc::Status {
		ATL::CComPtr<IModelDoc2> doc;
		if (grpc::Status status = GetEditablePart(swApp, doc); !status.ok())
			return status;

		// Resolve the sketch: by name if given, else the latest unused one.
		ATL::CComPtr<IFeature> sketch;
		HRESULT hr = S_OK;
		if (request->sketch_name().empty())
		{
			if (grpc::Status status = FindLatestUnusedSketch(doc, sketch); !status.ok())
				return status;
		}
		else
		{
			if (grpc::Status status = FindSketchByName(doc, request->sketch_name(), sketch); !status.ok())
				return status;
		}

		ATL::CComBSTR sketchName;
		hr = sketch->get_Name(&sketchName);
		if (FAILED(hr))
			return ComError("IFeature::Name", hr);

		// Informational: whether the profile is fully defined.
		ATL::CComPtr<ISketch> sketchData;
		if (SketchOf(sketch, sketchData).ok())
			response->set_sketch_status(SketchStatus(sketchData));

		ATL::CComPtr<IFeatureManager> featureManager;
		hr = doc->get_FeatureManager(&featureManager);
		if (FAILED(hr))
			return ComError("IModelDoc2::FeatureManager", hr);
		if (!featureManager)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks returned no feature manager");

		// Mid-plane takes the total depth in D1 and splits it across both sides;
		// it has no direction, so `reverse_direction` doesn't apply. Through-all
		// overrides both.
		const bool midPlane = !throughAll && request->mid_plane();
		const VARIANT_BOOL reverse = (!midPlane && request->reverse_direction()) ? VARIANT_TRUE : VARIANT_FALSE;
		ExtrudeArgs args;
		args.cut = cut;
		args.separateBody = request->separate_body();
		args.endCondition = throughAll ? swEndCondThroughAll : midPlane ? swEndCondMidPlane : swEndCondBlind;
		args.depth = depth;
		ExtrudeTarget target;
		if (upTo)
		{
			ATL::CComPtr<IModelDocExtension> ext;
			if (grpc::Status status = GetExtension(doc, ext); !status.ok())
				return status;
			if (grpc::Status status = ResolveExtrudeEnd(swApp, doc, ext, request->up_to(), sketchData, target);
				!status.ok())
				return status;
			args.endCondition = target.endCondition;
			args.depth = target.offset;
			args.offsetBeyond = target.beyond;
			args.target = &target;
		}

		ATL::CComPtr<IFeature> extrusion;
		if (grpc::Status status = CreateExtrude(doc, featureManager, sketch, args, reverse, extrusion); !status.ok())
			return status;
		// A cut goes against the sketch normal by default: into the material for
		// a sketch on a face, but into nothing for a sketch on a plane with the
		// material on its normal side. Unless a direction was asked for, try the
		// other way before giving up (a failed attempt creates nothing). So does
		// anything up to a body or an offset on the other side of the sketch; up
		// to a surface, SolidWorks finds the side itself.
		bool flipped = false;
		if (!extrusion && (cut || upTo) && !midPlane && !reverse)
		{
			if (grpc::Status status = CreateExtrude(doc, featureManager, sketch, args, VARIANT_TRUE, extrusion); !status.ok())
				return status;
			flipped = extrusion != nullptr;
		}
		const std::string endHint = upTo ? ", and what it goes up to must lie off the sketch plane and across the "
			"whole profile, seen along the sketch normal" : "";
		if (!extrusion)
		{
			const std::string textHint = sketchData && HasSketchText(sketchData)
				? "; its text can't be inside another closed profile (give the text its own sketch)" : "";
			if (cut)
				return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
					"SolidWorks couldn't cut with " + ToUtf8(sketchName) +
					" -- the sketch must contain a closed, non-self-intersecting profile, and the cut "
					"must pass through material" +
					std::string(midPlane || reverse ? "" : " (tried both directions)") + endHint + textHint);
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"SolidWorks couldn't extrude " + ToUtf8(sketchName) +
				" -- the sketch must contain a closed, non-self-intersecting profile" + endHint + textHint);
		}
		if (upTo)
			if (grpc::Status status = KeepIfRebuilt(doc, extrusion, "check what it goes up to" + endHint); !status.ok())
				return status;

		ATL::CComBSTR featureName;
		hr = extrusion->get_Name(&featureName);
		if (FAILED(hr))
			return ComError("IFeature::Name", hr);

		response->set_feature_name(ToUtf8(featureName));
		response->set_sketch_name(ToUtf8(sketchName));
		response->set_direction_flipped(flipped);
		response->set_offset_unchecked(target.offsetUnchecked);
		return grpc::Status::OK;
	});
}
