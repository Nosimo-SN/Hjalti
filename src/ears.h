// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace Canine::Ears
{
	void SetTarget(RE::FormID a_ref);
	// Paired around the existing Character::UpdateAnimation hook. No new hook.
	void BeforeAnimation(RE::Character* a_actor);
	void AfterAnimation(RE::Character* a_actor, float a_delta);
}
