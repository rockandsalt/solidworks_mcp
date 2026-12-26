// Bodies.cpp : CombineBodies, SplitBodies and MoveCopyBodies (whole bodies of a part).
#include "pch.h"
#include "Common.h"
#include "AssemblyHelpers.h"
#include "DimensionHelpers.h"
#include "FeatureTreeHelpers.h"
#include "ReferenceHelpers.h"
#include "SeedHelpers.h"
#include "SketchHelpers.h"
#include "SplitHelpers.h"
#include <filesystem>

using namespace sld_mcp::service;

namespace
{
	// The selection marks InsertCombineFeature and InsertMoveCopyBody2 read
	// their bodies from.
	constexpr long kMainBodyMark = 1;
	constexpr long kCombinedBodyMark = 2;
	constexpr long kMovedBodyMark = 1;
	// What a move reads its direction, or its start and end point, from.
	constexpr long kMoveFromMark = 4;
	constexpr long kMoveToMark = 8;

	// The active part, open for edits, and what every handler here needs from it.
	struct PartContext
	{
		ATL::CComPtr<IModelDoc2> doc;
		ATL::CComPtr<IModelDocExtension> ext;
		ATL::CComPtr<IFeatureManager> featureManager;
	};

	grpc::Status GetEditablePartContext(ISldWorks* swApp, PartContext& part)
	{
		if (grpc::Status status = GetEditablePart(swApp, part.doc); !status.ok())
			return status;
		if (grpc::Status status = GetExtension(part.doc, part.ext); !status.ok())
			return status;
		const HRESULT hr = part.doc->get_FeatureManager(&part.featureManager);
		if (FAILED(hr))
			return ComError("IModelDoc2::FeatureManager", hr);
		if (!part.featureManager)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks returned no feature manager");
		return grpc::Status::OK;
	}

	// Fills the reply, or deletes a feature that failed to rebuild. Not
	// KeepIfBuilt: moves and combines that worked can have GetFaceCount 0
	// (seen 2026-12-25).
	grpc::Status Finish(IModelDoc2* doc, IFeature* feature, const std::string& why,
		sld_mcp::v1::BodyFeatureResponse* response)
	{
		if (grpc::Status status = KeepIfRebuilt(doc, feature, why); !status.ok())
			return status;
		response->set_feature_name(FeatureName(feature));
		response->set_body_count(SolidBodyCount(doc));
		return grpc::Status::OK;
	}

	std::string BodyName(IBody2* body)
	{
		ATL::CComBSTR name;
		return body && SUCCEEDED(body->get_Name(&name)) ? ToUtf8(name) : std::string();
	}

	bool IsBodyType(IBody2* body, long type)
	{
		long t = -1;
		return body && SUCCEEDED(body->GetType(&t)) && t == type;
	}

	// Whether two bodies share no volume, tried on copies. False if SolidWorks
	// can't tell.
	bool Misses(IBody2* body, IBody2* tool)
	{
		ATL::CComPtr<IDispatch> bodyCopy;
		ATL::CComPtr<IDispatch> toolCopy;
		if (FAILED(body->Copy(&bodyCopy)) || FAILED(tool->Copy(&toolCopy)) || !toolCopy)
			return false;
		const ATL::CComQIPtr<IBody2> target(bodyCopy);
		long error = swBodyOperationUnknownError;
		ATL::CComVariant common;
		if (!target || FAILED(target->Operations2(SWBODYINTERSECT, toolCopy, &error, &common)))
			return false;
		if (error == swBodyOperationNoIntersect || error == swBodyOperationDisjointBodies)
			return true;
		if (error != swBodyOperationNoError)
			return false;
		double volume = 0.0;
		for (const auto& piece : comvariant::ToDispatches(common))
			volume += BodyVolume(ATL::CComQIPtr<IBody2>(piece.p));
		return volume < kVolumeTolerance;
	}

