// Thread.cpp : CutThread (modeled threads on shafts and in holes).
#include "pch.h"
#include "Common.h"
#include "DimensionHelpers.h"
#include "SeedHelpers.h"
#include "ThreadHelpers.h"

using namespace sld_mcp::service;

namespace
{
	grpc::Status Invalid(const std::string& why)
	{
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, why);
	}

	// The cylinder to thread, as seen from the edge the thread starts at.
	struct Cylinder
	{
		double diameter = 0.0;
		double length = 0.0;
		bool internal = false;
		// Whether the thread can run out past the end, or would cut into a
		// shoulder or a hole's bottom there.
		bool startFree = false;
		bool endFree = false;
	};

	// Where the points of the face's mesh are, seen from `end`, a point on the
	// axis at an end of the cylinder, and `outward`, the axis away from it.
	std::vector<PointPast> PointsPast(IFace2* face, const Eigen::Vector3d& end, const Eigen::Vector3d& outward)
	{
		std::vector<PointPast> out;
		ATL::CComVariant triangles;
		if (FAILED(face->GetTessTriangles(VARIANT_TRUE, &triangles)))
			return out;
		const std::vector<double> t = comvariant::ToDoubles(triangles);
		for (size_t i = 0; i + 2 < t.size(); i += 3)
		{
			const Eigen::Vector3d p = Eigen::Vector3d(t[i], t[i + 1], t[i + 2]) - end;
			out.push_back({ p.dot(outward), p.cross(outward).norm() });
		}
		return out;
	}

	// Sets `free` to whether the thread can run out past `edge`, one end of
	// `cylinder` (`end` and `outward` as for PointsPast), by a pitch: judged by
	// the face on the edge's other side, then by the rest of the body.
	grpc::Status ReadEnd(IEdge* edge, IFace2* cylinder, const Eigen::Vector3d& end, const Eigen::Vector3d& outward,
		double radius, bool internal, double pitch, bool& free)
	{
		ATL::CComPtr<IFace2> next;
		std::vector<double> distances;
		ATL::CComVariant faces;
		if (SUCCEEDED(edge->GetTwoAdjacentFaces2(&faces)))
			for (const auto& disp : comvariant::ToDispatches(faces))
			{
				const ATL::CComQIPtr<IFace2> face(disp.p);
				if (!face || SameObject(face, cylinder))
					continue;
				next = face;
				for (const PointPast& p : PointsPast(face, end, outward))
					distances.push_back(p.distance);
			}
		const std::optional<bool> known = EndIsFree(internal, radius, distances);
		if (!known)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "couldn't tell what is at an end of the cylinder");
		free = *known;
		if (!free)
			return grpc::Status::OK;

		ATL::CComPtr<IBody2> body;
		ATL::CComVariant all;
		HRESULT hr = edge->GetBody(&body);
		if (FAILED(hr) || !body || FAILED(hr = body->GetFaces(&all)))
			return ComError("IBody2::GetFaces", hr);
		for (const auto& disp : comvariant::ToDispatches(all))
			if (const ATL::CComQIPtr<IFace2> face(disp.p); face && !SameObject(face, cylinder) && !SameObject(face, next) &&
				BlocksRunOut(radius, pitch, PointsPast(face, end, outward)))
			{
				free = false;
				break;
			}
		return grpc::Status::OK;
	}

	// How near and how far from `start` the edge runs along `axis`: the same,
	// unless it's slanted or lies on a curved face. Negative against `axis`.
	bool Reach(IEdge* edge, const Eigen::Vector3d& start, const Eigen::Vector3d& axis, double& nearest, double& farthest)
	{
		ATL::CComPtr<ICurve> curve;
		ATL::CComVariant params;  // [start point, end point, start param, end param, ...]
		std::vector<double> c;
		if (FAILED(edge->IGetCurve(&curve)) || !curve || FAILED(edge->GetCurveParams2(&params)) ||
			(c = comvariant::ToDoubles(params)).size() < 8)
			return false;
		nearest = std::numeric_limits<double>::max();
		farthest = 0.0;
		constexpr int kSteps = 64;
		for (int i = 0; i <= kSteps; ++i)
		{
			ATL::CComVariant point;
			std::vector<double> p;
			if (FAILED(curve->Evaluate2(c[6] + (c[7] - c[6]) * i / kSteps, 0, &point)) ||
				(p = comvariant::ToDoubles(point)).size() < 3)
				return false;
			const double along = (Eigen::Vector3d(p[0], p[1], p[2]) - start).dot(axis);
			if (std::abs(along) < std::abs(nearest))
				nearest = along;
			if (std::abs(along) > std::abs(farthest))
				farthest = along;
		}
		return true;
	}

	grpc::Status ReadCylinder(IEdge* edge, PersistIds& ids, double pitch, Cylinder& out)
	{
		sld_mcp::v1::EdgeInfo circle;
		InspectEdge(edge, ids, &circle);
		if (circle.curve_type() != sld_mcp::v1::CURVE_TYPE_CIRCLE ||
			(ToVector(circle.start()) - ToVector(circle.end())).norm() > 1e-7)
			return Invalid("that edge isn't a full circle -- give the circular edge at the end of a shaft or hole");

		ATL::CComPtr<IFace2> cylinder;
		sld_mcp::v1::FaceInfo wall;
		ATL::CComVariant faces;
		if (SUCCEEDED(edge->GetTwoAdjacentFaces2(&faces)))
			for (const auto& disp : comvariant::ToDispatches(faces))
			{
				const ATL::CComQIPtr<IFace2> face(disp.p);
				if (!face || cylinder)
					continue;
				sld_mcp::v1::FaceInfo info;
				InspectFace(face, ids, &info);
				if (info.surface_type() == sld_mcp::v1::SURFACE_TYPE_CYLINDER)
				{
					cylinder = face;
					wall = info;
				}
			}
		if (!cylinder)
			return Invalid("neither face at that edge is a cylinder -- give the circular edge at the end of a shaft or hole");

		const Eigen::Vector3d axis = ToVector(wall.axis()).normalized();
		const Eigen::Vector3d start = ToVector(circle.center());
		const Eigen::Vector3d fromAxis = ToVector(wall.sample_point()) - start;
		out.internal = (fromAxis - fromAxis.dot(axis) * axis).dot(ToVector(wall.sample_normal())) < 0.0;
		out.diameter = 2.0 * wall.radius();

		// The farthest edge of the wall is its other end.
		ATL::CComPtr<IEdge> farEdge;
		double nearest = 0.0;
		double farthest = 0.0;
		ATL::CComVariant edges;
		if (SUCCEEDED(cylinder->GetEdges(&edges)))
			for (const auto& disp : comvariant::ToDispatches(edges))
			{
				const ATL::CComQIPtr<IEdge> other(disp.p);
				double from = 0.0;
				double to = 0.0;
				if (other && Reach(other, start, axis, from, to) && std::abs(to) > std::abs(farthest))
				{
					nearest = from;
					farthest = to;
					farEdge = other;
				}
			}
		if (!farEdge || std::abs(farthest) < 1e-7)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "couldn't find the other end of the cylinder");
		const Eigen::Vector3d away = farthest > 0.0 ? axis : Eigen::Vector3d(-axis);
		if (grpc::Status status = ReadEnd(edge, cylinder, start, -away, wall.radius(), out.internal, pitch, out.startFree);
			!status.ok())
			return status;
		if (grpc::Status status = ReadEnd(farEdge, cylinder, start + farthest * axis, away, wall.radius(), out.internal,
			pitch, out.endFree);
			!status.ok())
			return status;
		// Right out of a slanted free end, but only up to where a slanted
		// shoulder begins.
		out.length = std::abs(out.endFree ? farthest : nearest);
		return grpc::Status::OK;
	}

	// SolidWorks takes any size and cuts the profile's first one instead (seen
	// 2026-12-25, 2025 SP5), so it's checked against the profile's
	// configurations.
	grpc::Status CheckSize(ISldWorks* swApp, const ATL::CComBSTR& profile, const std::string& size)
	{
		ATL::CComVariant names;
		const HRESULT hr = swApp->GetConfigurationNames(profile, &names);
		if (FAILED(hr))
			return ComError("ISldWorks::GetConfigurationNames", hr);
		std::string all;
		for (const ATL::CComBSTR& bstr : comvariant::ToBstrs(names))
		{
			const std::string name = ToUtf8(bstr);
			if (name == size)
				return grpc::Status::OK;
			all += (all.empty() ? "" : ", ") + name;
		}
		return Invalid("there's no thread size \"" + size + "\"; there are: " + all);
	}
}

