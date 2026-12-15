// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

#include "CanineDrivesAPI.h"
#include "settings.h"

// Run-off (docs/run-off-design.md): now and then the dog slips away from the player, travels to an inn (later also a
// farm or a Khajiit caravan), hangs about there, and later comes looking for the player, who has to recruit him again.
// Step 1 (2026-11-21): the trip. Step 2 (2026-11-22): after Run-off: Days Away he comes looking for the player, greets
// them and waits to be recruited; if they walk off without him, he gives up and heads off somewhere new. Started by
// debug.set until the trigger is built:
//   runoff [<place>]  he leaves now for that inn (a random inn or named spot without)
//   runoff spot [<text>] he leaves now for a named spot (whose name has the text in it, if given)
//   runoff spots      logs the named spots: SkyrimNet Places named HJ_... (the user's marks) or shipped hjalti_* ones
//   runoff seek       he stops loitering and comes looking for the player now
//   runoff end        as if the player had recruited him: the run-off is cleared, he stays where he is
//   runoff recover    cleared, moved behind the player and made a follower again (SeverActions)
//   runoff where      logs and notifies his phase, destination and cell
//   runoff restless   logs the trigger: days since he came back, restlessness, the next roll's chance
//   runoff urge       he gets the urge now: he slips away the next time the player isn't watching
namespace Canine::RunOff
{
	enum class Phase : std::uint8_t
	{
		kNone,
		kTravelling,  // on his way to the destination
		kLoitering,   // hanging about there
		kSeeking,     // on his way back to the player
		kGreeting,    // found them: the greet is running
		kWaiting,     // stays where he met them until he's recruited, or gives up when they leave
	};

	// Game thread, every tick.
	void Update(RE::Actor* a_dog, const Settings& a_settings);

	// Whether a run-off is under way (any phase): the watchdog, roams and the behavior loop leave him alone.
	bool Active();

	// Where he is in it, for his prompt (empty when not away). Thread-safe.
	std::string Fact();

	// Game thread, debug.set: true when the text was a runoff command.
	bool ApplyDebugSet(std::string_view a_text);

	void ResetSession();

	// kDataLoaded: listens for the spoken commands, the three player dialogue lines on him in SN_Dog.esp ("Follow me,
	// boy.", "Stay here, boy.", "Go home, boy."); SeverActions' follower manager carries them out (see runoff.cpp).
	void RegisterCommands();

	// Game thread: SeverActions takes him off its follower list (a deliberate exit, so its catch-up doesn't teleport him
	// back) or puts him on it again. Errands use it for trips away from the player.
	void SetFollower(RE::Actor* a_dog, bool a_follow);

	// --- C API (any thread) ---
	// The travel snapshot Update publishes: false until there is one, or for another reference.
	bool ApiTravel(std::uint32_t a_ref, CDAPI_TravelV1& a_out);
	// Queued for the game thread; false when the reference isn't the tracked dog (or the request can't apply).
	bool ApiRequestReturn(std::uint32_t a_ref);
	bool ApiRequestTravel(std::uint32_t a_ref, std::uint32_t a_target, const char* a_name);

	// Co-save.
	constexpr std::uint32_t kRecord = 'RNOF';
	constexpr std::uint32_t kTriggerRecord = 'RNOT';  // the trigger's clock and restlessness, kept while he's home too
	void                    Save(SKSE::SerializationInterface* a_intfc);
	bool                    LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_type, std::uint32_t a_version);
	void                    Revert();
}
