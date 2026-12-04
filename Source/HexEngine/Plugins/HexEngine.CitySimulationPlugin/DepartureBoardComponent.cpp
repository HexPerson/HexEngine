#include "DepartureBoardComponent.hpp"
#include "TransitLineComponent.hpp"
#include "TransitStopComponent.hpp"
#include "TransitVehicleComponent.hpp"
#include <HexEngine.Core/Entity/Entity.hpp>
#include <HexEngine.Core/Entity/Component/StaticMeshComponent.hpp>
#include <HexEngine.Core/Graphics/Material.hpp>
#include <HexEngine.Core/GUI/Elements/Checkbox.hpp>
#include <HexEngine.Core/GUI/Elements/ComponentWidget.hpp>
#include <HexEngine.Core/GUI/Elements/DragFloat.hpp>
#include <HexEngine.Core/GUI/Elements/DragInt.hpp>
#include <HexEngine.Core/GUI/Elements/LineEdit.hpp>
#include <HexEngine.Core/Scene/Mesh.hpp>
#include <HexEngine.Core/Scene/Scene.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace
{
	constexpr int32_t kAtlasCols = 16;
	constexpr int32_t kAtlasRows = 6;
	constexpr float kCellAspect = 8.0f / 6.0f;		// atlas cell: 6x8 dot pitches
	constexpr float kAutoStopRadius = 40.0f;
	constexpr float kDueSeconds = 30.0f;

	std::string Upper(std::string s)
	{
		for (auto& c : s)
			c = (char)std::toupper((unsigned char)c);
		return s;
	}
}

DepartureBoardComponent::DepartureBoardComponent(HexEngine::Entity* entity) :
	UpdateComponent(entity)
{
}

DepartureBoardComponent::DepartureBoardComponent(HexEngine::Entity* entity, DepartureBoardComponent* copy) :
	UpdateComponent(entity)
{
	if (copy != nullptr)
	{
		_enabled = copy->_enabled;
		_stopName = copy->_stopName;
		_materialPath = copy->_materialPath;
		_textOrigin = copy->_textOrigin;
		_textWidth = copy->_textWidth;
		_columns = copy->_columns;
		_rows = copy->_rows;
		_refreshSeconds = copy->_refreshSeconds;
	}
}

void DepartureBoardComponent::Destroy()
{
	if (!_boardEntityName.empty() && GetEntity() != nullptr && GetEntity()->GetScene() != nullptr)
	{
		if (auto* board = GetEntity()->GetScene()->GetEntityByName(_boardEntityName); board != nullptr && !board->IsPendingDeletion())
			GetEntity()->GetScene()->DestroyEntity(board, false);
	}
	_mesh.reset();
	_material.reset();
	UpdateComponent::Destroy();
}

// ---------------------------------------------------------------------------
// Which stop this board serves
// ---------------------------------------------------------------------------

TransitStopComponent* DepartureBoardComponent::ResolveStop()
{
	auto* scene = GetEntity()->GetScene();
	if (scene == nullptr)
		return nullptr;

	if (!_stopName.empty())
	{
		auto* e = scene->GetEntityByName(_stopName);
		return e != nullptr ? e->GetComponent<TransitStopComponent>() : nullptr;
	}

	// Cached auto pick; re-resolved now and then (stops can be added/renamed).
	_resolveCooldown -= 1.0f;
	if (!_resolvedStop.empty() && _resolveCooldown > 0.0f)
	{
		auto* e = scene->GetEntityByName(_resolvedStop);
		if (auto* stop = e != nullptr ? e->GetComponent<TransitStopComponent>() : nullptr; stop != nullptr)
			return stop;
	}
	_resolveCooldown = 30.0f;
	_resolvedStop.clear();

	const math::Matrix world = GetEntity()->GetWorldTM();
	const math::Vector3 origin = world.Translation();
	math::Vector3 facing = math::Vector3::TransformNormal(math::Vector3(0.0f, 0.0f, 1.0f), world);
	facing.y = 0.0f;
	if (facing.LengthSquared() < 1e-6f)
		return nullptr;
	facing.Normalize();

	std::vector<TransitLineComponent*> lines;
	scene->GetComponents<TransitLineComponent>(lines);
	float best = kAutoStopRadius;
	TransitStopComponent* bestStop = nullptr;
	for (auto* line : lines)
	{
		if (line == nullptr || line->GetMode() != TransitLineComponent::Mode::Train)
			continue;
		for (int32_t i = 0; i < line->GetStopCount(); ++i)
		{
			auto* stop = line->GetStop(i);
			if (stop == nullptr)
				continue;
			math::Vector3 to = stop->GetEntity()->GetWorldTM().Translation() - origin;
			to.y = 0.0f;
			const float d = to.Length();
			if (d >= best || to.Dot(facing) <= 0.0f)
				continue;
			best = d;
			bestStop = stop;
		}
	}
	if (bestStop != nullptr)
		_resolvedStop = bestStop->GetEntity()->GetName();
	return bestStop;
}

