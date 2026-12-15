// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

#include "CanineDrivesAPI.h"

// The one sphere (2026-12-09): wherever it is - the player's pack, the dog's jaws, the ground, a chest, someone's
// pockets - Canine Drives knows, keeps it in the save, and removes any second copy that turns up. While it lies in the
// world or sits in a holder, a quest alias (CD_ErrandQuest in SN_Dog.esp: Sphere, Holder) keeps that reference
// persistent, so it isn't cleaned up with its cell and the dog can travel to it while its cell is unloaded.
namespace Canine::Sphere
{
	enum class Where : std::uint32_t
	{
		kUnknown = CDAPI_SPHERE_UNKNOWN,
		kPlayer = CDAPI_SPHERE_PLAYER,
		kDog = CDAPI_SPHERE_DOG,
		kWorld = CDAPI_SPHERE_WORLD,
		kContainer = CDAPI_SPHERE_CONTAINER,
		kActor = CDAPI_SPHERE_ACTOR,
	};

	void Register();                 // kDataLoaded: the container sink
	void Update(RE::Actor* a_dog);   // game thread, every tick (also publishes the snapshot)

	Where              Location();   // game thread
	RE::TESObjectREFR* WorldRef();   // game thread: the sphere lying in the world, while kWorld
	RE::TESObjectREFR* Holder();     // game thread: the container or actor holding it, while kContainer/kActor
	RE::TESObjectREFR* Target();     // game thread: whichever of the two applies, or null

	// Game thread: moves the one sphere into a_holder's inventory from wherever it is (creates it if it never existed).
	bool Place(RE::TESObjectREFR* a_holder);

	std::string Fact(std::string_view a_dog);  // any thread: where his sphere is, for his prompt ("" when the player has it)
	bool        ApiGet(CDAPI_SphereV1& a_out);  // any thread


	constexpr std::uint32_t kRecord = 'SPHR';
	void                    Save(SKSE::SerializationInterface* a_intfc);
	void                    LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);
	void                    Revert();
	void                    ResetSession();
}