	// Cuts with the selected tool and picks the pieces to keep. `wanted` are the
	// names of the bodies to cut (empty: every solid body); each must be cut.
	grpc::Status CutPieces(const PartContext& part, const std::vector<std::string>& wanted, const std::string& why,
		std::vector<ATL::CComPtr<IDispatch>>& pieces)
	{
		// PreSplitBody2 cuts every body of the part, whatever bodies are selected,
		// and also hands back those it didn't cut. The pieces of one body keep its
		// name; bodies none of whose pieces go to PostSplitBody2 stay whole.
		ATL::CComVariant cut;
		const HRESULT hr = part.featureManager->PreSplitBody2(&cut);
		if (FAILED(hr))
			return ComError("IFeatureManager::PreSplitBody2", hr);
		const std::vector<ATL::CComPtr<IDispatch>> all = comvariant::ToDispatches(cut);
		std::vector<SplitPiece> described;
		for (const auto& piece : all)
		{
			const ATL::CComQIPtr<IBody2> body(piece.p);
			described.push_back({ BodyName(body), IsBodyType(body, swSolidBody) });
		}
		const SplitChoice choice = ChoosePieces(described, wanted);
		if (choice.pieces.empty())
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"that doesn't split " + std::string(wanted.empty() ? "any body" : "the given bodies") + " -- " + why);
		if (!choice.uncut.empty())
		{
			std::string uncut;
			for (const size_t i : choice.uncut)
				uncut += (uncut.empty() ? "body " : ", body ") + std::to_string(i + 1);
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"nothing was split: it doesn't cut " + uncut + " -- leave out what it doesn't cut, or " + why);
		}
		for (const size_t i : choice.pieces)
			pieces.push_back(all[i]);
		return grpc::Status::OK;
	}

	// Refuses if one of the files is there already.
	grpc::Status CheckFree(const std::vector<std::filesystem::path>& files)
	{
		for (const std::filesystem::path& file : files)
		{
			std::error_code ec;
			if (std::filesystem::exists(file, ec) || ec)
				return grpc::Status(grpc::StatusCode::ALREADY_EXISTS,
					ToUtf8(ATL::CComBSTR(file.c_str())) +
					" already exists (or can't be checked) -- nothing was split; give another folder");
		}
		return grpc::Status::OK;
	}

	// For the error of a split that went wrong: the piece files it left.
	std::string WrittenText(const std::vector<std::filesystem::path>& files)
	{
		std::string text;
		for (const std::filesystem::path& file : files)
		{
			std::error_code ec;
			if (std::filesystem::exists(file, ec))
				text += (text.empty() ? "; these piece files were written and are still there: " : ", ") +
					ToUtf8(ATL::CComBSTR(file.c_str()));
		}
		return text;
	}

	// Selects what SplitBodies splits with.
	grpc::Status SelectSplitTool(const PartContext& part, const sld_mcp::v1::SplitBodiesRequest& request)
	{
		part.doc->ClearSelection2(VARIANT_TRUE);
		if (!request.sketch_name().empty())
		{
			ATL::CComPtr<IFeature> sketch;
			if (grpc::Status status = FindSketchByName(part.doc, request.sketch_name(), sketch); !status.ok())
				return status;
			return SelectSeedFeatures(part.doc, { sketch }, 0);
		}
		if (!request.surface_body().empty())
		{
			google::protobuf::RepeatedPtrField<std::string> id;
			*id.Add() = request.surface_body();
			std::vector<ATL::CComPtr<IBody2>> bodies;
			std::string names;
			if (const grpc::Status status = ResolveSeedBodies(part.ext, id, bodies, names); !status.ok())
				return grpc::Status(status.error_code(), "surface body: " + status.error_message());
			if (!IsBodyType(bodies.front(), swSheetBody))
				return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
					"that is a solid body, only a surface body can split others -- to cut a solid with a solid, "
					"subtract it");
			return SelectSeedBodies(part.doc, bodies, 0);
		}
		Selection surface;
		if (grpc::Status status = surface.Add(part.doc, part.ext, request.surface(), 0, "plane"); !status.ok())
			return status;
		return surface.Select(part.doc, part.ext);
	}

	// The part's own file, to name its pieces after. Refuses a part without
	// one: SolidWorks would ask for it in a Save As dialog (seen 2026-12-25).
	grpc::Status PartFile(IModelDoc2* doc, std::filesystem::path& file)
	{
		ATL::CComBSTR path;
		const HRESULT hr = doc->GetPathName(&path);
		if (FAILED(hr))
			return ComError("IModelDoc2::GetPathName", hr);
		if (path.Length() == 0)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"the part has no file yet, and pieces saved to files link to it -- save it first");
		VARIANT_BOOL readOnly = VARIANT_FALSE;
		if (SUCCEEDED(doc->IsOpenedReadOnly(&readOnly)) && readOnly)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"the part is open read-only, and saving pieces to files saves it too");
		file = path.m_str;
		return grpc::Status::OK;
	}
}