// ---------------------------------------------------------------------------
// Arrivals
// ---------------------------------------------------------------------------

float DepartureBoardComponent::EstimateSeconds(TransitLineComponent* line, TransitVehicleComponent* lead, int32_t stopIndex)
{
	if (line == nullptr || lead == nullptr || !line->EnsureTrack())
		return -1.0f;
	const int32_t n = line->GetStopCount();
	const float length = std::max(1.0f, line->GetTrackLength());
	const float cruise = std::max(1.0f, line->GetTrainSpeed());
	const float accelTime = cruise / (2.0f * std::max(0.1f, line->GetTrainAcceleration()));
	const float brakeTime = cruise / (2.0f * std::max(0.1f, line->GetTrainDeceleration()));
	const float dwell = line->GetDwellSeconds();

	auto legDistance = [&](float from, float to, int32_t dir) -> float
	{
		if (line->IsClosedLoop())
		{
			float d = dir >= 0 ? to - from : from - to;
			return std::fmod(std::fmod(d, length) + length, length);
		}
		return std::fabs(to - from);
	};

	int32_t dir = lead->GetDirection() == 0 ? 1 : lead->GetDirection();
	float t = 0.0f;
	float pos = lead->GetTrackDistance();
	int32_t next;
	if (lead->IsDwelling())
	{
		if (lead->GetStopIndex() == stopIndex)
			return 0.0f;
		t += std::max(0.0f, dwell - lead->GetStateTime());
		pos = line->GetStopTrackDistance(lead->GetStopIndex());
		next = line->NextStop(lead->GetStopIndex(), dir);
		t += accelTime;
	}
	else
	{
		next = lead->GetNextStopIndex();
	}

	// Walk the stops ahead until ours: at most one lap (+ one turn-round).
	for (int32_t guard = 0; guard < n * 2 + 2; ++guard)
	{
		const float target = line->GetStopTrackDistance(next);
		t += legDistance(pos, target, dir) / cruise + brakeTime;
		if (next == stopIndex)
			return t;
		t += dwell + accelTime;
		pos = target;
		next = line->NextStop(next, dir);
	}
	return -1.0f;
}

void DepartureBoardComponent::CollectArrivals(TransitStopComponent* stop, std::vector<Arrival>& out) const
{
	out.clear();
	auto* scene = GetEntity()->GetScene();
	if (scene == nullptr || stop == nullptr)
		return;
	const std::string& stopName = stop->GetEntity()->GetName();

	std::vector<TransitVehicleComponent*> vehicles;
	scene->GetComponents<TransitVehicleComponent>(vehicles);
	for (auto* v : vehicles)
	{
		if (v == nullptr || v->GetEntity() == nullptr || v->GetEntity()->IsPendingDeletion() || v->GetLead() != v)
			continue;	// carriages follow their lead
		auto* line = TransitLineComponent::FindLine(scene, v->GetLineEntityName());
		if (line == nullptr || line->GetMode() != TransitLineComponent::Mode::Train)
			continue;
		const int32_t idx = line->FindStopIndex(stopName);
		if (idx < 0)
			continue;
		const float secs = EstimateSeconds(line, v, idx);
		if (secs < 0.0f)
			continue;

		// Where it is heading after this stop.
		std::string dest;
		int32_t dir = v->GetDirection() == 0 ? 1 : v->GetDirection();
		if (line->IsClosedLoop())
		{
			// The direction it will have when it gets here is the same on a loop.
			if (auto* s = line->GetStop(line->NextStop(idx, dir)); s != nullptr)
				dest = s->GetDisplayName();
		}
		else
		{
			// Terminus ahead. NextStop flips d when this stop is an end (the
			// train turns round here), so the terminus is then the other end.
			int32_t d = dir;
			line->NextStop(idx, d);
			const int32_t terminus = d > 0 ? line->GetStopCount() - 1 : 0;
			if (auto* s = line->GetStop(terminus); s != nullptr)
				dest = s->GetDisplayName();
		}
		if (dest.empty())
			dest = line->GetDisplayName();
		out.push_back({ secs, Upper(dest) });
	}
	std::sort(out.begin(), out.end(), [](const Arrival& a, const Arrival& b) { return a.seconds < b.seconds; });
}

