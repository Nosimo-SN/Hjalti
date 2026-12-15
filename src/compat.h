// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// Soft compatibility with other mods: nothing here is a dependency. Each check finds its forms only when that mod is
// loaded and does nothing otherwise.
namespace Canine::Compat
{
	// Game thread, every tick.
	void Update(RE::Actor* a_dog);
}