grpc::Status SolidWorksService::CombineBodies(grpc::ServerContext* context,
	const sld_mcp::v1::CombineBodiesRequest* request,
	sld_mcp::v1::BodyFeatureResponse* response)
{
	long operation = 0;
	switch (request->operation())
	{
	case sld_mcp::v1::COMBINE_OPERATION_ADD:      operation = SWBODYADD; break;
	case sld_mcp::v1::COMBINE_OPERATION_SUBTRACT: operation = SWBODYCUT; break;
	case sld_mcp::v1::COMBINE_OPERATION_COMMON:   operation = SWBODYINTERSECT; break;
	default:
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "give the operation: add, subtract or common");
	}
	const bool subtract = operation == SWBODYCUT;
	if (subtract == request->main_body().empty())
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			subtract ? "give the main body to subtract from" : "only subtract takes a main body");
	if (request->bodies_size() < (subtract ? 1 : 2) || request->bodies_size() > kMaxSeeds)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"give " + std::string(subtract ? "1" : "2") + " to " + std::to_string(kMaxSeeds) + " bodies");

	return m_executor.Execute(context, "CombineBodies", ExecutionPolicy::CompleteOperation,
		[&](RequestControl&, ISldWorks* swApp) -> grpc::Status {
		PartContext part;
		if (grpc::Status status = GetEditablePartContext(swApp, part); !status.ok())
			return status;

		std::vector<ATL::CComPtr<IBody2>> main;
		std::vector<ATL::CComPtr<IBody2>> bodies;
		std::string names;
		if (subtract)
		{
			google::protobuf::RepeatedPtrField<std::string> id;
			*id.Add() = request->main_body();
			if (const grpc::Status status = ResolveSeedBodies(part.ext, id, main, names); !status.ok())
				return grpc::Status(status.error_code(), "main body: " + status.error_message());
		}
		if (grpc::Status status = ResolveSeedBodies(part.ext, request->bodies(), bodies, names); !status.ok())
			return status;

		// Subtracting a body that doesn't reach the main one makes a feature
		// without an error that only deletes that body (seen 2026-12-25).
		std::string missing;
		for (size_t i = 0; subtract && i < bodies.size(); ++i)
			if (Misses(main.front(), bodies[i]))
				missing += (missing.empty() ? "body " : ", body ") + std::to_string(i + 1);
		if (!missing.empty())
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"nothing was subtracted: these don't overlap the main body and would only be deleted: " + missing +
				" -- leave them out");

		PreferenceToggles toggles(swApp);
		toggles.Set(swShowErrorsEveryRebuild, false);

		// Read before the call: it consumes the bodies.
		const double volumeBefore = SolidVolume(part.doc);
		double toolVolume = 0.0;
		for (const auto& body : bodies)
			toolVolume += BodyVolume(body);

		// By selection: the bodies as arguments make no feature without it.
		part.doc->ClearSelection2(VARIANT_TRUE);
		if (grpc::Status status = SelectSeedBodies(part.doc, main, kMainBodyMark); !status.ok())
			return status;
		if (grpc::Status status = SelectSeedBodies(part.doc, bodies, kCombinedBodyMark); !status.ok())
			return status;
		ATL::CComPtr<IFeature> combine;
		const HRESULT hr =
			part.featureManager->InsertCombineFeature(operation, nullptr, ATL::CComVariant(), &combine);
		part.doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IFeatureManager::InsertCombineFeature", hr);

		const std::string why = operation == SWBODYADD
			? "the bodies must touch or overlap, all of them forming one solid"
			: subtract ? "the bodies must overlap the main body and leave some of it"
			: "all the bodies must share a common volume";
		if (!combine)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "SolidWorks couldn't combine those bodies -- " + why);
		// In case the check before couldn't tell.
		if (subtract && std::abs(volumeBefore - toolVolume - SolidVolume(part.doc)) < kVolumeTolerance)
			return DeleteUnwanted(part.doc, combine, "removed nothing from the main body", why);
		return Finish(part.doc, combine, why, response);
	});
}

