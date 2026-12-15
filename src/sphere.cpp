// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "sphere.h"

#include "ball.h"

namespace Canine::Sphere
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto       kPlugin = "SN_Dog.esp"sv;
		constexpr RE::FormID kQuestId = 0x000849;  // CD_ErrandQuest (start game enabled, no script)
		constexpr std::uint32_t kSphereAlias = 0;  // Sphere: the sphere while it lies in the world
		constexpr std::uint32_t kHolderAlias = 1;  // Holder: the container or actor holding it
		constexpr RE::FormID kPlayerId = 0x14;
		constexpr auto       kEnforceEvery = 5s;
		constexpr float      kScanRange = 6000.0f;  // world copies looked for round the player
		constexpr auto       kStrayGrace = 8s;      // an untracked copy seen this long (two scans) is a duplicate

		// Game thread state (the co-save keeps where / ref / holder).
		Where      g_where = Where::kUnknown;
		RE::FormID g_ref = 0;     // the world reference, while kWorld
		RE::FormID g_holder = 0;  // the container / actor, while kContainer / kActor
		RE::FormID g_dog = 0;
		bool       g_questChecked = false;
		Clock::time_point g_nextEnforce{};
		std::unordered_map<RE::FormID, Clock::time_point> g_strays;  // untracked world copies, when first seen
		Where      g_announced = Where::kUnknown;
		RE::FormID g_announcedId = 0;

		// Published for other threads.
		std::mutex     g_lock;
		CDAPI_SphereV1 g_snap{};
		std::string    g_fact;
		bool           g_snapValid = false;

		RE::TESQuest* Quest()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<RE::TESQuest>(kQuestId, kPlugin) : nullptr;
		}

		RE::TESObjectMISC* BallBase()
		{
			const auto form = Ball::Form();
			return form ? form->As<RE::TESObjectMISC>() : nullptr;
		}

		// An alias can't be emptied natively: an unused one holds the player, which costs nothing (no packages, spells or
		// factions on these aliases) and lets the last reference go.
		void Fill(std::uint32_t a_alias, RE::TESObjectREFR* a_ref)
		{
			const auto quest = Quest();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!quest || !player) {
				return;
			}
			if (!quest->IsRunning()) {
				quest->Start();
			}
			quest->ForceRefIntoAlias(a_alias, a_ref ? a_ref : player);
		}

		std::int32_t CountIn(RE::TESObjectREFR* a_ref, RE::TESBoundObject* a_ball)
		{
			if (!a_ref || !a_ball) {
				return 0;
			}
			const auto counts = a_ref->GetInventoryCounts([a_ball](RE::TESBoundObject& a_object) { return &a_object == a_ball; });
			const auto it = counts.find(a_ball);
			return it != counts.end() ? it->second : 0;
		}

		void SendMoved(RE::TESForm* a_sender)
		{
			if (const auto source = SKSE::GetModCallbackEventSource()) {
				SKSE::ModCallbackEvent event{ "CanineDrives_SphereMoved", "", static_cast<float>(g_where), a_sender };
				source->SendEvent(&event);
			}
		}

		void Set(Where a_where, RE::TESObjectREFR* a_ref, RE::TESObjectREFR* a_holder, const char* a_why)
		{
			g_where = a_where;
			g_ref = a_where == Where::kWorld && a_ref ? a_ref->GetFormID() : 0;
			g_holder = (a_where == Where::kContainer || a_where == Where::kActor) && a_holder ? a_holder->GetFormID() : 0;
			Fill(kSphereAlias, a_where == Where::kWorld ? a_ref : nullptr);
			Fill(kHolderAlias, g_holder ? a_holder : nullptr);
			g_strays.clear();
			const char* names[] = { "unknown", "with the player", "in his jaws", "in the world", "in a container", "carried by someone" };
			const auto  shown = a_ref ? a_ref : a_holder;
			const char* holderName = a_holder ? a_holder->GetDisplayFullName() : nullptr;
			logs::info("Sphere: {} ({}){}{}", names[static_cast<std::size_t>(a_where)], a_why, shown ? std::format(" {:08X}", shown->GetFormID()) : ""s,
				holderName && *holderName ? std::format(" {}", holderName) : ""s);
			const RE::FormID id = g_ref ? g_ref : g_holder;
			if (a_where != g_announced || id != g_announcedId) {
				g_announced = a_where;
				g_announcedId = id;
				SendMoved(shown);
			}
		}

		void SetHeldBy(RE::FormID a_container, const char* a_why)
		{
			if (a_container == kPlayerId) {
				Set(Where::kPlayer, nullptr, nullptr, a_why);
			} else if (g_dog && a_container == g_dog) {
				Set(Where::kDog, nullptr, nullptr, a_why);
			} else if (const auto holder = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_container)) {
				Set(holder->As<RE::Actor>() ? Where::kActor : Where::kContainer, nullptr, holder, a_why);
			} else {
				Set(Where::kUnknown, nullptr, nullptr, a_why);
			}
		}

		// The reference of a copy just dropped, when the event didn't carry it: the nearest sphere to where it left.
		RE::TESObjectREFR* NearestCopy(RE::TESObjectREFR* a_near)
		{
			const auto tes = RE::TES::GetSingleton();
			const auto ball = BallBase();
			if (!tes || !ball || !a_near) {
				return nullptr;
			}
			RE::TESObjectREFR* best = nullptr;
			float              bestDistance = 600.0f;
			tes->ForEachReferenceInRange(a_near, 600.0f, [&](RE::TESObjectREFR* a_ref) {
				if (a_ref && a_ref->GetBaseObject() == ball && !a_ref->IsDisabled() && !a_ref->IsDeleted()) {
					const float d = a_ref->GetPosition().GetDistance(a_near->GetPosition());
					if (d < bestDistance) {
						best = a_ref;
						bestDistance = d;
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			return best;
		}

		void RemoveCopies(RE::TESObjectREFR* a_from, std::int32_t a_count, const char* a_why)
		{
			const auto ball = BallBase();
			if (!a_from || !ball || a_count <= 0) {
				return;
			}
			a_from->RemoveItem(ball, a_count, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
			logs::info("Sphere: removed {} extra cop{} from {:08X} ({}): there is only one sphere", a_count, a_count == 1 ? "y" : "ies",
				a_from->GetFormID(), a_why);
		}

		// Container changes come on the game thread. Handled at once, so the tracking never lags the world (the scan
		// below would otherwise take a sphere thrown a moment ago for a duplicate).
		class ContainerSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				const auto ball = BallBase();
				if (!a_event || !ball || a_event->baseObj != ball->GetFormID() || a_event->itemCount <= 0) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto oldId = a_event->oldContainer;
				const auto newId = a_event->newContainer;
				const auto ref = a_event->reference.get();
				if (newId == 0) {
					// Out into the world: thrown, dropped, let go at the player's feet.
					auto dropped = ref.get();
					if (!dropped) {
						dropped = NearestCopy(RE::TESForm::LookupByID<RE::TESObjectREFR>(oldId));
					}
					if (dropped) {
						Set(Where::kWorld, dropped, nullptr, "dropped");
					} else {
						Set(Where::kUnknown, nullptr, nullptr, "dropped, reference not found");
					}
					return RE::BSEventNotifyControl::kContinue;
				}
				// Into an inventory. From nowhere (no old container, no world reference) is a new copy - unless the one
				// sphere was in the world (the dog's grab takes the world one away and adds it to him) or nowhere known.
				const bool fromNowhere = oldId == 0 && !ref;
				if (fromNowhere && g_where != Where::kWorld && g_where != Where::kUnknown) {
					const auto into = RE::TESForm::LookupByID<RE::TESObjectREFR>(newId);
					const auto count = a_event->itemCount;
					SKSE::GetTaskInterface()->AddTask([newId, count] {
						RemoveCopies(RE::TESForm::LookupByID<RE::TESObjectREFR>(newId), count, "appeared from nowhere");
					});
					(void)into;
					return RE::BSEventNotifyControl::kContinue;
				}
				SetHeldBy(newId, oldId == 0 ? "picked up" : "moved");
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		ContainerSink g_sink;

		std::string PlaceOf(RE::TESObjectREFR* a_ref)
		{
			if (!a_ref) {
				return "";
			}
			if (const auto location = a_ref->GetCurrentLocation(); location && location->GetFullName() && *location->GetFullName()) {
				return location->GetFullName();
			}
			const auto cell = a_ref->GetParentCell();
			return cell && cell->GetFullName() ? cell->GetFullName() : "";
		}

		void Copy(char* a_dst, std::size_t a_size, std::string_view a_text)
		{
			const auto n = (std::min)(a_size - 1, a_text.size());
			std::memcpy(a_dst, a_text.data(), n);
			a_dst[n] = '\0';
		}

		void Publish()
		{
			CDAPI_SphereV1 snap{};
			snap.structSize = sizeof(snap);
			snap.apiVersion = CDAPI_VERSION;
			snap.where = static_cast<std::uint32_t>(g_where);
			snap.sphereRefID = g_ref;
			snap.holderRefID = g_where == Where::kPlayer ? kPlayerId : g_where == Where::kDog ? g_dog : g_holder;
			RE::TESObjectREFR* at = g_where == Where::kWorld ? WorldRef() :
			                        (g_where == Where::kContainer || g_where == Where::kActor) ? Holder() :
			                        g_where == Where::kPlayer ? RE::PlayerCharacter::GetSingleton() :
			                        g_where == Where::kDog ? RE::TESForm::LookupByID<RE::TESObjectREFR>(g_dog) : nullptr;
			std::string place;
			std::string holderName;
			if (at) {
				const auto cell = at->GetParentCell();
				snap.cellID = cell ? cell->GetFormID() : 0;
				snap.worldspaceID = at->GetWorldspace() ? at->GetWorldspace()->GetFormID() : 0;
				const auto location = at->GetCurrentLocation();
				snap.locationID = location ? location->GetFormID() : 0;
				const auto pos = at->GetPosition();
				snap.x = pos.x;
				snap.y = pos.y;
				snap.z = pos.z;
				snap.loaded = at->Is3DLoaded() ? 1u : 0u;
				place = PlaceOf(at);
				if (g_where == Where::kContainer || g_where == Where::kActor) {
					const char* name = at->GetDisplayFullName();
					holderName = name && *name ? name : "";
				}
			}
			Copy(snap.place, sizeof(snap.place), place);
			Copy(snap.holderName, sizeof(snap.holderName), holderName);

			std::string fact;
			switch (g_where) {
			case Where::kWorld:
				fact = place.empty() ? "His sphere is lying somewhere out in the world, where it was left." :
				                       std::format("His sphere is lying somewhere around {}, where it was left.", place);
				break;
			case Where::kContainer:
				fact = std::format("His sphere is inside {}{}.", holderName.empty() ? "a container" : holderName,
					place.empty() ? "" : std::format(" in {}", place));
				break;
			case Where::kActor:
				fact = std::format("{} has his sphere{}.", holderName.empty() ? "Someone" : holderName, place.empty() ? "" : std::format(", somewhere around {}", place));
				break;
			case Where::kDog:
				fact = "He has his sphere in his jaws.";
				break;
			default:
				break;
			}
			std::scoped_lock lock(g_lock);
			g_snap = snap;
			g_fact = std::move(fact);
			g_snapValid = true;
		}

		// Every few seconds: one sphere only. The tracked place keeps its one copy; copies anywhere else in the player's
		// pack, the dog's jaws, the holder or lying round the player are removed.
		void Enforce()
		{
			const auto ball = BallBase();
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto dog = g_dog ? RE::TESForm::LookupByID<RE::Actor>(g_dog) : nullptr;
			if (!ball || !player) {
				return;
			}
			const int inPlayer = CountIn(player, ball);
			const int inDog = CountIn(dog, ball);
			// Nothing known yet (an old save, before any event): take what's there.
			if (g_where == Where::kUnknown) {
				if (inPlayer > 0) {
					Set(Where::kPlayer, nullptr, nullptr, "found in the player's pack");
				} else if (inDog > 0) {
					Set(Where::kDog, nullptr, nullptr, "found in his jaws");
				}
			}
			if (g_where == Where::kWorld && !WorldRef()) {
				Set(Where::kUnknown, nullptr, nullptr, "the world copy is gone");
			}
			if ((g_where == Where::kContainer || g_where == Where::kActor) && Holder() && CountIn(Holder(), ball) == 0 && Holder()->Is3DLoaded()) {
				Set(Where::kUnknown, nullptr, nullptr, "the holder no longer has it");
			}
			RemoveCopies(player, g_where == Where::kPlayer ? inPlayer - 1 : inPlayer, "player");
			if (dog) {
				RemoveCopies(dog, g_where == Where::kDog ? inDog - 1 : inDog, "dog");
			}
			if (const auto holder = Holder()) {
				RemoveCopies(holder, CountIn(holder, ball) - 1, "holder");
			}
			// Copies lying about: one seen untracked across two scans goes (a throw a moment ago is tracked already).
			const auto tes = RE::TES::GetSingleton();
			if (!tes || !player->GetParentCell()) {
				return;
			}
			const auto now = Clock::now();
			std::unordered_map<RE::FormID, Clock::time_point> seen;
			std::vector<RE::TESObjectREFR*>                  strays;
			tes->ForEachReferenceInRange(player, kScanRange, [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref || a_ref->GetBaseObject() != ball || a_ref->IsDisabled() || a_ref->IsDeleted() || a_ref->GetFormID() == g_ref) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				if (g_where == Where::kUnknown) {
					Set(Where::kWorld, a_ref, nullptr, "found lying about");
					return RE::BSContainer::ForEachResult::kContinue;
				}
				const auto it = g_strays.find(a_ref->GetFormID());
				const auto first = it != g_strays.end() ? it->second : now;
				seen[a_ref->GetFormID()] = first;
				if (now - first >= kStrayGrace) {
					strays.push_back(a_ref);
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			g_strays = std::move(seen);
			for (const auto stray : strays) {
				if (stray->GetFormID() == g_ref) {
					continue;
				}
				logs::info("Sphere: removed a second sphere lying at {:.0f},{:.0f} ({:08X}): there is only one", stray->GetPositionX(), stray->GetPositionY(),
					stray->GetFormID());
				stray->Disable();
				stray->SetDelete(true);
				g_strays.erase(stray->GetFormID());
			}
		}
	}

	void Register()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESContainerChangedEvent>(&g_sink);
		}
		if (!Quest()) {
			logs::warn("Sphere: CD_ErrandQuest ({:06X}) not found in {}; the sphere won't be kept persistent", kQuestId, kPlugin);
		}
	}

	void Update(RE::Actor* a_dog)
	{
		g_dog = a_dog ? a_dog->GetFormID() : g_dog;
		if (!g_questChecked) {
			g_questChecked = true;
			if (const auto quest = Quest(); quest && !quest->IsRunning()) {
				const bool started = quest->Start();
				logs::info("Sphere: errand quest {}", started ? "started" : "did not start");
			}
			// The aliases are kept in the save with the quest; set them again from the co-save anyway.
			Set(g_where, WorldRef(), Holder(), "after load");
		}
		const auto now = Clock::now();
		if (now >= g_nextEnforce) {
			g_nextEnforce = now + kEnforceEvery;
			Enforce();
		}
		Publish();
	}

	Where Location()
	{
		return g_where;
	}

	RE::TESObjectREFR* WorldRef()
	{
		const auto ref = g_ref ? RE::TESForm::LookupByID<RE::TESObjectREFR>(g_ref) : nullptr;
		return ref && !ref->IsDeleted() && !ref->IsDisabled() ? ref : nullptr;
	}

	RE::TESObjectREFR* Holder()
	{
		const auto ref = g_holder ? RE::TESForm::LookupByID<RE::TESObjectREFR>(g_holder) : nullptr;
		return ref && !ref->IsDeleted() ? ref : nullptr;
	}

	RE::TESObjectREFR* Target()
	{
		switch (g_where) {
		case Where::kWorld:
			return WorldRef();
		case Where::kContainer:
		case Where::kActor:
			return Holder();
		default:
			return nullptr;
		}
	}

	bool Place(RE::TESObjectREFR* a_holder)
	{
		const auto ball = BallBase();
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!a_holder || !ball || !player || a_holder == player) {
			return false;
		}
		const auto dog = g_dog ? RE::TESForm::LookupByID<RE::Actor>(g_dog) : nullptr;
		RE::TESObjectREFR* from = g_where == Where::kPlayer ? player : g_where == Where::kDog ? dog :
		                          (g_where == Where::kContainer || g_where == Where::kActor) ? Holder() : nullptr;
		if (from && from != a_holder && CountIn(from, ball) > 0) {
			from->RemoveItem(ball, 1, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, a_holder);
		} else if (g_where == Where::kWorld && WorldRef()) {
			const auto world = WorldRef();
			g_where = Where::kUnknown;  // so the add below counts as the one sphere, not a copy
			world->Disable();
			world->SetDelete(true);
			a_holder->AddObjectToContainer(ball, nullptr, 1, nullptr);
		} else if (from != a_holder) {
			g_where = Where::kUnknown;
			a_holder->AddObjectToContainer(ball, nullptr, 1, nullptr);
		}
		// The container event has set it; make sure (an actor's AddObjectToContainer sends it too).
		if (g_holder != a_holder->GetFormID()) {
			Set(a_holder->As<RE::Actor>() ? Where::kActor : Where::kContainer, nullptr, a_holder, "placed");
		}
		return true;
	}

	std::string Fact(std::string_view)
	{
		std::scoped_lock lock(g_lock);
		return g_fact;
	}

	bool ApiGet(CDAPI_SphereV1& a_out)
	{
		std::scoped_lock lock(g_lock);
		if (!g_snapValid) {
			return false;
		}
		a_out = g_snap;
		return true;
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc->OpenRecord(kRecord, 1)) {
			return;
		}
		const auto where = static_cast<std::uint32_t>(g_where);
		a_intfc->WriteRecordData(where);
		a_intfc->WriteRecordData(g_ref);
		a_intfc->WriteRecordData(g_holder);
	}

	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version)
	{
		if (a_version != 1) {
			return;
		}
		std::uint32_t where = 0;
		RE::FormID    ref = 0, holder = 0;
		if (!a_intfc->ReadRecordData(where) || !a_intfc->ReadRecordData(ref) || !a_intfc->ReadRecordData(holder)) {
			return;
		}
		RE::FormID resolved = 0;
		g_ref = ref && a_intfc->ResolveFormID(ref, resolved) ? resolved : 0;
		g_holder = holder && a_intfc->ResolveFormID(holder, resolved) ? resolved : 0;
		g_where = where <= static_cast<std::uint32_t>(Where::kActor) ? static_cast<Where>(where) : Where::kUnknown;
	}

	void Revert()
	{
		g_where = Where::kUnknown;
		g_ref = 0;
		g_holder = 0;
	}

	void ResetSession()
	{
		g_questChecked = false;
		g_strays.clear();
		g_nextEnforce = {};
		g_announced = g_where;
		g_announcedId = g_ref ? g_ref : g_holder;
		std::scoped_lock lock(g_lock);
		g_snapValid = false;
	}
}