grpc::Status SolidWorksService::CutThread(grpc::ServerContext* context,
	const sld_mcp::v1::CutThreadRequest* request,
	sld_mcp::v1::CutThreadResponse* response)
{
	// Validate before touching SolidWorks.
	const double pitch = request->pitch();
	if (!std::isfinite(pitch) || pitch <= 0.0)
		return Invalid("pitch must be positive");
	if (!std::isfinite(request->length()) || request->length() < 0.0)
		return Invalid("length must be positive");

	return m_executor.Execute(context, "CutThread", ExecutionPolicy::CompleteOperation,
		[&](RequestControl&, ISldWorks* swApp) -> grpc::Status {
		ATL::CComPtr<IModelDoc2> doc;
		if (grpc::Status status = GetEditablePart(swApp, doc); !status.ok())
			return status;
		ATL::CComPtr<IModelDocExtension> ext;
		if (grpc::Status status = GetExtension(doc, ext); !status.ok())
			return status;
		ATL::CComPtr<IDispatch> obj;
		if (grpc::Status status = ResolvePersistId(ext, request->edge_persist_id(), obj); !status.ok())
			return status;
		const ATL::CComQIPtr<IEdge> edge(obj.p);
		if (!edge)
			return Invalid("that ID isn't an edge");

		PersistIds ids(ext);
		Cylinder cylinder;
		if (grpc::Status status = ReadCylinder(edge, ids, pitch, cylinder); !status.ok())
			return status;
		const double longest = MaxThreadLength(cylinder.length, cylinder.endFree, pitch);
		if (longest <= 0.0)
			return Invalid("the cylinder is shorter than one pitch");
		if (request->length() > longest + 1e-7)
		{
			char text[160];
			(void)std::snprintf(text, sizeof(text), "the thread can be at most %g mm long here%s", longest * 1000.0,
				cylinder.endFree ? "" : ", one pitch short of the shoulder or hole bottom at the other end");
			return Invalid(text);
		}
		const double length = request->length() == 0.0 ? longest : request->length();

		std::wstring profilePath;
		const std::string profileName = std::string(request->inch() ? "Inch " : "Metric ") + (cylinder.internal ? "Tap" : "Die");
		if (grpc::Status status = FindTemplateFile(swApp, swFileLocationsThreadProfiles, profileName, L".sldlfp",
			"thread profile", profilePath); !status.ok())
			return status;
		const ATL::CComBSTR profile(profilePath.c_str());
		if (grpc::Status status = CheckSize(swApp, profile, request->size()); !status.ok())
			return status;

		PreferenceToggles toggles(swApp);
		toggles.Set(swShowErrorsEveryRebuild, false);

		ATL::CComPtr<IFeatureManager> featureManager;
		HRESULT hr = doc->get_FeatureManager(&featureManager);
		if (FAILED(hr) || !featureManager)
			return ComError("IModelDoc2::FeatureManager", hr);
		ATL::CComPtr<IDispatch> definition;
		hr = featureManager->CreateDefinition(swFmSweepThread, &definition);
		if (FAILED(hr))
			return ComError("IFeatureManager::CreateDefinition", hr);
		const ATL::CComQIPtr<IThreadFeatureData> data(definition.p);
		if (!data)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks made no thread definition");

		// From a free end the thread starts one pitch outside, so its first
		// turn is cut in full: an offset goes into the cylinder unless reversed.
		// The depth counts from there.
		const double lead = cylinder.startFree ? pitch : 0.0;
		if (FAILED(hr = data->InitializeThreadData()) ||
			FAILED(hr = data->put_Edge(edge)) ||
			FAILED(hr = data->put_Type(profile)) ||
			FAILED(hr = data->put_Size(FromUtf8(request->size()))) ||
			FAILED(hr = data->put_ThreadMethod(swThreadMethod_Cut)) ||
			FAILED(hr = data->put_EndCondition(swThreadEndCondition_Blind)) ||
			FAILED(hr = data->put_BlindDepth(length + lead)) ||
			FAILED(hr = data->put_RightHanded(request->left_handed() ? VARIANT_FALSE : VARIANT_TRUE)) ||
			(lead > 0.0 && (FAILED(hr = data->put_Offset(VARIANT_TRUE)) || FAILED(hr = data->put_OffsetDistance(lead)) ||
				FAILED(hr = data->put_ReverseOffset(VARIANT_TRUE)))))
			return ComError("IThreadFeatureData", hr);

		ATL::CComPtr<IFeature> thread;
		hr = featureManager->CreateFeature(definition, &thread);
		doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IFeatureManager::CreateFeature", hr);
		const std::string why = "check that the size suits the cylinder's diameter, and that the length is more than a turn";
		if (!thread)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "SolidWorks couldn't cut the thread -- " + why);
		if (grpc::Status status = KeepIfBuilt(doc, thread, why); !status.ok())
			return status;
		ATL::CComPtr<IDispatch> made;
		ATL::CComBSTR madeSize;
		if (SUCCEEDED(thread->GetDefinition(&made)))
			if (const ATL::CComQIPtr<IThreadFeatureData> madeData(made.p);
				madeData && SUCCEEDED(madeData->get_Size(&madeSize)) && ToUtf8(madeSize) != request->size())
				return DeleteUnwanted(doc, thread, "has size " + ToUtf8(madeSize), why);

		response->set_feature_name(FeatureName(thread));
		response->set_internal(cylinder.internal);
		response->set_diameter(cylinder.diameter);
		response->set_length(length);
		return grpc::Status::OK;
	});
}