grpc::Status SolidWorksService::SplitBodies(grpc::ServerContext* context,
	const sld_mcp::v1::SplitBodiesRequest* request,
	sld_mcp::v1::BodyFeatureResponse* response)
{
	const bool bySketch = !request->sketch_name().empty();
	const bool byBody = !request->surface_body().empty();
	const bool bySurface = request->surface().target_case() != sld_mcp::v1::GeometryRef::TARGET_NOT_SET;
	if (static_cast<int>(bySketch) + static_cast<int>(byBody) + static_cast<int>(bySurface) != 1)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"give one plane, face, surface body or sketch to split with");
	if (request->bodies_size() > kMaxSeeds)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"at most " + std::to_string(kMaxSeeds) + " bodies per call");

	return m_executor.Execute(context, "SplitBodies", ExecutionPolicy::CompleteOperation,
		[&](RequestControl&, ISldWorks* swApp) -> grpc::Status {
		PartContext part;
		if (grpc::Status status = GetEditablePartContext(swApp, part); !status.ok())
			return status;

		std::vector<ATL::CComPtr<IBody2>> bodies;
		std::string names;
		if (grpc::Status status = ResolveSeedBodies(part.ext, request->bodies(), bodies, names); !status.ok())
			return status;
		std::vector<std::string> wanted;
		wanted.reserve(bodies.size());
		for (const auto& body : bodies)
			wanted.push_back(BodyName(body));
		std::filesystem::path partFile;
		const bool save = !request->save_folder().empty();
		if (save)
			if (grpc::Status status = PartFile(part.doc, partFile); !status.ok())
				return status;

		PreferenceToggles toggles(swApp);
		toggles.Set(swShowErrorsEveryRebuild, false);

		if (grpc::Status status = SelectSplitTool(part, *request); !status.ok())
			return status;

		const std::string why = bySketch
			? "the sketch, extended along its normal both ways, must cut right across a body"
			: "the plane, face or surface must cut right through a body (and SolidWorks splits nothing when a surface "
			  "body lies in that very plane: split with the surface body then)";
		std::vector<ATL::CComPtr<IDispatch>> pieces;
		std::vector<std::filesystem::path> files;
		grpc::Status planned = CutPieces(part, wanted, why, pieces);
		if (planned.ok() && save)
		{
			files = PieceFiles(FromUtf8(request->save_folder()).m_str, partFile, pieces.size());
			planned = CheckFree(files);
		}
		if (!planned.ok())
		{
			part.doc->ClearSelection2(VARIANT_TRUE);
			return planned;
		}

		const std::vector<IDispatch*> kept(pieces.begin(), pieces.end());
		std::vector<ATL::CComBSTR> savePaths(pieces.size()); // empty = no file
		for (size_t i = 0; i < files.size(); ++i)
			savePaths[i] = files[i].c_str();
		ATL::CComPtr<IDispatch> made;
		const HRESULT hr = part.featureManager->PostSplitBody2(
			comvariant::FromDispatches(kept),
			VARIANT_FALSE,                                                            // ConsumeCut: keep the pieces
			comvariant::FromDispatches(std::vector<IDispatch*>(kept.size(), nullptr)), // Origins: default
			comvariant::FromBstrs(savePaths),
			ATL::CComBSTR(L""),
			&made);
		part.doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
		{
			const grpc::Status status = ComError("IFeatureManager::PostSplitBody2", hr);
			return grpc::Status(status.error_code(), status.error_message() + WrittenText(files));
		}
		const ATL::CComQIPtr<IFeature> split(made);
		if (!split)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"SolidWorks couldn't make the split -- " + why + WrittenText(files));
		if (const grpc::Status status = Finish(part.doc, split, why, response); !status.ok())
			return grpc::Status(status.error_code(), status.error_message() + WrittenText(files));
		for (const std::filesystem::path& file : files)
		{
			std::error_code ec;
			if (!std::filesystem::exists(file, ec))
				return grpc::Status(grpc::StatusCode::INTERNAL,
					"SolidWorks made " + response->feature_name() + ", which is still in the part, but didn't write " +
					ToUtf8(ATL::CComBSTR(file.c_str())) + WrittenText(files));
			response->add_saved_files(ToUtf8(ATL::CComBSTR(file.c_str())));
		}
		return grpc::Status::OK;
	});
}

