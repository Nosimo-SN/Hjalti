// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// The dog's life between conversations, and the guard on his voice.
//  - Behavior loop: in quiet moments (no dialogue, no fighting, no menus, the player close by) the decisions
//    model picks what he does next from his drives, and the plugin does it and posts a quiet event.
//  - Leak repair: a spoken line of his with words in it gets a quiet follow-up event saying the words reached
//    only the player's mind, so nobody nearby remembers a talking dog.
namespace Canine::Behavior
{
	void Start();  // kDataLoaded, after the SkyrimNet bridge is up
	void SetTarget(RE::FormID a_ref);
	void SetInGame(bool a_inGame);
	void ResetSession();

	// What the player may have told him to do, read from the words of their line. Any line at all used to count, and "What
	// are you sniffing buddy?" sent him off on a hunt he was neither hungry nor restless enough for (2026-12-14).
	enum class Order { kHunt, kFish, kEat };
	// Any thread: the player's line that sounded like this order, if it came within this long; else "". In lower case,
	// letters only, one space around every word (" go hunt the elk ").
	std::string OrderLine(Order a_order, std::chrono::seconds a_window);
	bool        Ordered(Order a_order, std::chrono::seconds a_window);
}
