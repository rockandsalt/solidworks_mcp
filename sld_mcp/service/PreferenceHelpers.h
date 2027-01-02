// Document preference transactions, and SolidWorks' own options changed for one
// call. Kept separate from CAD dispatch so rollback order and failures can be
// exercised without a running SolidWorks instance.
#pragma once
#include "Common.h"
#include <functional>

namespace sld_mcp::service
{
	// SolidWorks' options (ISldWorks), each read back after it's written, since
	// SolidWorks can ignore or change a value: whether it reads as written, or
	// for a double what it reads (NaN: unreadable).
	template <typename App>
	bool WriteToggle(App* app, long id, bool on)
	{
		VARIANT_BOOL now = VARIANT_FALSE;
		app->SetUserPreferenceToggle(id, on ? VARIANT_TRUE : VARIANT_FALSE);
		return SUCCEEDED(app->GetUserPreferenceToggle(id, &now)) && (now != VARIANT_FALSE) == on;
	}

	template <typename App>
	bool WriteInteger(App* app, long id, long value)
	{
		VARIANT_BOOL ok = VARIANT_FALSE;
		long now = 0;
		app->SetUserPreferenceIntegerValue(id, value, &ok);
		return SUCCEEDED(app->GetUserPreferenceIntegerValue(id, &now)) && now == value;
	}

	template <typename App>
	double WriteDouble(App* app, long id, double value)
	{
		VARIANT_BOOL ok = VARIANT_FALSE;
		double now = 0.0;
		app->SetUserPreferenceDoubleValue(id, value, &ok);
		return SUCCEEDED(app->GetUserPreferenceDoubleValue(id, &now)) ? now : std::numeric_limits<double>::quiet_NaN();
	}

	// For DebugView, as the executor's trace: a user's option that stays changed.
	// No std::string: destructors call it, which mustn't throw.
	inline void TraceNotRestored(long preference) noexcept
	{
		char text[96];
		(void)std::snprintf(text, sizeof(text), "sld_mcp couldn't put back SolidWorks' option %ld\n", preference);
		OutputDebugStringA(text);
	}

