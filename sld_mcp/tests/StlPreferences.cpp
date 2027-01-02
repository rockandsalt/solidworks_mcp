#include "pch.h"
#include "service/PreferenceHelpers.h"
#include <catch2/catch_test_macros.hpp>

namespace
{
	// SolidWorks' STL options as files.md has them: a preset sets the deviation
	// and angle, custom is what it reads when they match none, and the deviation
	// is a size of the model over a whole number.
	struct StlApp
	{
		static constexpr double size = 3.81e-3;
		double deviation = size / 10;
		double angle = 0.5;
		bool failRead = false;
		bool frozen = false;
		int writes = 0;

		long Quality() const
		{
			if (deviation == size / 10 && angle == 0.5) return swSTLQuality_Coarse;
			if (deviation == size / 30 && angle == 0.2) return swSTLQuality_Fine;
			return swSTLQuality_Custom;
		}
		HRESULT GetUserPreferenceIntegerValue(long, long* out) { *out = Quality(); return S_OK; }
		HRESULT GetUserPreferenceDoubleValue(long id, double* out)
		{
			if (failRead) return E_FAIL;
			*out = id == swSTLDeviation ? deviation : angle;
			return S_OK;
		}
		HRESULT SetUserPreferenceIntegerValue(long, long value, VARIANT_BOOL*)
		{
			++writes;
			if (frozen || value == swSTLQuality_Custom) return S_OK;
			deviation = size / (value == swSTLQuality_Coarse ? 10 : 30);
			angle = value == swSTLQuality_Coarse ? 0.5 : 0.2;
			return S_OK;
		}
		HRESULT SetUserPreferenceDoubleValue(long id, double value, VARIANT_BOOL*)
		{
			++writes;
			if (frozen) return S_OK;
			if (id == swSTLDeviation)
				deviation = size / std::floor(size / value);
			else
				angle = value;
			return S_OK;
		}
	};

	sld_mcp::v1::StlExport Custom(double deviation, double angle)
	{
		sld_mcp::v1::StlExport stl;
		stl.set_deviation(deviation);
		stl.set_angle(angle);
		return stl;
	}

	sld_mcp::v1::StlExport Preset(long quality)
	{
		sld_mcp::v1::StlExport stl;
		stl.set_quality(quality);
		return stl;
	}
}

TEST_CASE("the user's STL mesh options come back after any export")
{
	using namespace sld_mcp::service;
	for (const double steps : { 10.0, 30.0, 7.0, 49.0, 191.0 })
		for (const auto& stl : { Preset(swSTLQuality_Coarse), Preset(swSTLQuality_Fine), Custom(5e-6, 0.03) })
		{
			StlApp app;
			app.deviation = StlApp::size / steps;
			app.angle = steps == 10.0 ? 0.5 : 0.2;
			const StlApp before = app;
			{
				std::optional<StlMeshRestore<StlApp>> mesh;
				CHECK(ApplyStlMesh(&app, true, stl, mesh).ok());
				CHECK((stl.has_quality() ? app.Quality() == stl.quality() : StlDeviationTaken(app.deviation, 5e-6)));
				CHECK(mesh->Restore());
			}
			CHECK(app.deviation == before.deviation);
			CHECK(app.angle == before.angle);
		}
}

TEST_CASE("STL mesh options SolidWorks doesn't take are refused")
{
	using namespace sld_mcp::service;
	StlApp app;
	std::optional<StlMeshRestore<StlApp>> mesh;

	SECTION("nothing asked writes nothing")
	{
		CHECK(ApplyStlMesh(&app, false, {}, mesh).ok());
		CHECK_FALSE(mesh.has_value());
		CHECK(app.writes == 0);
	}
	SECTION("a deviation larger than the model, and the user's is put back")
	{
		const auto status = ApplyStlMesh(&app, true, Custom(1e-2, 0.2), mesh);
		CHECK(status.error_message().find("deviation of 10.0") != std::string::npos);
		mesh.reset();
		CHECK(app.Quality() == swSTLQuality_Coarse);
	}
	SECTION("a custom mesh of a document that isn't active")
	{
		CHECK_FALSE(ApplyStlMesh(&app, false, Custom(5e-6, 0.2), mesh).ok());
		CHECK(app.writes == 0);
		CHECK(ApplyStlMesh(&app, false, Preset(swSTLQuality_Fine), mesh).ok());
	}
	SECTION("unreadable options are not overwritten")
	{
		app.failRead = true;
		CHECK_FALSE(ApplyStlMesh(&app, true, Preset(swSTLQuality_Fine), mesh).ok());
		mesh.reset();
		CHECK(app.writes == 0);
	}
	SECTION("ignored writes are noticed, also when putting back")
	{
		app.frozen = true;
		CHECK_FALSE(ApplyStlMesh(&app, true, Preset(swSTLQuality_Fine), mesh).ok());
		app.frozen = false;
		CHECK(WriteInteger(&app, swSTLQuality, swSTLQuality_Fine));
		app.frozen = true;
		CHECK_FALSE(mesh->Restore());
	}
}
