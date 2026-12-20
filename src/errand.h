// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

#include "CanineDrivesAPI.h"

// Errands (2026-12-09): the dog sent somewhere with a purpose, by the player ("go find your ball") or by another mod
// through the C API (a quest, a rumor).
//   lead  - he goes ahead of the player at their pace, stops for them when they fall behind, and at the target stays
//           and barks until they come. For any reference in any cell or worldspace (the CD_ErrandQuest Target alias
//           keeps it persistent while the errand runs).
//   fetch - his sphere (see sphere.h): he goes alone, takes it off the ground or out of a container (also out of
//           sight, in an unloaded cell), and brings it back to the player wherever they are. Someone carrying it is
//           never robbed: the fetch turns into a lead to them.
// While an errand runs the other things he does on his own stand aside (as for a run-off).
namespace Canine::Errand
{
	// Game thread. a_id: the id to use (the C API hands one out before the start runs); 0 = a new one. Return the
	// errand's id, or 0 when it couldn't start (the snapshot then shows it FAILED with the reason).
	std::uint32_t StartLead(RE::TESObjectREFR* a_target, float a_radius, std::string a_description, std::uint32_t a_flags,
		std::string_view a_source, std::uint32_t a_id = 0);
	std::uint32_t StartFetchSphere(std::uint32_t a_flags, std::string_view a_source, std::uint32_t a_id = 0);
	bool          Cancel(std::uint32_t a_id, const char* a_result);  // 0 = whatever runs

	bool        Active();  // thread-safe
	std::string Fact();    // thread-safe: what he's about, for his prompt ("" with none)

	void Update(RE::Actor* a_dog);  // game thread, every tick

	// Game thread, debug.set: true when the text was an errand or sphere command.
	//   errand sphere   fetch the sphere now          errand mark   drop a persistent marker where the player stands
	//   errand lead     lead the player to that mark  errand cancel end the running errand
	//   sphere where    log and show where it is      sphere place <hex>  put it into that reference's inventory
	bool ApplyDebugSet(std::string_view a_text);

	// The player's own fetch is kept in the save and carries on after a load (2026-12-20). An errand another mod asked for
	// ends with the load (result "load", sent on the next tick), and what it left on him is cleared.
	constexpr std::uint32_t kRecord = 'ERND';
	void                    Save(SKSE::SerializationInterface* a_intfc);
	void                    LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);
	void                    Revert();
	void                    ResetSession();

	// --- C API (any thread: the requests queue work for the game thread) ---
	bool          ApiGet(std::uint32_t a_ref, CDAPI_ErrandV1& a_out);
	std::uint32_t ApiStartLead(std::uint32_t a_ref, std::uint32_t a_target, float a_radius, const char* a_description, std::uint32_t a_flags);
	std::uint32_t ApiStartFetchSphere(std::uint32_t a_ref, std::uint32_t a_flags);
	bool          ApiCancel(std::uint32_t a_ref, std::uint32_t a_id);
	bool          ApiPlaceSphere(std::uint32_t a_holder);
}