std::vector<std::string> DepartureBoardComponent::ComposeRows(TransitStopComponent* stop) const
{
	const int32_t cols = std::clamp(_columns, 8, 64);
	const int32_t rows = std::clamp(_rows, 1, 6);
	std::vector<std::string> out;

	std::vector<Arrival> arrivals;
	CollectArrivals(stop, arrivals);

	const int32_t etaWidth = 5;							// "12MIN" / "  DUE"
	const int32_t destWidth = std::max(1, cols - 2 - 1 - etaWidth);
	for (int32_t r = 0; r < rows; ++r)
	{
		std::string dest = "";
		std::string eta = "";
		if (r < (int32_t)arrivals.size())
		{
			dest = arrivals[r].destination;
			const float s = arrivals[r].seconds;
			if (s < kDueSeconds)
				eta = "DUE";
			else
			{
				const int32_t mins = std::max(1, (int32_t)std::lround(s / 60.0f));
				eta = std::to_string(std::min(mins, 99)) + "MIN";
			}
		}
		else if (r == 0)
		{
			// No train running (editor, or the line is off): say so instead of blanks.
			dest = stop != nullptr ? Upper(stop->GetDisplayName()) : std::string("METRO");
			eta = "--";
		}
		else
		{
			out.push_back(std::string((size_t)cols, ' '));
			continue;
		}
		if ((int32_t)dest.size() > destWidth)
			dest.resize((size_t)destWidth);
		std::string row = std::to_string(r + 1) + " " + dest;
		row.resize((size_t)(cols - etaWidth), ' ');
		std::string etaPadded = std::string((size_t)std::max(0, etaWidth - (int32_t)eta.size()), ' ') + eta;
		row += etaPadded;
		row.resize((size_t)cols, ' ');
		out.push_back(row);
	}
	return out;
}

// ---------------------------------------------------------------------------
// Board geometry
// ---------------------------------------------------------------------------

HexEngine::Entity* DepartureBoardComponent::EnsureBoardEntity()
{
	auto* self = GetEntity();
	auto* scene = self->GetScene();
	if (scene == nullptr)
		return nullptr;
	_boardEntityName = self->GetName() + "_Board";
	if (auto* existing = scene->GetEntityByName(_boardEntityName); existing != nullptr && !existing->IsPendingDeletion())
	{
		if (existing->GetParent() == self && existing->GetComponent<HexEngine::StaticMeshComponent>() != nullptr && _mesh != nullptr)
			return existing;
		scene->DestroyEntity(existing, false);	// a stale one (e.g. from before a reload): rebuild
	}

	if (_material == nullptr)
		_material = HexEngine::Material::Create(fs::path(std::wstring(_materialPath.begin(), _materialPath.end())));
	if (_material == nullptr)
		return nullptr;

	const int32_t cells = std::clamp(_columns, 8, 64) * std::clamp(_rows, 1, 6);
	_mesh = std::make_shared<HexEngine::Mesh>(nullptr, _boardEntityName);
	if (!_mesh->CreateDynamicBuffers((uint32_t)cells * 4u, (uint32_t)cells * 6u))
	{
		_mesh.reset();
		return nullptr;
	}
	_mesh->SetMaterial(_material);

	auto* board = scene->CreateEntity(_boardEntityName);
	if (board == nullptr)
		return nullptr;
	_boardEntityName = board->GetName();	// the scene may have de-duplicated it
	board->SetFlag(HexEngine::EntityFlags::DoNotSave);
	board->SetParent(self, false);
	board->SetPosition(math::Vector3::Zero);
	board->SetRotation(math::Quaternion::Identity);
	auto* renderer = board->AddComponent<HexEngine::StaticMeshComponent>();
	if (renderer == nullptr)
		return board;
	// Emissive text that rebuilds now and then must not trigger GI scene rebuilds.
	renderer->SetExcludeFromGI(true);
	_shownRows.clear();		// force the first upload
	return board;
}

