// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "compat.h"

namespace Canine::Compat
{
	namespace
	{
		// Thunderchild's Kyne's Sacrifice: a quest (TC_Questline_Quest_KynesSacrifice_Instance) cycles 120 s on and
		// 180 s off, fills an alias with any nearby ActorTypeAnimal that isn't a vanilla dog, a horse or a player
		// teammate, and gives it the Spirit Animal ability (TC_Questline_Spell_Champion4_KynesSacrifice_Marked). Hjalti
		// passes whenever he isn't following (his home sandbox, a run-off), so the mark is taken off him. The alias
		// keeps him until the cycle ends; it has nothing else on it, and its stage-200 RemoveSpell is harmless after this.
		constexpr auto       kThunderchildPlugin = "Thunderchild - Epic Shout Package.esp"sv;
		constexpr RE::FormID kSpiritAnimalSpell = 0x06FBBE;

		RE::SpellItem* SpiritAnimal()
		{
			static bool           looked = false;
			static RE::SpellItem* spell = nullptr;
			if (!looked) {
				looked = true;
				const auto data = RE::TESDataHandler::GetSingleton();
				if (data && data->LookupModByName(kThunderchildPlugin)) {
					spell = data->LookupForm<RE::SpellItem>(kSpiritAnimalSpell, kThunderchildPlugin);
					logs::info("Compat: Thunderchild found, {}", spell ? "Hjalti is kept out of Kyne's Spirit Animal mark" : "but not its Spirit Animal spell");
				}
			}
			return spell;
		}
	}

	void Update(RE::Actor* a_dog)
	{
		if (!a_dog || a_dog->IsDead()) {
			return;
		}
		if (const auto mark = SpiritAnimal(); mark && a_dog->HasSpell(mark)) {
			a_dog->RemoveSpell(mark);
			logs::info("Compat: took Thunderchild's Spirit Animal mark off him");
		}
	}
}
