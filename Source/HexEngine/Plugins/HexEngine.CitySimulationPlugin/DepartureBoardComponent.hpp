#pragma once

#include <HexEngine.Core/HexEngine.hpp>

class TransitStopComponent;
class TransitLineComponent;
class TransitVehicleComponent;

// Live departure board for a metro platform sign (Trello: "subway platform signs
// show actual destinations and times").
//
// Put it on the sign entity. It draws a 5x7 LED dot-matrix text block over the
// sign's display face - a runtime child entity ("<sign>_Board", DoNotSave) with a
// dynamic quad mesh: one quad per character cell, UVs into the font atlas of
// _materialPath (16x6 cells, ASCII 32..127). No render-to-texture, so nothing
// draws mid-frame; the mesh only changes when the text does.
//
// Rows: "<n> <DESTINATION>   <ETA>" for the next trains calling at the stop,
// soonest first. DESTINATION = the terminus in the train's direction, or on a
// closed loop the next stop after this one. ETA comes from each lead train's
// position on the track: remaining dwell + leg distances at line speed (plus an
// accel/brake allowance per leg) + dwell at intermediate stops. "DUE" when it is
// in the platform or under 30 s out. Real-time minutes - what the player waits.
//
// _stopName empty = auto: the nearest TransitStopComponent on a TRAIN line whose
// stop lies in front of the display face (local +Z) within 40 m - each sign
// faces its own platform's track.
class DepartureBoardComponent : public HexEngine::UpdateComponent
{
public:
	CREATE_COMPONENT_ID(DepartureBoardComponent);
	DEFINE_COMPONENT_CTOR(DepartureBoardComponent);

	virtual void Destroy() override;
	virtual void Update(float frameTime) override;
	virtual void Serialize(json& data, HexEngine::JsonFile* file) override;
	virtual void Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask = 0) override;
	virtual bool CreateWidget(HexEngine::ComponentWidget* widget) override;

	// The rows as currently shown (for tests / the bridge).
	const std::vector<std::string>& GetRows() const { return _shownRows; }

private:
	struct Arrival { float seconds; std::string destination; };

	TransitStopComponent* ResolveStop();
	void CollectArrivals(TransitStopComponent* stop, std::vector<Arrival>& out) const;
	static float EstimateSeconds(TransitLineComponent* line, TransitVehicleComponent* lead, int32_t stopIndex);
	std::vector<std::string> ComposeRows(TransitStopComponent* stop) const;
	HexEngine::Entity* EnsureBoardEntity();
	void RebuildMesh(const std::vector<std::string>& rows);

	// --- serialised ---
	bool _enabled = true;
	std::string _stopName;							// empty = auto (see above)
	std::string _materialPath = "GameData.Materials/M_DepartureBoard.hmat";
	math::Vector3 _textOrigin = math::Vector3(-1.84f, -0.10f, 0.205f);	// local top-left of the text block
	float _textWidth = 3.68f;						// local width of the text block
	int32_t _columns = 22;
	int32_t _rows = 2;
	float _refreshSeconds = 1.0f;

	// --- runtime ---
	std::string _resolvedStop;
	float _resolveCooldown = 0.0f;
	float _refreshTimer = 0.0f;
	std::vector<std::string> _shownRows;
	std::shared_ptr<HexEngine::Mesh> _mesh;
	std::shared_ptr<HexEngine::Material> _material;
	std::string _boardEntityName;
};