void DepartureBoardComponent::RebuildMesh(const std::vector<std::string>& rows)
{
	auto* board = EnsureBoardEntity();
	if (board == nullptr || _mesh == nullptr)
		return;

	const int32_t cols = std::clamp(_columns, 8, 64);
	const float cw = _textWidth / (float)cols;
	const float ch = cw * kCellAspect;
	const float z = _textOrigin.z;
	const math::Vector3 n(0.0f, 0.0f, 1.0f), t(1.0f, 0.0f, 0.0f);

	std::vector<HexEngine::MeshVertex> verts;
	std::vector<HexEngine::MeshIndexFormat> indices;
	verts.reserve(rows.size() * (size_t)cols * 4);
	indices.reserve(rows.size() * (size_t)cols * 6);
	for (size_t r = 0; r < rows.size(); ++r)
	{
		for (int32_t c = 0; c < cols; ++c)
		{
			int32_t code = c < (int32_t)rows[r].size() ? (unsigned char)rows[r][(size_t)c] : ' ';
			if (code < 32 || code > 127)
				code = '?';
			const int32_t i = code - 32;
			const float u0 = (float)(i % kAtlasCols) / kAtlasCols, u1 = u0 + 1.0f / kAtlasCols;
			const float v0 = (float)(i / kAtlasCols) / kAtlasRows, v1 = v0 + 1.0f / kAtlasRows;
			const float x0 = _textOrigin.x + (float)c * cw, x1 = x0 + cw;
			const float y1 = _textOrigin.y - (float)r * ch, y0 = y1 - ch;
			const auto base = (HexEngine::MeshIndexFormat)verts.size();
			verts.push_back(HexEngine::MeshVertex::Create(math::Vector3(x0, y0, z), n, t, u0, v1));
			verts.push_back(HexEngine::MeshVertex::Create(math::Vector3(x1, y0, z), n, t, u1, v1));
			verts.push_back(HexEngine::MeshVertex::Create(math::Vector3(x1, y1, z), n, t, u1, v0));
			verts.push_back(HexEngine::MeshVertex::Create(math::Vector3(x0, y1, z), n, t, u0, v0));
			for (size_t k = verts.size() - 4; k < verts.size(); ++k)
				verts[k]._bitangent = n.Cross(t);
			indices.insert(indices.end(), { base, (HexEngine::MeshIndexFormat)(base + 1), (HexEngine::MeshIndexFormat)(base + 2),
				base, (HexEngine::MeshIndexFormat)(base + 2), (HexEngine::MeshIndexFormat)(base + 3) });
		}
	}
	if (!_mesh->UpdateDynamicGeometry(verts, indices))
		return;

	// Bounds cover the whole text block (fixed size, so PVS never needs a refresh).
	const float h = ch * (float)std::max<size_t>(1, rows.size());
	dx::BoundingBox aabb;
	dx::BoundingBox::CreateFromPoints(aabb,
		DirectX::XMVectorSet(_textOrigin.x, _textOrigin.y - h, z - 0.01f, 1.0f),
		DirectX::XMVectorSet(_textOrigin.x + _textWidth, _textOrigin.y, z + 0.01f, 1.0f));
	dx::BoundingOrientedBox obb;
	dx::BoundingOrientedBox::CreateFromBoundingBox(obb, aabb);
	_mesh->SetAABB(aabb);
	_mesh->SetOBB(obb);

	if (auto* renderer = board->GetComponent<HexEngine::StaticMeshComponent>(); renderer != nullptr)
	{
		const bool first = _shownRows.empty();
		if (first)
		{
			renderer->SetMesh(_mesh);
			renderer->SetMaterial(_material);
			board->GetScene()->FlushPVS(board);
		}
	}
	_shownRows = rows;
}