grpc::Status SolidWorksService::MoveCopyBodies(grpc::ServerContext* context,
	const sld_mcp::v1::MoveCopyBodiesRequest* request,
	sld_mcp::v1::BodyFeatureResponse* response)
{
	const auto& move = request->translate();
	const auto& turn = request->rotate();
	const auto& center = request->rotation_center();
	const bool along = request->along().target_case() != sld_mcp::v1::GeometryRef::TARGET_NOT_SET;
	const bool from = request->from_point().target_case() != sld_mcp::v1::GeometryRef::TARGET_NOT_SET;
	const bool to = request->to_point().target_case() != sld_mcp::v1::GeometryRef::TARGET_NOT_SET;
	for (const double v : { request->distance(), move.x(), move.y(), move.z(), turn.x(), turn.y(), turn.z(), center.x(), center.y(), center.z() })
		if (!std::isfinite(v))
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "distances and angles must be finite numbers");
	const bool moves = move.x() != 0.0 || move.y() != 0.0 || move.z() != 0.0;
	const bool turns = turn.x() != 0.0 || turn.y() != 0.0 || turn.z() != 0.0;
	const int copies = request->copies();
	if (from != to || along != (request->distance() != 0.0))
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"from_point goes with to_point, and along with a distance other than 0");
	// Given a translation and a rotation, SolidWorks ignores the translation
	// (seen 2026-12-25).
	const int motions =
		static_cast<int>(moves) + static_cast<int>(turns) + static_cast<int>(along) + static_cast<int>(from);
	if (motions > 1)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "one feature makes one kind of motion");
	if (motions == 0 && copies == 0)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "give a translation or a rotation");
	if (request->bodies_size() == 0 || request->bodies_size() > kMaxSeeds || copies < 0 ||
		static_cast<long long>(request->bodies_size()) * copies > kMaxSeeds)
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"give 1 to " + std::to_string(kMaxSeeds) + " bodies, and at most that many copies in all (bodies x copies)");

	return m_executor.Execute(context, "MoveCopyBodies", ExecutionPolicy::CompleteOperation,
		[&](RequestControl&, ISldWorks* swApp) -> grpc::Status {
		PartContext part;
		if (grpc::Status status = GetEditablePartContext(swApp, part); !status.ok())
			return status;
		std::vector<ATL::CComPtr<IBody2>> bodies;
		std::string names;
		if (grpc::Status status = ResolveSeedBodies(part.ext, request->bodies(), bodies, names); !status.ok())
			return status;

		PreferenceToggles toggles(swApp);
		toggles.Set(swShowErrorsEveryRebuild, false);

		Selection references;
		if (along)
		{
			if (grpc::Status status = references.Add(part.doc, part.ext, request->along(), kMoveFromMark, "along");
				!status.ok())
				return status;
			if (grpc::Status status = CheckLine(references.picks.back(), "along"); !status.ok())
				return status;
		}
		if (from)
		{
			if (grpc::Status status =
					references.Add(part.doc, part.ext, request->from_point(), kMoveFromMark, "from_point");
				!status.ok())
				return status;
			if (grpc::Status status = references.Add(part.doc, part.ext, request->to_point(), kMoveToMark, "to_point");
				!status.ok())
				return status;
		}

		if (grpc::Status status = references.Select(part.doc, part.ext); !status.ok())
			return status;
		if (grpc::Status status = SelectSeedBodies(part.doc, bodies, kMovedBodyMark); !status.ok())
			return status;
		ATL::CComPtr<IFeature> feature;
		const HRESULT hr = part.featureManager->InsertMoveCopyBody2(
			move.x(), move.y(), move.z(),
			request->distance(),                  // TransDist, along the selected line
			center.x(), center.y(), center.z(),
			// RotAngleX turns about the Z axis and RotAngleZ about X, whatever
			// their names; applied z, y, x (seen 2026-12-25).
			turn.z(), turn.y(), turn.x(),
			copies > 0 ? VARIANT_TRUE : VARIANT_FALSE,
			std::max(copies, 1),
			&feature);
		part.doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IFeatureManager::InsertMoveCopyBody2", hr);
		if (!feature)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, "SolidWorks couldn't move or copy " + names);
		return Finish(part.doc, feature, "SolidWorks couldn't move or copy " + names, response);
	});
}
