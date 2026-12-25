// SketchHelpers.cpp : see SketchHelpers.h.
#include "pch.h"
#include "SketchHelpers.h"
#include "Common.h"

namespace sld_mcp::service
{
	grpc::Status FindStandardPlane(IModelDoc2* doc, int index, ATL::CComPtr<IFeature>& plane)
	{
		ATL::CComPtr<IFeature> feature;
		HRESULT hr = doc->IFirstFeature(&feature);
		if (FAILED(hr))
			return ComError("IModelDoc2::IFirstFeature", hr);

		int planesSeen = 0;
		while (feature)
		{
			ATL::CComBSTR typeName;
			hr = feature->GetTypeName2(&typeName);
			if (FAILED(hr))
				return ComError("IFeature::GetTypeName2", hr);
			if (typeName == L"RefPlane" && planesSeen++ == index)
			{
				plane = feature;
				return grpc::Status::OK;
			}

			ATL::CComPtr<IFeature> next;
			hr = feature->IGetNextFeature(&next);
			if (FAILED(hr))
				return ComError("IFeature::IGetNextFeature", hr);
			feature = next;
		}
		return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
			"couldn't find the part's default Front/Top/Right planes");
	}

	bool StandardPlaneIndex(sld_mcp::v1::Plane plane, int& index)
	{
		switch (plane)
		{
		case sld_mcp::v1::PLANE_FRONT: index = 0; return true;
		case sld_mcp::v1::PLANE_TOP:   index = 1; return true;
		case sld_mcp::v1::PLANE_RIGHT: index = 2; return true;
		default:                       return false;
		}
	}

	void FindOrigin(IModelDoc2* doc, ATL::CComPtr<ISketchPoint>& point, std::string& featureName)
	{
		ATL::CComPtr<IFeature> feature;
		if (FAILED(doc->IFirstFeature(&feature)))
			return;
		while (feature)
		{
			ATL::CComBSTR typeName;
			if (SUCCEEDED(feature->GetTypeName2(&typeName)) && typeName == L"OriginProfileFeature")
			{
				featureName = FeatureName(feature);
				ATL::CComPtr<ISketch> sketch;
				ATL::CComVariant points;
				if (SketchOf(feature, sketch).ok() && SUCCEEDED(sketch->GetSketchPoints2(&points)))
				{
					const auto list = comvariant::ToDispatches(points);
					if (!list.empty())
						point = ATL::CComQIPtr<ISketchPoint>(list.front().p);
				}
				return;
			}
			ATL::CComPtr<IFeature> next;
			if (FAILED(feature->IGetNextFeature(&next)))
				return;
			feature = next;
		}
	}

	bool IsSketch3D(ISketch* sketch)
	{
		VARIANT_BOOL is3D = VARIANT_FALSE;
		return SUCCEEDED(sketch->Is3D(&is3D)) && is3D != VARIANT_FALSE;
	}

	grpc::Status FindSketchByName(IModelDoc2* doc, const std::string& name, ATL::CComPtr<IFeature>& sketch,
		bool allow3D)
	{
		const ATL::CComQIPtr<IPartDoc> part(doc);
		if (!part)
			return grpc::Status(grpc::StatusCode::INTERNAL, "active part has no IPartDoc interface");
		HRESULT hr = part->IFeatureByName(FromUtf8(name), &sketch);
		if (FAILED(hr))
			return ComError("IPartDoc::IFeatureByName", hr);
		if (!sketch)
			return grpc::Status(grpc::StatusCode::NOT_FOUND,
				"the active part has no feature named \"" + name + "\"");

		ATL::CComBSTR typeName;
		hr = sketch->GetTypeName2(&typeName);
		if (FAILED(hr))
			return ComError("IFeature::GetTypeName2", hr);
		if (typeName == L"3DProfileFeature" && !allow3D)
		{
			sketch.Release();
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
				"\"" + name + "\" is a 3D sketch, and this needs a 2D one");
		}
		if (typeName != L"ProfileFeature" && typeName != L"3DProfileFeature")
		{
			sketch.Release();
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
				"\"" + name + "\" isn't a " + (allow3D ? "sketch" : "2D sketch"));
		}
		return grpc::Status::OK;
	}

	bool CountContours(ISketch* sketch, sld_mcp::v1::SketchContours& contours)
	{
		ATL::CComVariant list;
		if (FAILED(sketch->GetSketchContours(&list)))
			return false;
		// VT_EMPTY / VT_NULL: no contours at all (e.g. only points).
		for (const auto& disp : comvariant::ToDispatches(list))
		{
			if (!disp)
				continue;
			const ATL::CComQIPtr<ISketchContour> contour(disp.p);
			VARIANT_BOOL closed = VARIANT_FALSE;
			if (!contour || FAILED(contour->IsClosed(&closed)))
				return false;
			if (closed)
				contours.set_closed(contours.closed() + 1);
			else
				contours.set_open(contours.open() + 1);
		}
		return true;
	}

	grpc::Status FindLatestSketch(IModelDoc2* doc, ATL::CComPtr<IFeature>& sketch, bool allow3D)
	{
		ATL::CComPtr<IFeature> feature;
		HRESULT hr = doc->IFirstFeature(&feature);
		if (FAILED(hr))
			return ComError("IModelDoc2::IFirstFeature", hr);

		sketch.Release();
		while (feature)
		{
			ATL::CComBSTR typeName;
			hr = feature->GetTypeName2(&typeName);
			if (FAILED(hr))
				return ComError("IFeature::GetTypeName2", hr);
			if (typeName == L"ProfileFeature" || (allow3D && typeName == L"3DProfileFeature"))
				sketch = feature;

			ATL::CComPtr<IFeature> next;
			hr = feature->IGetNextFeature(&next);
			if (FAILED(hr))
				return ComError("IFeature::IGetNextFeature", hr);
			feature = next;
		}
		if (!sketch)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				std::string("the active part has no ") + (allow3D ? "sketch" : "2D sketch") + " -- create one first");
		return grpc::Status::OK;
	}

	grpc::Status FindLatestUnusedSketch(IModelDoc2* doc, ATL::CComPtr<IFeature>& sketch, IFeature* except)
	{
		ATL::CComPtr<IFeature> feature;
		HRESULT hr = doc->IFirstFeature(&feature);
		if (FAILED(hr))
			return ComError("IModelDoc2::IFirstFeature", hr);

		sketch.Release();
		while (feature)
		{
			ATL::CComBSTR typeName;
			hr = feature->GetTypeName2(&typeName);
			if (FAILED(hr))
				return ComError("IFeature::GetTypeName2", hr);
			if (typeName == L"ProfileFeature")
			{
				long children = 0;
				hr = feature->IGetChildCount(&children);
				if (FAILED(hr))
					return ComError("IFeature::IGetChildCount", hr);
				if (children == 0 && !(except && feature.IsEqualObject(except)))
					sketch = feature;
			}

			ATL::CComPtr<IFeature> next;
			hr = feature->IGetNextFeature(&next);
			if (FAILED(hr))
				return ComError("IFeature::IGetNextFeature", hr);
			feature = next;
		}
		if (!sketch)
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION,
				"the active part has no sketch that isn't already used by a feature -- "
				"create a sketch first");
		return grpc::Status::OK;
	}

	grpc::Status ResolveSketchFeature(IModelDoc2* doc, const std::string& name, ATL::CComPtr<IFeature>& sketch,
		bool allow3D)
	{
		return name.empty() ? FindLatestSketch(doc, sketch, allow3D) : FindSketchByName(doc, name, sketch, allow3D);
	}

	grpc::Status SketchOf(IFeature* feature, ATL::CComPtr<ISketch>& sketch)
	{
		ATL::CComPtr<IDispatch> specific;
		const HRESULT hr = feature->GetSpecificFeature2(&specific);
		if (FAILED(hr))
			return ComError("IFeature::GetSpecificFeature2", hr);
		sketch.Release();
		if (specific)
			specific->QueryInterface(IID_PPV_ARGS(&sketch));
		if (!sketch)
			return grpc::Status(grpc::StatusCode::INTERNAL,
				"SolidWorks returned no sketch data for \"" + FeatureName(feature) + "\"");
		return grpc::Status::OK;
	}

	grpc::Status OpenExistingSketch(IModelDoc2* doc, IFeature* sketchFeature, ATL::CComPtr<ISketch>& sketch)
	{
		const std::string name = FeatureName(sketchFeature);
		HRESULT hr = doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IModelDoc2::ClearSelection2", hr);
		VARIANT_BOOL selected = VARIANT_FALSE;
		hr = sketchFeature->Select2(VARIANT_FALSE, 0, &selected);
		if (FAILED(hr))
			return ComError("IFeature::Select2", hr);
		if (!selected)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks wouldn't select sketch \"" + name + "\"");
		hr = doc->EditSketch();
		if (FAILED(hr))
		{
			doc->ClearSelection2(VARIANT_TRUE);
			return ComError("IModelDoc2::EditSketch", hr);
		}
		hr = doc->IGetActiveSketch2(&sketch);
		if (FAILED(hr) || !sketch)
		{
			doc->ClearSelection2(VARIANT_TRUE);
			return grpc::Status(grpc::StatusCode::INTERNAL,
				"SolidWorks didn't open sketch \"" + name + "\" for editing");
		}
		return grpc::Status::OK;
	}

	grpc::Status GetSketchManager(IModelDoc2* doc, ATL::CComPtr<ISketchManager>& sketchManager)
	{
		const HRESULT hr = doc->get_SketchManager(&sketchManager);
		if (FAILED(hr))
			return ComError("IModelDoc2::SketchManager", hr);
		if (!sketchManager)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks returned no sketch manager");
		return grpc::Status::OK;
	}

	std::string PersistIdOf(IModelDocExtension* ext, IUnknown* obj)
	{
		const ATL::CComQIPtr<IDispatch> disp(obj);
		ATL::CComVariant id;
		if (!disp || FAILED(ext->GetPersistReference3(disp, &id)))
			return {};
		return comvariant::ToBytes(id);
	}

	sld_mcp::v1::DefinitionStatus ToDefinitionStatus(long status)
	{
		switch (status)
		{
		case swUnderConstrained: return sld_mcp::v1::DEFINITION_STATUS_UNDER;
		case swFullyConstrained: return sld_mcp::v1::DEFINITION_STATUS_FULLY;
		case swOverConstrained:  return sld_mcp::v1::DEFINITION_STATUS_OVER;
		case swNoSolution:       return sld_mcp::v1::DEFINITION_STATUS_NO_SOLUTION;
		case swInvalidSolution:  return sld_mcp::v1::DEFINITION_STATUS_INVALID;
		case swAutosolveOff:     return sld_mcp::v1::DEFINITION_STATUS_NOT_SOLVED;
		default:                 return sld_mcp::v1::DEFINITION_STATUS_UNSPECIFIED;
		}
	}

	sld_mcp::v1::DefinitionStatus SketchStatus(ISketch* sketch)
	{
		long status = 0;
		if (FAILED(sketch->GetConstrainedStatus(&status)))
			return sld_mcp::v1::DEFINITION_STATUS_UNSPECIFIED;
		return ToDefinitionStatus(status);
	}

	bool SketchEntityId(IDispatch* entity, bool& isPoint, long long& id0, long long& id1)
	{
		if (!entity)
			return false;
		ATL::CComVariant id;
		if (const ATL::CComQIPtr<ISketchSegment> segment(entity); segment)
		{
			isPoint = false;
			if (FAILED(segment->GetID(&id)))
				return false;
		}
		else if (const ATL::CComQIPtr<ISketchPoint> point(entity); point)
		{
			isPoint = true;
			if (FAILED(point->GetID(&id)))
				return false;
		}
		else
			return false;
		const std::vector<long long> v = comvariant::ToInt64s(id);
		if (v.size() < 2)
			return false;
		id0 = v[0];
		id1 = v[1];
		return true;
	}

	bool SetItemRef(IDispatch* entity, const std::string& sketchPid, sld_mcp::v1::SketchItemRef* ref)
	{
		bool isPoint = false;
		long long id0 = 0;
		long long id1 = 0;
		if (!SketchEntityId(entity, isPoint, id0, id1))
			return false;
		ref->set_sketch_persist_id(sketchPid);
		ref->set_point(isPoint);
		ref->set_id0(id0);
		ref->set_id1(id1);
		long type = 0;
		if (const ATL::CComQIPtr<ISketchSegment> segment(entity); segment && SUCCEEDED(segment->GetType(&type)))
			ref->set_segment_type(static_cast<int32_t>(type));
		return true;
	}

	long ItemStatus(IDispatch* entity)
	{
		long status = 0;
		if (const ATL::CComQIPtr<ISketchSegment> segment(entity); segment)
			segment->get_Status(&status);
		else if (const ATL::CComQIPtr<ISketchPoint> point(entity); point)
			point->get_Status(&status);
		return status;
	}

	bool PointPosition(IDispatch* pointDisp, double out[3])
	{
		const ATL::CComQIPtr<ISketchPoint> point(pointDisp);
		if (!point || FAILED(point->get_X(&out[0])) || FAILED(point->get_Y(&out[1])))
			return false;
		// 0 in a 2D sketch.
		if (FAILED(point->get_Z(&out[2])))
			out[2] = 0.0;
		return true;
	}

	void SetItemPoint(IDispatch* pointDisp, const std::string& sketchPid, sld_mcp::v1::Vec3* position,
		sld_mcp::v1::SketchItemRef* ref)
	{
		double p[3];
		sld_mcp::v1::SketchItemRef r;
		if (!PointPosition(pointDisp, p) || !SetItemRef(pointDisp, sketchPid, &r))
			return;
		SetVec3(position, p);
		*ref = r;
	}

	bool DescribeSketchItem(IDispatch* entity, const std::string& sketchPid, sld_mcp::v1::SketchItem* item)
	{
		if (!SetItemRef(entity, sketchPid, item->mutable_ref()))
			return false;
		item->set_status(ToDefinitionStatus(ItemStatus(entity)));

		if (const ATL::CComQIPtr<ISketchPoint> point(entity); point)
		{
			item->set_type(sld_mcp::v1::SKETCH_ITEM_TYPE_POINT);
			double p[3];
			if (PointPosition(point, p))
				SetVec3(item->mutable_position(), p);
			return true;
		}
		const ATL::CComQIPtr<ISketchSegment> segment(entity);
		if (!segment)
			return false;

		ATL::CComBSTR name;
		if (SUCCEEDED(segment->GetName(&name)))
			item->set_name(ToUtf8(name));
		VARIANT_BOOL construction = VARIANT_FALSE;
		if (SUCCEEDED(segment->get_ConstructionGeometry(&construction)))
			item->set_construction(construction != VARIANT_FALSE);
		double length = 0.0;
		if (SUCCEEDED(segment->GetLength(&length)))
			item->set_length(length);

		auto startEnd = [&](IDispatch* start, IDispatch* end) {
			sld_mcp::v1::Vec3 position;
			sld_mcp::v1::SketchItemRef ref;
			SetItemPoint(start, sketchPid, &position, &ref);
			if (ref.id0() || ref.id1() || ref.point())
			{
				*item->mutable_start() = position;
				*item->mutable_start_point() = ref;
			}
			position.Clear();
			ref.Clear();
			SetItemPoint(end, sketchPid, &position, &ref);
			if (ref.id0() || ref.id1() || ref.point())
			{
				*item->mutable_end() = position;
				*item->mutable_end_point() = ref;
			}
		};

		long type = -1;
		segment->GetType(&type);
		switch (type)
		{
		case swSketchLINE:
		{
			item->set_type(sld_mcp::v1::SKETCH_ITEM_TYPE_LINE);
			const ATL::CComQIPtr<ISketchLine> line(segment);
			ATL::CComPtr<IDispatch> start;
			ATL::CComPtr<IDispatch> end;
			if (line && SUCCEEDED(line->GetStartPoint2(&start)) && SUCCEEDED(line->GetEndPoint2(&end)))
				startEnd(start, end);
			break;
		}
		case swSketchARC:
		{
			const ATL::CComQIPtr<ISketchArc> arc(segment);
			int circle = 0;
			if (arc)
				arc->IsCircle(&circle);
			item->set_type(circle ? sld_mcp::v1::SKETCH_ITEM_TYPE_CIRCLE : sld_mcp::v1::SKETCH_ITEM_TYPE_ARC);
			if (!arc)
				break;
			ATL::CComPtr<IDispatch> center;
			if (SUCCEEDED(arc->GetCenterPoint2(&center)))
				SetItemPoint(center, sketchPid, item->mutable_center(), item->mutable_center_point());
			double radius = 0.0;
			if (SUCCEEDED(arc->GetRadius(&radius)))
				item->set_radius(radius);
			ATL::CComPtr<IDispatch> start;
			ATL::CComPtr<IDispatch> end;
			if (!circle && SUCCEEDED(arc->GetStartPoint2(&start)) && SUCCEEDED(arc->GetEndPoint2(&end)))
				startEnd(start, end);
			break;
		}
		case swSketchSPLINE:
		{
			item->set_type(sld_mcp::v1::SKETCH_ITEM_TYPE_SPLINE);
			const ATL::CComQIPtr<ISketchSpline> spline(segment);
			ATL::CComVariant points;
			if (spline && SUCCEEDED(spline->GetPoints2(&points)))
			{
				const auto list = comvariant::ToDispatches(points);
				if (list.size() >= 2)
					startEnd(list.front(), list.back());
			}
			break;
		}
		case swSketchELLIPSE:
		{
			item->set_type(sld_mcp::v1::SKETCH_ITEM_TYPE_ELLIPSE);
			const ATL::CComQIPtr<ISketchEllipse> ellipse(segment);
			if (!ellipse)
				break;
			ATL::CComPtr<IDispatch> center;
			ATL::CComPtr<IDispatch> major;
			ATL::CComPtr<IDispatch> minor;
			ATL::CComPtr<IDispatch> start;
			ATL::CComPtr<IDispatch> end;
			if (SUCCEEDED(ellipse->GetCenterPoint2(&center)))
				SetItemPoint(center, sketchPid, item->mutable_center(), item->mutable_center_point());
			if (SUCCEEDED(ellipse->GetMajorPoint2(&major)))
				SetItemPoint(major, sketchPid, item->mutable_major(), item->mutable_major_point());
			if (SUCCEEDED(ellipse->GetMinorPoint2(&minor)))
				SetItemPoint(minor, sketchPid, item->mutable_minor(), item->mutable_minor_point());
			// A whole ellipse has no ends to speak of.
			if (SUCCEEDED(ellipse->GetStartPoint2(&start)) && SUCCEEDED(ellipse->GetEndPoint2(&end)))
			{
				double a[3];
				double b[3];
				if (start && end && PointPosition(start, a) && PointPosition(end, b) &&
					(Eigen::Vector3d(a[0], a[1], a[2]) - Eigen::Vector3d(b[0], b[1], b[2])).norm() > 1e-9)
					startEnd(start, end);
			}
			break;
		}
		default:
			item->set_type(sld_mcp::v1::SKETCH_ITEM_TYPE_OTHER);
			break;
		}
		return true;
	}

	ArcAxisPoints::ArcAxisPoints(ISketch* sketch, const SketchItems& items)
	{
		if (!IsSketch3D(sketch))
			return;
		for (const auto& e : items.All())
		{
			if (e.point || e.type != swSketchARC)
				continue;
			const ATL::CComQIPtr<ISketchArc> arc(e.obj.p);
			ATL::CComPtr<IDispatch> center;
			ATL::CComVariant normal;
			double c[3];
			double radius = 0.0;
			if (!arc || FAILED(arc->GetCenterPoint2(&center)) || !PointPosition(center, c) ||
				FAILED(arc->GetRadius(&radius)) || FAILED(arc->GetNormalVector(&normal)))
				continue;
			const std::vector<double> n = comvariant::ToDoubles(normal);
			if (n.size() >= 3)
				m_axes.push_back({Eigen::Vector3d(c[0], c[1], c[2]), Eigen::Vector3d(n[0], n[1], n[2]).normalized(), radius});
		}
	}

	bool ArcAxisPoints::Contains(IDispatch* point) const
	{
		constexpr double kTolerance = 1e-9;
		double p[3];
		if (m_axes.empty() || !PointPosition(point, p))
			return false;
		const Eigen::Vector3d at(p[0], p[1], p[2]);
		return std::any_of(m_axes.begin(), m_axes.end(), [&](const Axis& axis) {
			const Eigen::Vector3d offset = at - axis.center;
			return std::abs(offset.norm() - axis.radius) < kTolerance && offset.cross(axis.normal).norm() < kTolerance;
		});
	}

	void ReadSketchState(ISketch* sketch, const std::string& sketchPid, sld_mcp::v1::SketchState* state)
	{
		state->set_status(SketchStatus(sketch));
		state->set_is_3d(IsSketch3D(sketch));
		SketchItems items;
		items.Load(sketch);
		const ArcAxisPoints hidden(sketch, items);
		int count = 0;
		for (const auto& e : items.All())
		{
			const long status = ItemStatus(e.obj);
			if (status == swFullyConstrained || status == 0 || status == swUnknownConstraint)
				continue;
			if (e.point && hidden.Contains(e.obj))
				continue;
			++count;
			if (state->not_fully_defined_size() < kMaxListedUndefined)
			{
				sld_mcp::v1::SketchItem item;
				if (DescribeSketchItem(e.obj, sketchPid, &item))
					state->add_not_fully_defined()->Swap(&item);
			}
		}
		state->set_not_fully_defined_count(count);
	}

	grpc::Status CheckRefsInSketch(IModelDocExtension* ext,
		const google::protobuf::RepeatedPtrField<sld_mcp::v1::SketchRef>& refs,
		const std::string& sketchPid, const std::string& sketchName, const std::string& where)
	{
		for (int i = 0; i < refs.size(); ++i)
		{
			if (!refs[i].has_item() || refs[i].item().sketch_persist_id() == sketchPid)
				continue;
			// Same sketch, different bytes? Compare by name.
			ATL::CComPtr<IDispatch> obj;
			const grpc::Status status = ResolvePersistId(ext, refs[i].item().sketch_persist_id(), obj);
			const ATL::CComQIPtr<IFeature> other(obj.p);
			const std::string otherName = other ? FeatureName(other) : std::string();
			if (status.ok() && otherName == sketchName)
				continue;
			const std::string prefix = where + ", reference " + std::to_string(i + 1) + ": ";
			if (!status.ok())
				return grpc::Status(status.error_code(), prefix + "its sketch " + status.error_message());
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
				prefix + "that entity is in sketch \"" + otherName + "\", not \"" + sketchName + "\"");
		}
		return grpc::Status::OK;
	}

	std::vector<ATL::CComPtr<ISketchRelation>> SketchRelations(ISketch* sketch, long filter)
	{
		std::vector<ATL::CComPtr<ISketchRelation>> out;
		ATL::CComPtr<ISketchRelationManager> manager;
		ATL::CComVariant list;
		if (FAILED(sketch->get_RelationManager(&manager)) || !manager || FAILED(manager->GetRelations(filter, &list)))
			return out;
		for (const auto& disp : comvariant::ToDispatches(list))
			if (const ATL::CComQIPtr<ISketchRelation> relation(disp.p); relation)
				out.push_back(relation);
		return out;
	}

	SketchItemKey SketchKeyOf(const SketchItems::Entry& e)
	{
		return {e.point ? -1L : e.type, e.id0, e.id1};
	}

	SketchItemKey SketchKeyOf(const sld_mcp::v1::SketchItemRef& ref)
	{
		return {ref.point() ? -1L : static_cast<long>(ref.segment_type()), ref.id0(), ref.id1()};
	}

	std::set<SketchItemKey> SketchKeys(const SketchItems& items)
	{
		std::set<SketchItemKey> keys;
		for (const auto& e : items.All())
			keys.insert(SketchKeyOf(e));
		return keys;
	}

	grpc::Status ResolveItemsSketch(IModelDoc2* doc, IModelDocExtension* ext, const std::string& sketchName,
		const sld_mcp::v1::SketchItemRef& first, ATL::CComPtr<IFeature>& sketchFeature)
	{
		if (!sketchName.empty())
			return FindSketchByName(doc, sketchName, sketchFeature);
		ATL::CComPtr<IDispatch> obj;
		if (const grpc::Status status = ResolvePersistId(ext, first.sketch_persist_id(), obj); !status.ok())
			return grpc::Status(status.error_code(), "the entities' sketch " + status.error_message());
		sketchFeature = ATL::CComQIPtr<IFeature>(obj.p);
		if (!sketchFeature)
			return grpc::Status(grpc::StatusCode::INTERNAL, "a sketch reference didn't resolve to a feature");
		ATL::CComPtr<ISketch> sketch;
		if (grpc::Status status = SketchOf(sketchFeature, sketch); !status.ok())
			return status;
		if (IsSketch3D(sketch))
			return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
				"\"" + FeatureName(sketchFeature) + "\" is a 3D sketch, and this needs a 2D one");
		return grpc::Status::OK;
	}

	bool SelectSketchItems(IModelDoc2* doc, const SketchItems& open,
		const std::vector<sld_mcp::v1::SketchItemRef>& refs, size_t& failed)
	{
		for (size_t i = 0; i < refs.size(); ++i)
		{
			const ATL::CComPtr<IDispatch> obj = open.Find(refs[i]);
			VARIANT_BOOL selected = VARIANT_FALSE;
			if (const ATL::CComQIPtr<ISketchSegment> segment(obj.p); segment)
				segment->Select4(VARIANT_TRUE, nullptr, &selected);
			else if (const ATL::CComQIPtr<ISketchPoint> point(obj.p); point)
				point->Select4(VARIANT_TRUE, nullptr, &selected);
			if (!selected)
			{
				doc->ClearSelection2(VARIANT_TRUE);
				failed = i;
				return false;
			}
		}
		return true;
	}

	void DescribeAddedItems(const SketchItems& items, const std::set<SketchItemKey>& added,
		const std::string& sketchPid, bool withPoints,
		google::protobuf::RepeatedPtrField<sld_mcp::v1::SketchItem>* out)
	{
		std::set<SketchItemKey> segmentPoints;
		std::vector<sld_mcp::v1::SketchItem> points;
		for (const auto& e : items.All())
		{
			sld_mcp::v1::SketchItem item;
			if (!DescribeSketchItem(e.obj, sketchPid, &item))
				continue;
			if (!e.point)
				for (const sld_mcp::v1::SketchItemRef* p : {&item.start_point(), &item.end_point(), &item.center_point()})
					if (p->point())
						segmentPoints.insert(SketchKeyOf(*p));
			if (!added.count(SketchKeyOf(e)))
				continue;
			if (e.point)
				points.push_back(item);
			else
				*out->Add() = item;
		}
		if (withPoints)
			for (const auto& item : points)
				if (!segmentPoints.count(SketchKeyOf(item.ref())))
					*out->Add() = item;
	}

	// Resolves `onPersistId` (a planar face or a reference plane feature), or
	// the standard plane `planeIndex` when it's empty.
	grpc::Status ResolveSketchTarget(IModelDoc2* doc, const std::string& onPersistId, int planeIndex,
		SketchTarget& target)
	{
		if (onPersistId.empty())
			return FindStandardPlane(doc, planeIndex, target.plane);

		ATL::CComPtr<IModelDocExtension> ext;
		if (grpc::Status status = GetExtension(doc, ext); !status.ok())
			return status;
		ATL::CComPtr<IDispatch> obj;
		if (grpc::Status status = ResolvePersistId(ext, onPersistId, obj); !status.ok())
			return status;

		if (const ATL::CComQIPtr<IFace2> face(obj.p); face)
		{
			ATL::CComPtr<ISurface> surface;
			VARIANT_BOOL planar = VARIANT_FALSE;
			if (FAILED(face->IGetSurface(&surface)) || !surface ||
				FAILED(surface->IsPlane(&planar)) || !planar)
				return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
					"that face isn't planar -- sketches need a planar face or a reference plane");
			if (FAILED(face->QueryInterface(IID_PPV_ARGS(&target.faceEntity))) || !target.faceEntity)
				return grpc::Status(grpc::StatusCode::INTERNAL, "face has no IEntity interface");
			target.face = face;
			return grpc::Status::OK;
		}
		if (const ATL::CComQIPtr<IFeature> feature(obj.p); feature)
		{
			ATL::CComBSTR typeName;
			const HRESULT hr = feature->GetTypeName2(&typeName);
			if (FAILED(hr))
				return ComError("IFeature::GetTypeName2", hr);
			if (typeName != L"RefPlane")
				return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
					"\"" + FeatureName(feature) + "\" isn't a reference plane -- sketches need a "
					"planar face or a reference plane");
			target.plane = feature;
			return grpc::Status::OK;
		}
		return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT,
			"that ID isn't a face or a reference plane -- sketches need a planar face or a reference plane");
	}

	// Selects the target and opens a new sketch on it. On failure nothing is
	// left open.
	grpc::Status OpenNewSketch(IModelDoc2* doc, ISketchManager* sketchManager, const SketchTarget& target,
		ATL::CComPtr<ISketch>& sketch)
	{
		HRESULT hr = doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IModelDoc2::ClearSelection2", hr);
		// After a sketch was closed with nothing selected (CloseSketch, so every
		// sketch RPC), the next InsertSketch does nothing, also in another
		// document, and the one after works (seen 2026-10-31; why isn't known).
		for (int attempt = 0; attempt < 2 && !sketch; ++attempt)
		{
			VARIANT_BOOL selected = VARIANT_FALSE;
			hr = target.faceEntity ? target.faceEntity->Select4(VARIANT_FALSE, nullptr, &selected)
			                       : target.plane->Select2(VARIANT_FALSE, 0, &selected);
			if (FAILED(hr))
				return ComError(target.faceEntity ? "IEntity::Select4" : "IFeature::Select2", hr);
			if (!selected)
				return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks wouldn't select the sketch plane");

			// Opens a new sketch on the selected plane or face.
			hr = sketchManager->InsertSketch(VARIANT_TRUE);
			if (FAILED(hr))
				return ComError("ISketchManager::InsertSketch", hr);
			doc->IGetActiveSketch2(&sketch);
		}
		if (!sketch)
		{
			doc->ClearSelection2(VARIANT_TRUE);
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks didn't open a sketch on the plane");
		}
		return grpc::Status::OK;
	}

	HRESULT CloseSketch(IModelDoc2* doc, ISketchManager* sketchManager, bool is3D)
	{
		doc->ClearSelection2(VARIANT_TRUE);
		const HRESULT hr = is3D ? sketchManager->Insert3DSketch(VARIANT_FALSE) : sketchManager->InsertSketch(VARIANT_FALSE);
		VARIANT_BOOL rebuilt = VARIANT_FALSE;
		doc->EditRebuild3(&rebuilt);
		return hr;
	}

	grpc::Status CheckSketchClosed(IModelDoc2* doc, HRESULT closeHr, const std::string& sketchName,
		const std::string& done)
	{
		if (FAILED(closeHr))
			return ComError("ISketchManager::InsertSketch / Insert3DSketch (closing the sketch)", closeHr);
		if (!CheckNoOpenSketch(doc).ok())
			return grpc::Status(grpc::StatusCode::INTERNAL,
				done + ", but SolidWorks left \"" + sketchName + "\" open for editing");
		return grpc::Status::OK;
	}

	std::vector<Eigen::Vector2d> ArcBoundingPoints(const Eigen::Vector2d& center, double radius,
		const Eigen::Vector2d& start, const Eigen::Vector2d& end, bool clockwise)
	{
		std::vector<Eigen::Vector2d> points{start, end};
		const double from = std::atan2(start.y() - center.y(), start.x() - center.x());
		double sweep = std::atan2(end.y() - center.y(), end.x() - center.x()) - from;
		if (clockwise && sweep > 0)
			sweep -= 2 * M_PI;
		if (!clockwise && sweep < 0)
			sweep += 2 * M_PI;
		const Eigen::Vector2d quadrants[] = {{radius, 0.0}, {0.0, radius}, {-radius, 0.0}, {0.0, -radius}};
		for (int i = 0; i < 4; ++i)
		{
			// Whether quadrant i's angle lies on the arc: its turn from the
			// start, the arc's way round, is within the sweep.
			double d = (i * M_PI / 2) - from;
			if (sweep < 0)
				d = -d;
			d = std::fmod(d, 2 * M_PI);
			if (d < 0)
				d += 2 * M_PI;
			if (d <= std::abs(sweep) + 1e-12)
				points.emplace_back(center + quadrants[i]);
		}
		return points;
	}

	// Deletes a (closed) sketch feature, e.g. one left empty by a failed
	// RPC. Best effort.
	void DeleteSketchFeature(IModelDoc2* doc, IFeature* sketchFeature)
	{
		VARIANT_BOOL selected = VARIANT_FALSE;
		if (sketchFeature && SUCCEEDED(sketchFeature->Select2(VARIANT_FALSE, 0, &selected)) && selected)
		{
			doc->EditDelete();
			doc->ClearSelection2(VARIANT_TRUE);
		}
	}

	// Deletes entities drawn into the still-open sketch. Best effort.
	grpc::Status OpenNew3DSketch(IModelDoc2* doc, ISketchManager* sketchManager, ATL::CComPtr<ISketch>& sketch)
	{
		HRESULT hr = doc->ClearSelection2(VARIANT_TRUE);
		if (FAILED(hr))
			return ComError("IModelDoc2::ClearSelection2", hr);
		// Twice, as OpenNewSketch: CloseSketch leaves nothing selected, after
		// which the next InsertSketch may do nothing.
		for (int attempt = 0; attempt < 2 && !sketch; ++attempt)
		{
			hr = sketchManager->Insert3DSketch(VARIANT_TRUE);
			if (FAILED(hr))
				return ComError("ISketchManager::Insert3DSketch", hr);
			doc->IGetActiveSketch2(&sketch);
		}
		if (!sketch)
			return grpc::Status(grpc::StatusCode::INTERNAL, "SolidWorks didn't open a new 3D sketch");
		return grpc::Status::OK;
	}

	bool HasSketchText(ISketch* sketch)
	{
		SketchItems items;
		items.Load(sketch);
		return std::any_of(items.All().begin(), items.All().end(),
			[](const SketchItems::Entry& e) { return !e.point && e.type == swSketchTEXT; });
	}

	void DeleteDrawnEntities(IModelDoc2* doc, const std::vector<ATL::CComPtr<IDispatch>>& entities)
	{
		doc->ClearSelection2(VARIANT_TRUE);
		bool any = false;
		for (const auto& entity : entities)
		{
			VARIANT_BOOL selected = VARIANT_FALSE;
			if (const ATL::CComQIPtr<ISketchSegment> segment(entity.p); segment)
				segment->Select4(VARIANT_TRUE, nullptr, &selected);
			else if (const ATL::CComQIPtr<ISketchPoint> point(entity.p); point)
				point->Select4(VARIANT_TRUE, nullptr, &selected);
			any = any || selected;
		}
		if (any)
			doc->EditDelete();
		doc->ClearSelection2(VARIANT_TRUE);
	}
}