// ---------------------------------------------------------------------------

void DepartureBoardComponent::Update(float frameTime)
{
	UpdateComponent::Update(frameTime);
	if (!_enabled || GetEntity() == nullptr || GetEntity()->IsPendingDeletion())
		return;

	_refreshTimer -= frameTime;
	if (_refreshTimer > 0.0f && !_shownRows.empty())
		return;
	_refreshTimer = std::max(0.2f, _refreshSeconds);

	auto* stop = ResolveStop();
	const auto rows = ComposeRows(stop);
	if (rows != _shownRows || _mesh == nullptr)
		RebuildMesh(rows);
}

void DepartureBoardComponent::Serialize(json& data, HexEngine::JsonFile* file)
{
	file->Serialize(data, "_enabled", _enabled);
	file->Serialize(data, "_stopName", _stopName);
	file->Serialize(data, "_materialPath", _materialPath);
	file->Serialize(data, "_textOrigin", _textOrigin);
	file->Serialize(data, "_textWidth", _textWidth);
	file->Serialize(data, "_columns", _columns);
	file->Serialize(data, "_rows", _rows);
	file->Serialize(data, "_refreshSeconds", _refreshSeconds);
}

void DepartureBoardComponent::Deserialize(json& data, HexEngine::JsonFile* file, uint32_t mask)
{
	(void)mask;
	file->Deserialize(data, "_enabled", _enabled);
	file->Deserialize(data, "_stopName", _stopName);
	file->Deserialize(data, "_materialPath", _materialPath);
	file->Deserialize(data, "_textOrigin", _textOrigin);
	file->Deserialize(data, "_textWidth", _textWidth);
	file->Deserialize(data, "_columns", _columns);
	file->Deserialize(data, "_rows", _rows);
	file->Deserialize(data, "_refreshSeconds", _refreshSeconds);
	_resolvedStop.clear();
	_refreshTimer = 0.0f;
	_shownRows.clear();		// layout may have changed: rebuild on the next update
}

bool DepartureBoardComponent::CreateWidget(HexEngine::ComponentWidget* widget)
{
	using namespace HexEngine;
	const int32_t w = widget->GetSize().x - 20;
	new Checkbox(widget, widget->GetNextPos(), Point(w, 18), L"Enabled", &_enabled);
	auto* stop = new LineEdit(widget, widget->GetNextPos(), Point(w, 18), L"Stop (empty = auto)");
	stop->SetValue(std::wstring(_stopName.begin(), _stopName.end()));
	stop->SetDoesCallbackWaitForReturn(false);
	stop->SetOnInputFn([this](LineEdit*, const std::wstring& value) { _stopName = ws2s(value); _resolvedStop.clear(); _shownRows.clear(); });
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Text Left (local X)", &_textOrigin.x, -20.0f, 20.0f, 0.01f, 3);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Text Top (local Y)", &_textOrigin.y, -20.0f, 20.0f, 0.01f, 3);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Text Depth (local Z)", &_textOrigin.z, -5.0f, 5.0f, 0.001f, 3);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Text Width (m)", &_textWidth, 0.1f, 40.0f, 0.01f, 2);
	new DragInt(widget, widget->GetNextPos(), Point(w, 18), L"Columns", &_columns, 8, 64, 1);
	new DragInt(widget, widget->GetNextPos(), Point(w, 18), L"Rows", &_rows, 1, 6, 1);
	new DragFloat(widget, widget->GetNextPos(), Point(w, 18), L"Refresh (s)", &_refreshSeconds, 0.2f, 30.0f, 0.1f, 1);
	return true;
}