	inline grpc::Status PreferenceRefused(const std::string& message)
	{
		return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, message);
	}

	// Writes the STL deviation. SolidWorks keeps it as a size of the active
	// document over a whole number, rounded down: writing back the value it reads
	// can lose a step, a hair less doesn't (seen 2027-01-01, files.md).
	template <typename App>
	double WriteStlDeviation(App* app, double deviation)
	{
		return WriteDouble(app, swSTLDeviation, deviation * (1.0 - 1e-9));
	}

	// The steps are wide near the size of the model, and infinite past it.
	inline bool StlDeviationTaken(double now, double wanted) { return std::abs(now - wanted) <= 0.1 * wanted; }

	inline bool StlAngleTaken(double now, double wanted) { return std::abs(now - wanted) <= 1e-4; }

	// Puts the user's STL mesh options back. Together: a quality preset
	// overwrites the deviation and angle, and custom quality can't be set, it's
	// what SolidWorks reads once those two match no preset.
	template <typename App>
	class StlMeshRestore
	{
	public:
		explicit StlMeshRestore(App* app) : m_app(app)
		{
			m_read = SUCCEEDED(app->GetUserPreferenceIntegerValue(swSTLQuality, &m_quality)) &&
				SUCCEEDED(app->GetUserPreferenceDoubleValue(swSTLDeviation, &m_deviation)) &&
				SUCCEEDED(app->GetUserPreferenceDoubleValue(swSTLAngleTolerance, &m_angle));
		}
		~StlMeshRestore()
		{
			if (m_read && !Restore())
				TraceNotRestored(swSTLQuality);
		}
		StlMeshRestore(const StlMeshRestore&) = delete;
		StlMeshRestore& operator=(const StlMeshRestore&) = delete;
		[[nodiscard]] bool Read() const { return m_read; }

		// Whether the options read as they were.
		bool Restore()
		{
			if (m_quality != swSTLQuality_Custom)
				return WriteInteger(m_app, swSTLQuality, m_quality);
			const double deviation = WriteStlDeviation(m_app, m_deviation);
			const double angle = WriteDouble(m_app, swSTLAngleTolerance, m_angle);
			return StlDeviationTaken(deviation, m_deviation) && StlAngleTaken(angle, m_angle);
		}

	private:
		App* m_app;
		bool m_read = false;
		long m_quality = 0;
		double m_deviation = 0.0;
		double m_angle = 0.0;
	};

	// Sets the STL mesh options asked for, each read back; `mesh` puts the
	// user's back. `isActive`: whether the document to export is the active one.
	template <typename App>
	grpc::Status ApplyStlMesh(App* app, bool isActive, const sld_mcp::v1::StlExport& stl,
		std::optional<StlMeshRestore<App>>& mesh)
	{
		if (!stl.has_quality() && !stl.has_deviation() && !stl.has_angle())
			return grpc::Status::OK;
		if (stl.has_deviation() && !isActive)
			return PreferenceRefused("SolidWorks scales the STL deviation to the active document -- open_document this one "
				"first, or use a quality preset");
		mesh.emplace(app);
		if (!mesh->Read())
			return PreferenceRefused("couldn't read SolidWorks' STL options, to put them back after the export");
		if (stl.has_quality() && !WriteInteger(app, swSTLQuality, stl.quality()))
			return PreferenceRefused("SolidWorks didn't take the STL quality (swSTLQuality_e " +
				std::to_string(stl.quality()) + ")");
		if (stl.has_deviation())
			if (const double now = WriteStlDeviation(app, stl.deviation()); !StlDeviationTaken(now, stl.deviation()))
				return PreferenceRefused("SolidWorks can't use an STL deviation of " +
					std::to_string(stl.deviation() * 1000.0) + " mm for a model of this size (it would be " +
					std::to_string(now * 1000.0) + " mm)");
		if (stl.has_angle())
			if (const double now = WriteDouble(app, swSTLAngleTolerance, stl.angle()); !StlAngleTaken(now, stl.angle()))
				return PreferenceRefused("SolidWorks didn't take the STL angle of " + std::to_string(stl.angle()) +
					" rad (it reads " + std::to_string(now) + ")");
		return grpc::Status::OK;
	}

	template <typename Extension>
	grpc::Status ApplyDocumentPreferenceChanges(Extension* ext,
		const sld_mcp::v1::DocumentPreferencesRequest& request, bool& changed)
	{
		changed = false;
		for (const auto& [id, value] : request.set_doubles())
			if (!std::isfinite(value))
				return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "preference double must be finite: " + std::to_string(id));

		static constexpr long none = swDetailingNoOptionSpecified;
		struct Restore { std::string name; std::function<bool()> write; };
		std::vector<Restore> undo;
		auto refused = [&](const std::string& why) {
			std::string failed;
			// Values depend on the modes enabled by toggles: restore in reverse
			// write order, leaving those toggles enabled until their values are back.
			for (auto it = undo.rbegin(); it != undo.rend(); ++it)
				if (!it->write())
					failed += (failed.empty() ? "" : ", ") + it->name;
			changed = !failed.empty();
			return grpc::Status(grpc::StatusCode::FAILED_PRECONDITION, why + (changed
				? " -- couldn't restore " + failed + "; document preferences may remain changed"
				: " -- original preferences were restored"));
		};
		for (const auto& [id, value] : request.set_toggles())
		{
			VARIANT_BOOL old = VARIANT_FALSE;
			VARIANT_BOOL ok = VARIANT_FALSE;
			const std::string what = "toggle " + std::to_string(id);
			if (FAILED(ext->GetUserPreferenceToggle(id, none, &old)))
				return refused("couldn't read original " + what);
			undo.push_back({ what, [ext, id = id, old] {
				VARIANT_BOOL restored = VARIANT_FALSE;
				return SUCCEEDED(ext->SetUserPreferenceToggle(id, none, old, &restored)) && restored;
			} });
			if (FAILED(ext->SetUserPreferenceToggle(id, none, value ? VARIANT_TRUE : VARIANT_FALSE, &ok)) || !ok)
				return refused("SolidWorks refused " + what);
		}
		for (const auto& [id, value] : request.set_integers())
		{
			long old = 0;
			VARIANT_BOOL ok = VARIANT_FALSE;
			const std::string what = "integer " + std::to_string(id);
			if (FAILED(ext->GetUserPreferenceInteger(id, none, &old)))
				return refused("couldn't read original " + what);
			undo.push_back({ what, [ext, id = id, old] {
				VARIANT_BOOL restored = VARIANT_FALSE;
				return SUCCEEDED(ext->SetUserPreferenceInteger(id, none, old, &restored)) && restored;
			} });
			if (FAILED(ext->SetUserPreferenceInteger(id, none, value, &ok)) || !ok)
				return refused("SolidWorks refused " + what);
		}
		for (const auto& [id, value] : request.set_doubles())
		{
			double old = 0.0;
			VARIANT_BOOL ok = VARIANT_FALSE;
			const std::string what = "double " + std::to_string(id);
			if (FAILED(ext->GetUserPreferenceDouble(id, none, &old)))
				return refused("couldn't read original " + what);
			undo.push_back({ what, [ext, id = id, old] {
				VARIANT_BOOL restored = VARIANT_FALSE;
				return SUCCEEDED(ext->SetUserPreferenceDouble(id, none, old, &restored)) && restored;
			} });
			if (FAILED(ext->SetUserPreferenceDouble(id, none, value, &ok)) || !ok)
				return refused("SolidWorks refused " + what);
		}
		changed = !undo.empty();
		return grpc::Status::OK;
	}
}
