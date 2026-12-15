// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// Something foul he rolled in (the RollInSomething action, 2026-11-17). One level, 0-100: a roll sets it high, it fades
// with game time (about a day and a half from reeking to gone), and a swim washes most of it out. His prompt gets a
// plain fact that weakens as it fades; whether he's proud of it or not is his own business. Saved in the co-save.
namespace Canine::Stink
{
	// Game thread: he rolled in it. a_what: what he rolled in, as the model named it ("a dead fish"), or "".
	void Rolled(std::string a_what);
	// Game thread, from the tick: the fade with game time, and the wash while he swims.
	void Update(RE::Actor* a_dog);
	// Any washing that isn't a swim (bathing, grooming, later): takes a_amount (0-100) off. Game thread.
	void Wash(float a_amount, const char* a_why);
	float Level();  // thread-safe
	// His coat's smell for his prompt ("" when clean). Thread-safe.
	std::string Fact(std::string_view a_name);

	// --- co-save (game thread) ---
	inline constexpr std::uint32_t kRecord = 'STNK';
	void Save(SKSE::SerializationInterface* a_intfc);
	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version);
	void Revert();
}
