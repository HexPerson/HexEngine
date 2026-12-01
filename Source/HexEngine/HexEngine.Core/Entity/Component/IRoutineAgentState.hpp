#pragma once

#include <string>

namespace HexEngine
{
	// Read-mostly view of a city-simulation routine agent (implemented by the
	// CitySimulation plugin's RoutineAgentComponent), so game code can ask where
	// an NPC is in its day without linking the plugin. Look it up with
	// Entity::GetComponentDerived<IRoutineAgentState>() (a dynamic_cast cross-cast).
	class IRoutineAgentState
	{
	public:
		virtual ~IRoutineAgentState() = default;

		// Venue entity the agent has ARRIVED at and is staying at (its workplace,
		// home or a visited venue); empty while travelling or before its first
		// arrival.
		virtual const std::string& GetSettledVenueName() const = 0;
		virtual const std::string& GetHomeEntityName() const = 0;
		virtual const std::string& GetAssignedWorkplaceEntityName() const = 0;

		// True when the agent's assigned workplace offers `tag` as a visitor
		// service (e.g. "Food" for a takeaway kitchen). Case-insensitive.
		virtual bool WorkplaceOffersService(const std::string& tag) const = 0;

		// Hold the agent at its current venue: while held and settled it keeps
		// pottering on site and starts no new trip (schedule changes wait). Used
		// e.g. to keep a job's pickup NPC findable until the player collects.
		virtual void SetHeldAtVenue(bool held) = 0;
		virtual bool IsHeldAtVenue() const = 0;

		// Freeze the agent where it stands (e.g. while the player talks to it):
		// navigation stops mid-path, its routine clock and walk timeouts don't
		// advance, and it idles. Releasing resumes the same trip.
		virtual void SetConversationPaused(bool paused) = 0;
		virtual bool IsConversationPaused() const = 0;
		// Planning: will the agent's day put it at its post (its workplace, or home
		// when it has none) at game hour `hour`? From the schedule (with the same
		// per-agent jitter the routine system applies) or the workplace's shifts.
		// Lets game code post a job for later in the day that the sender will be
		// there for. Declared last so existing vtable slots don't move.
		virtual bool IsScheduledAtPost(float hour) const { (void)hour; return true; }

		// ---- Errands: a game-driven trip (e.g. a courier run for the player's
		// company). The agent travels to `targetEntityName` (its entry: the
		// nearest navmesh point to it) - by road when `drive` and it can get a
		// vehicle (its preferred vehicle prefab, its own car), otherwise on foot -
		// and its schedule resumes once it is there (normally taking it back to
		// its post). One errand at a time; a new request replaces a queued one.
		// Declared after IsScheduledAtPost so existing vtable slots don't move.
		enum ErrandStatus : int32_t
		{
			kErrandNone = 0,      // nothing requested (or cleared)
			kErrandQueued,        // waiting for the current trip to end
			kErrandUnderway,      // on the way
			kErrandArrived,       // got there (stays until ClearErrand)
			kErrandFailed,        // gave up (no route, timed out) - stays until ClearErrand
		};
		virtual bool RequestErrand(const std::string& targetEntityName, bool drive) { (void)targetEntityName; (void)drive; return false; }
		virtual ErrandStatus GetErrandStatus() const { return kErrandNone; }
		// Forget the errand: a queued one is dropped; one underway carries on but
		// is no longer reported.
		virtual void ClearErrand() {}
	};
}
