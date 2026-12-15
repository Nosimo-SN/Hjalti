// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#pragma once

// Popups through Magelight UI (ships with SeverActions), driven through its Papyrus globals so there is no link-time
// dependency. Our page: Data/Magelight/CanineDrives/views/toast/index.html, a transparent click-through HUD view.
// Without Magelight, a toast falls back to a top-left notification.
namespace Canine::Magelight
{
	void OnGameLoaded();  // game thread: find or create the toast view (views last for the game session)

	// Game thread. kicker: the small line above (e.g. "Power added"); body may be empty.
	void Toast(std::string a_kicker, std::string a_title, std::string a_body);

	// Game thread. The throw's wind-up meter: shows and fills itself from a_delayMs to a_fullMs after the press;
	// ChargeEnd flashes it and fades it out. Nothing without Magelight.
	void ChargeStart(int a_delayMs, int a_fullMs);
	void ChargeEnd();
}
