// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// Hjalti's sphere and the "Throw the Sphere" power. The power is a lesser power (favourite it, put it in the
// power slot like a shout); its own effect does nothing. The DLL watches the Shout button while that power is
// selected: hold to wind up, release to throw. The throw drops one sphere from the player's pack at the hand and
// sends it toward the crosshair, faster the longer the button was held (range capped by the top speed).
// Picking up a sphere teaches the power.
namespace Canine::Ball
{
	void Register();      // kDataLoaded: input and container sinks
	void InstallHooks();  // the jaw hook (Character::UpdateAnimation): his mouth held open round the sphere
	void OnGameLoaded();  // kPostLoadGame / kNewGame: teach the power if the player already carries a sphere

	RE::TESBoundObject* Form();  // the sphere's base object (HjaltiBall), or null if SN_Dog.esp lacks it

	// Game thread: shows (or takes away) a copy of the sphere held in the dog's mouth, on his jaw bone. Geometry only, no
	// collision. Idempotent: call it whenever; a rebuilt 3D (a cell change) just gets a new copy on the next call.
	void ShowInMouth(RE::Actor* a_dog, bool a_show);

	// Whether this thrown sphere has come down (its first impact, or its flight watch ended). Any thread.
	bool Landed(RE::FormID a_ref);

	// The sphere most recently thrown, while it lies in the world (0 = none). For Fetch, later. Any thread.
	RE::FormID LastThrown();
}
