// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// Hjalti's settings book: a Magelight UI page (Data/Magelight/Hjalti/views/settings) opened from a "Hjalti" card in
// Magelight's mod list (Magelight 1.11+). SkyrimNet's plugin settings can only be read, so what the book changes is
// kept in a file of our own (My Games/.../SKSE/CanineDrives/settings.json) and laid over the dashboard's values.
// Whichever side was changed last wins: a book value stands until that setting is changed in the dashboard.
// Without Magelight there is no book and the dashboard is the only settings page, as before.
namespace Canine::SettingsPage
{
	// Call once at kDataLoaded.
	void Start();

	// The book's value for a settings path, when it has one that still stands. Any thread.
	std::optional<std::string> Override(const std::string& a_path);

	// The tracked dog's reference (0 = none yet), for the Debug tab's "where he is" block. Any thread.
	void SetDog(RE::FormID a_ref);

	// True once after the book changed something, so the settings are read again at once.
	bool TakeChanged();
}
