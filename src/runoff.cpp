// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "runoff.h"
#include "errand.h"

#include "actions.h"
#include "bridge.h"
#include "inputs.h"
#include "notify.h"
#include "soundcues.h"
#include "sphere.h"

#include <mutex>
#include <random>

#include <nlohmann/json.hpp>

namespace Canine::RunOff
{
	namespace
	{
		constexpr auto kPlugin = "SN_Dog.esp"sv;
		// SN_Dog.esp records (docs/run-off-design.md, ESP changes). Check these after the records are written.
		constexpr RE::FormID kTargetKeyword = 0x82E;  // CD_RunOffTargetKW: the linked ref both packages aim at
		constexpr RE::FormID kTravelPackage = 0x82F;  // CD_RunOffTravel: run to the linked ref
		constexpr RE::FormID kSandboxPackage = 0x830; // CD_RunOffSandbox: sandbox round the linked ref

		// Below the roams' 100, so a greet, play or hunt that runs while he's away wins for its moment and then gives
		// the run-off its package back.
		constexpr std::int32_t kPriority = 90;
		constexpr float        kArrived = 400.0f;  // this close to the spot (same worldspace) and he's there

		constexpr auto       kSeverPlugin = "SeverActions.esp"sv;
		constexpr RE::FormID kSeverManager = 0x000D62;  // the quest SeverActions_FollowerManager is on
		constexpr auto       kSeverScript = "SeverActions_FollowerManager"sv;

		struct Place
		{
			std::string_view key;    // for debug.set
			std::string_view name;   // for his prompt
			std::string_view where;  // "in Whiterun"
			RE::FormID       ref;    // Skyrim.esm: the inn's outside door
		};
		// The outside door of each inn (the interior's door leads to it), 2026-11-21.
		constexpr std::array<Place, 15> kPlaces{ {
			{ "banneredmare", "the Bannered Mare", "in Whiterun", 0x01A6F4 },
			{ "sleepinggiant", "the Sleeping Giant Inn", "in Riverwood", 0x013424 },
			{ "winkingskeever", "the Winking Skeever", "in Solitude", 0x037F25 },
			{ "silverblood", "the Silver-Blood Inn", "in Markarth", 0x016E3B },
			{ "candlehearth", "Candlehearth Hall", "in Windhelm", 0x016964 },
			{ "beeandbarb", "the Bee and Barb", "in Riften", 0x042279 },
			{ "moorside", "the Moorside Inn", "in Morthal", 0x0177AF },
			{ "windpeak", "the Windpeak Inn", "in Dawnstar", 0x017636 },
			{ "frozenhearth", "the Frozen Hearth", "in Winterhold", 0x0177FB },
			{ "deadmansdrink", "the Dead Man's Drink", "in Falkreath", 0x017762 },
			{ "frostfruit", "the Frostfruit Inn", "in Rorikstead", 0x0177D1 },
			{ "braidwood", "the Braidwood Inn", "in Kynesgrove", 0x0177A5 },
			{ "nightgate", "the Nightgate Inn", "on the road to Windhelm", 0x017786 },
			{ "oldhroldan", "Old Hroldan Inn", "in the Reach", 0x01762F },
			{ "vilemyr", "the Vilemyr Inn", "in Ivarstead", 0x017797 },
		} };

		struct State
		{
			Phase        phase = Phase::kNone;
			std::int32_t place = -1;
			float        leftDay = 0.0f;     // game days (GameDaysPassed) when he left
			float        arrivedDay = 0.0f;  // and when he got there
			float        boost = 0.0f;       // SpeedMult we added (permanent modifier; it's in the save, so is this)
			float        aggression = -1.0f; // his base Aggression before we calmed him; -1 = untouched
			float        nearDay = 0.0f;     // waiting: when the player was last close by
			// SeverActions' off-screen life (2026-11-22: it wrote him a day at Skystone, his SeverActions home, while he was at
			// the Sleeping Giant). What it had before the run-off, put back at the end.
			bool         remembered = false;  // savedHome/savedExcluded read from SeverActions
			bool         savedExcluded = false;
			std::string  savedHome;
			// v5 (2026-11-22): a spot named in SkyrimNet's Places instead of an inn (place is -1 then): its key, and the
			// persistent marker we made there for his packages.
			std::string  spotKey;
			RE::FormID   spotMarker = 0;
			// v6 (2026-12-06, the C API's CDAPI_RequestTravel): a reference another mod sent him to (place is -1 then), the
			// name it gave the place, and whether he stays there until asked to move (no return of his own accord).
			RE::FormID   customRef = 0;
			std::string  customName;
			bool         held = false;
			float        sinceDay = 0.0f;    // when the current phase began
		};
		State                  g_state;  // game thread (and the co-save callbacks)
		struct Trigger
		{
			float backDay = 0.0f;       // when he last came back (0 = never yet: set to the first day he's tracked)
			float restlessness = 0.0f;  // percent added to the next roll
			float nextRollDay = 0.0f;   // the next roll is due once the game time passes this
			bool  urge = false;         // rolled: waiting for an unseen moment
			std::uint32_t trips = 0;    // times he has come back from a wander
			// v3 (2026-12-06), for the C API:
			std::uint32_t tripId = 0;   // counts the trips he has set off on (CDAPI_TravelV1.tripID)
			bool  everFollowed = false; // he has been the player's follower at some point
		};
		Trigger g_trigger;
		float   g_sessionDay = -1.0f;  // game time at this session's first tick (no rolls within an hour of a load)
		constexpr float kHour = 1.0f / 24.0f;
		constexpr float kUnseenRange = 600.0f;  // he's at least this far off (he only goes from outdoors)...
		constexpr float kViewHalfAngle = 70.0f;  // ...and outside the player's view, or out of their line of sight

		// He can go now: loaded, nothing going on, and outdoors in Skyrim (his trips start only there since 2026-11-26).
		std::atomic_bool       g_active{ false };  // g_state.phase != kNone, for other threads (SkyrimNet action checks)
		RE::ActorHandle        g_dog;
		bool                   g_applied = false;  // this session's package override is on
		std::optional<std::chrono::steady_clock::time_point> g_checkPackageAt;  // log what he runs a moment after applying
		// SeverActions' unregister runs a moment after the start, and a load takes a moment to settle: no "he was
		// recruited" check before this.
		std::chrono::steady_clock::time_point g_recruitCheckFrom{};
		std::chrono::steady_clock::time_point g_nextAim{};  // seeking: re-aim at the player now and then
		RE::ObjectRefHandle    g_marker;  // waiting: the spot he waits at (made where he met the player)

		constexpr float kSeeRange = 1500.0f;     // seeking: this close (and in sight) and he has found the player
		constexpr float kStayRange = 3000.0f;    // waiting: the player farther than this has left him
		constexpr float kGiveUpDays = 1.0f / 24.0f;  // ...for an hour
		constexpr auto  kRecruitGrace = std::chrono::seconds(20);
		constexpr auto  kAimEvery = std::chrono::seconds(10);
		constexpr RE::FormID kXMarker = 0x00003B;  // Skyrim.esm XMarker
		constexpr RE::FormID kXMarkerHeading = 0x000034;  // Skyrim.esm XMarkerHeading
		std::mutex             g_factLock;
		std::string            g_fact;
		// The C API's travel snapshot (CDAPI_GetTravel), published every tick; any thread reads it under the lock.
		std::mutex             g_travelLock;
		CDAPI_TravelV1         g_travel{};
		bool                   g_travelPublished = false;
		std::atomic<RE::FormID> g_dogId{ 0 };  // the tracked dog, for the API's request checks on other threads
		std::atomic_bool       g_withPlayer{ false };  // he's following the player, as of the last tick
		struct LastSeen
		{
			std::string name;
			RE::FormID  id = 0;
		};
		LastSeen g_lastSeen;  // the last named location he was seen in this session (game thread)

		void SetPhase(Phase a_phase)
		{
			g_state.phase = a_phase;
			g_state.sinceDay = RE::Calendar::GetSingleton() ? RE::Calendar::GetSingleton()->GetDaysPassed() : 0.0f;
		}

		float Today()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? calendar->GetDaysPassed() : 0.0f;
		}

		const Place* Inn()
		{
			return g_state.place >= 0 && g_state.place < static_cast<std::int32_t>(kPlaces.size()) ? &kPlaces[g_state.place] : nullptr;
		}

		RE::TESObjectREFR* Spot(const Place& a_place)
		{
			return RE::TESForm::LookupByID<RE::TESObjectREFR>(a_place.ref);  // Skyrim.esm: the ID is the runtime ID
		}

		// -- Named spots (2026-11-22) ----------------------------------------------------------------------------------
		// Places the user marks in SkyrimNet's Places page (Settings > History > Places) with an HJ_ prefix while playing,
		// shipped later in our plugin's places/ folder as hjalti_* records with the prefix stripped. Hunting camps and
		// the like: he can run off to any of them as well as to the inns.
		struct NamedSpot
		{
			std::string      key;   // "<source>/<id or key>", what the co-save keeps
			std::string      name;  // HJ_ stripped
			RE::TESForm*     space = nullptr;  // an interior cell, or the worldspace outdoors
			RE::NiPoint3     pos;
			RE::BGSLocation* owner = nullptr;
		};
		std::optional<NamedSpot> g_spot;        // the one g_state.spotKey names, once looked up
		RE::ObjectRefHandle      g_spotMarker;  // our persistent marker at it (g_state.spotMarker)

		// His name for the place: HJ_ stripped (the user's own marks), or a shipped hjalti_* record as named. None if
		// it isn't one of his.
		std::optional<std::string> HisName(const nlohmann::json& a_place)
		{
			const auto name = a_place.value("name", ""s);
			const auto id = a_place.value("id", ""s);
			if (name.size() > 3 && (name[0] == 'H' || name[0] == 'h') && (name[1] == 'J' || name[1] == 'j') && (name[2] == '_' || name[2] == ' ')) {
				const auto start = name.find_first_not_of(" _", 3);
				return start == std::string::npos ? std::optional<std::string>{} : name.substr(start);
			}
			if (id.starts_with("hjalti_") && !name.empty()) {
				return name;
			}
			return std::nullopt;
		}

		// A form from SkyrimNet's JSON: a runtime FormID number, or "Plugin.esp|0x123456".
		RE::TESForm* FormFrom(const nlohmann::json& a_value)
		{
			try {
				if (a_value.is_number_integer()) {
					return RE::TESForm::LookupByID(a_value.get<RE::FormID>());
				}
				if (!a_value.is_string()) {
					return nullptr;
				}
				const auto text = a_value.get<std::string>();
				const auto pipe = text.find('|');
				if (pipe == std::string::npos) {
					return RE::TESForm::LookupByID(static_cast<RE::FormID>(std::stoul(text, nullptr, 16)));
				}
				const auto data = RE::TESDataHandler::GetSingleton();
				const auto id = static_cast<RE::FormID>(std::stoul(text.substr(pipe + 1), nullptr, 16));
				return data ? data->LookupForm(id, text.substr(0, pipe)) : nullptr;
			} catch (...) {
				return nullptr;
			}
		}

		std::vector<NamedSpot> ListSpots()
		{
			std::vector<NamedSpot> spots;
			const auto json = nlohmann::json::parse(Bridge::ListPlaces(), nullptr, false);
			if (!json.is_array()) {
				return spots;
			}
			for (const auto& place : json) {
				try {
					if (!place.is_object()) {
						continue;
					}
					const auto name = HisName(place);
					if (!name) {
						continue;
					}
					NamedSpot spot;
					auto id = place.value("id", ""s);
					if (id.empty()) {
						id = place.value("key", ""s);
					}
					spot.key = place.value("source", ""s) + "/" + id;
					spot.name = *name;
					spot.space = place.contains("space") ? FormFrom(place["space"]) : nullptr;
					const auto owner = place.contains("ownerLocation") ? FormFrom(place["ownerLocation"]) : nullptr;
					spot.owner = owner ? owner->As<RE::BGSLocation>() : nullptr;
					spot.pos = { place.value("x", 0.0f), place.value("y", 0.0f), place.value("z", 0.0f) };
					if (!spot.space || !(spot.space->Is(RE::FormType::Cell) || spot.space->Is(RE::FormType::WorldSpace))) {
						logs::info("Run-off: named spot '{}' isn't in this game (its cell or worldspace is missing); skipped", spot.name);
						continue;
					}
					spots.push_back(std::move(spot));
				} catch (...) {
					continue;
				}
			}
			return spots;
		}

		// Moves a reference to a position in a cell or worldspace, loaded or not (TESObjectREFR::MoveTo_Impl, private in
		// CommonLib). Outdoors it goes in the worldspace's persistent cell, where an unloaded persistent ref lives.
		void MoveRef(RE::TESObjectREFR* a_ref, RE::TESForm* a_space, const RE::NiPoint3& a_pos)
		{
			RE::TESObjectCELL* cell = a_space->As<RE::TESObjectCELL>();
			RE::TESWorldSpace* world = a_space->As<RE::TESWorldSpace>();
			if (world) {
				cell = world->persistentCell;
			}
			if (!cell) {
				return;
			}
			using func_t = void(RE::TESObjectREFR*, const RE::ObjectRefHandle&, RE::TESObjectCELL*, RE::TESWorldSpace*, const RE::NiPoint3&, const RE::NiPoint3&);
			static REL::Relocation<func_t> func{ RELOCATION_ID(56227, 56626) };
			const auto handle = a_ref->CreateRefHandle();
			func(a_ref, handle, cell, world, a_pos, RE::NiPoint3{});
		}

		void DropSpotMarker()
		{
			RE::TESObjectREFR* marker = g_spotMarker.get().get();
			if (!marker && g_state.spotMarker) {
				marker = RE::TESForm::LookupByID<RE::TESObjectREFR>(g_state.spotMarker);
			}
			if (marker) {
				marker->Disable();
				marker->SetDelete(true);
			}
			g_spotMarker = {};
			g_state.spotMarker = 0;
		}

		std::int32_t RandomInn();

		// The spot g_state.spotKey names. Gone (unmarked, its plugin removed): he heads for an inn instead.
		const NamedSpot* CurrentSpot()
		{
			if (g_state.spotKey.empty()) {
				return nullptr;
			}
			if (g_spot && g_spot->key == g_state.spotKey) {
				return &*g_spot;
			}
			for (auto& spot : ListSpots()) {
				if (spot.key == g_state.spotKey) {
					g_spot = std::move(spot);
					return &*g_spot;
				}
			}
			g_state.place = RandomInn();
			logs::warn("Run-off: the named spot '{}' is gone; he heads for {} instead", g_state.spotKey, kPlaces[g_state.place].name);
			g_state.spotKey.clear();
			g_spot.reset();
			DropSpotMarker();
			return nullptr;
		}

		// Our marker at the spot, made (persistent, so his packages find it unloaded) and put there as needed.
		RE::TESObjectREFR* SpotMarker(RE::Actor* a_dog, const NamedSpot& a_spot)
		{
			RE::TESObjectREFR* marker = g_spotMarker.get().get();
			if (!marker && g_state.spotMarker) {
				marker = RE::TESForm::LookupByID<RE::TESObjectREFR>(g_state.spotMarker);
				g_spotMarker = marker ? marker->CreateRefHandle() : RE::ObjectRefHandle{};
			}
			if (!marker) {
				const auto         base = RE::TESForm::LookupByID<RE::TESBoundObject>(kXMarkerHeading);
				// He may be unloaded (a trip to an inn taken over from an older save): the player always has a loaded cell.
				RE::TESObjectREFR* anchor = a_dog && a_dog->Is3DLoaded() ? static_cast<RE::TESObjectREFR*>(a_dog) : RE::PlayerCharacter::GetSingleton();
				const auto         made = base && anchor ? anchor->PlaceObjectAtMe(base, true) : RE::NiPointer<RE::TESObjectREFR>{};
				if (!made) {
					logs::warn("Run-off: couldn't make a marker for '{}'", a_spot.name);
					return nullptr;
				}
				marker = made.get();
				g_spotMarker = marker->CreateRefHandle();
				g_state.spotMarker = marker->GetFormID();
			}
			const auto cell = a_spot.space->As<RE::TESObjectCELL>();
			const auto world = a_spot.space->As<RE::TESWorldSpace>();
			const bool there = (cell ? marker->GetParentCell() == cell : marker->GetWorldspace() == world) &&
			                   marker->GetPosition().GetDistance(a_spot.pos) < 1.0f;
			if (!there) {
				MoveRef(marker, a_spot.space, a_spot.pos);
				logs::info("Run-off: marker {:08X} put at '{}' ({:.0f},{:.0f},{:.0f} in {:08X})", marker->GetFormID(), a_spot.name, a_spot.pos.x,
					a_spot.pos.y, a_spot.pos.z, a_spot.space->GetFormID());
			}
			return marker;
		}

		// Inside an inn (the user, 2026-12-19): where its outside door lets people in, so he sandboxes in the common room.
		// Aimed at the door itself he stood with his nose against it. None if the door's other side can't be found.
		std::optional<NamedSpot> Inside(const Place& a_place)
		{
			const auto door = Spot(a_place);
			const auto extra = door ? door->extraList.GetByType<RE::ExtraTeleport>() : nullptr;
			const auto teleport = extra ? extra->teleportData : nullptr;
			const auto other = teleport ? teleport->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
			const auto cell = other ? (other->GetParentCell() ? other->GetParentCell() : other->GetSaveParentCell()) : nullptr;
			if (!cell || !cell->IsInteriorCell()) {
				return std::nullopt;
			}
			NamedSpot spot;
			spot.key = std::format("inn/{}", a_place.key);
			spot.name = std::string(a_place.name);
			spot.space = cell;
			spot.pos = teleport->position;
			return spot;
		}

		// "near Riverwood": the spot's location walked up to its town, else the location itself, else its hold.
		std::string Near(RE::BGSLocation* a_location)
		{
			RE::BGSLocation* hold = nullptr;
			for (auto walk = a_location; walk; walk = walk->parentLoc) {
				if (walk->HasKeywordString("LocTypeHold") || walk->HasKeywordString("LocTypeHoldMajor")) {
					hold = walk;
					break;
				}
				if (walk->HasKeywordString("LocTypeCity") || walk->HasKeywordString("LocTypeTown") || walk->HasKeywordString("LocTypeSettlement")) {
					if (walk->GetFullName() && *walk->GetFullName()) {
						return std::format("near {}", walk->GetFullName());
					}
				}
			}
			if (a_location && a_location != hold && a_location->GetFullName() && *a_location->GetFullName()) {
				return std::format("near {}", a_location->GetFullName());
			}
			if (hold && hold->GetFullName() && *hold->GetFullName()) {
				return std::format("in {}", hold->GetFullName());
			}
			return "out in the wilds"s;
		}

		std::string Capital(std::string a_name)
		{
			if (a_name.starts_with("the ")) {
				a_name[0] = 'T';
			}
			return a_name;
		}

		template <class T>
		T* Ours(RE::FormID a_id)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<T>(a_id, kPlugin) : nullptr;
		}

		void SetFact(std::string a_fact)
		{
			std::scoped_lock lock(g_factLock);
			g_fact = std::move(a_fact);
		}

		std::string DogName(RE::Actor* a_dog)
		{
			const char* name = a_dog ? a_dog->GetDisplayFullName() : nullptr;
			return name && *name ? name : "The dog";
		}

		// Re-evaluates his AI once the queued Papyrus call has run (2026-11-21: evaluating right after dispatching the
		// call ran before the override existed, and he stood still).
		class Reevaluate : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Reevaluate(RE::FormID a_actor) :
				_actor(a_actor)
			{}

			void operator()(RE::BSScript::Variable) override
			{
				SKSE::GetTaskInterface()->AddTask([actor = _actor] {
					if (const auto dog = RE::TESForm::LookupByID<RE::Actor>(actor)) {
						dog->EvaluatePackage(true, true);
					}
				});
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			RE::FormID _actor;
		};

		// PapyrusUtil's ActorUtil override (same call as Actions' PackageOverride, at our own priority).
		void Override(RE::Actor* a_dog, RE::TESPackage* a_package, bool a_add)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm || !a_dog || !a_package) {
				return;
			}
			RE::Actor*      dog = a_dog;
			RE::TESPackage* package = a_package;
			std::unique_ptr<RE::BSScript::IFunctionArguments> args{ a_add ?
				RE::MakeFunctionArguments(std::move(dog), std::move(package), static_cast<std::int32_t>(kPriority), static_cast<std::int32_t>(0)) :
				RE::MakeFunctionArguments(std::move(dog), std::move(package)) };
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> result{ new Reevaluate(a_dog->GetFormID()) };
			if (!vm->DispatchStaticCall("ActorUtil", a_add ? "AddPackageOverride"sv : "RemovePackageOverride"sv, args.get(), result)) {
				logs::warn("Run-off: ActorUtil could not be called (is PapyrusUtil installed?)");
			}
		}

		// SeverActions_FollowerManager.<a_function>(dog[, false, true]) on its quest.
		void Sever(RE::Actor* a_dog, std::string_view a_function, bool a_leaving)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto quest = data ? data->LookupForm<RE::TESQuest>(kSeverManager, kSeverPlugin) : nullptr;
			if (!vm || !quest || !a_dog) {
				logs::warn("Run-off: SeverActions' follower manager not found; {} skipped", a_function);
				return;
			}
			RE::Actor* dog = a_dog;
			std::unique_ptr<RE::BSScript::IFunctionArguments> args{ a_leaving ?
				RE::MakeFunctionArguments(std::move(dog), false, true) :  // sendHome = false, a deliberate exit
				RE::MakeFunctionArguments(std::move(dog)) };
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			const auto handle = vm->handlePolicy->GetHandleForObject(RE::TESQuest::FORMTYPE, quest);
			if (!vm->DispatchMethodCall(handle, kSeverScript, a_function, args.get(), none)) {
				logs::warn("Run-off: SeverActions_FollowerManager.{} could not be called", a_function);
			}
		}

		// Calls a SeverActionsNative global; a_then (optional) gets its return value on the VM's thread.
		class Returns : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Returns(std::function<void(const RE::BSScript::Variable&)> a_then) :
				_then(std::move(a_then))
			{}

			void operator()(RE::BSScript::Variable a_result) override
			{
				if (_then) {
					_then(a_result);
				}
			}

			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::function<void(const RE::BSScript::Variable&)> _then;
		};

		template <class... Args>
		bool SeverStatic(std::string_view a_script, std::string_view a_function, std::function<void(const RE::BSScript::Variable&)> a_then, Args... a_args)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			std::unique_ptr<RE::BSScript::IFunctionArguments> args{ RE::MakeFunctionArguments(std::move(a_args)...) };
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> result{ new Returns(std::move(a_then)) };
			if (!vm->DispatchStaticCall(RE::BSFixedString(a_script), a_function, args.get(), result)) {
				logs::warn("Run-off: {}.{} could not be called", a_script, a_function);
				return false;
			}
			return true;
		}

		template <class... Args>
		void SeverNative(std::string_view a_function, std::function<void(const RE::BSScript::Variable&)> a_then, Args... a_args)
		{
			SeverStatic("SeverActionsNative"sv, a_function, std::move(a_then), std::move(a_args)...);
		}

		// SeverActions' off-screen life writes a dismissed follower's day at their SeverActions home, by its name. While he's
		// away: on the road he's left out of it (no one place would be right); loitering, his home name is the town the inn
		// is in (the user, 2026-11-22: the whole town gives his days more to happen in than the inn), so the day and its
		// rumours happen where he is. The name only: SeverActions' home marker and sandbox stay at his real home, and our
		// packages win over them. At the end both go back as they were.
		std::string LocationName(const Place& a_place)
		{
			// The outside door's location, walked up to its town or city (a district's parent, say); an inn out on the road
			// keeps its own. Our name for the inn if there's no location at all.
			const auto door = Spot(a_place);
			RE::BGSLocation* location = door ? door->GetCurrentLocation() : nullptr;
			for (auto walk = location; walk; walk = walk->parentLoc) {
				if (walk->HasKeywordString("LocTypeHold") || walk->HasKeywordString("LocTypeHoldMajor")) {
					break;
				}
				if (walk->HasKeywordString("LocTypeCity") || walk->HasKeywordString("LocTypeTown") || walk->HasKeywordString("LocTypeSettlement")) {
					location = walk;
					break;
				}
			}
			if (location && location->GetFullName() && *location->GetFullName()) {
				return location->GetFullName();
			}
			return Capital(std::string(a_place.name));
		}

		// Where he's headed, inn or named spot, for his prompt, the log and SeverActions.
		struct Dest
		{
			std::string        name;   // "the Bannered Mare", "the hunters' camp"
			std::string        where;  // "in Whiterun", "near Riverwood"
			std::string        at;     // "at the Bannered Mare", "at the hunters' camp"
			std::string        home;   // SeverActions' home name: the inn's town, or the spot itself
			RE::TESObjectREFR* ref = nullptr;  // what his packages aim at (a spot's marker only once made)
		};

		// "in Whiterun Hold": the hold a location lies in.
		std::string HoldOf(RE::BGSLocation* a_location)
		{
			for (auto walk = a_location; walk; walk = walk->parentLoc) {
				if ((walk->HasKeywordString("LocTypeHold") || walk->HasKeywordString("LocTypeHoldMajor")) && walk->GetFullName() && *walk->GetFullName()) {
					return std::format("in {}", walk->GetFullName());
				}
			}
			return "out in the wilds"s;
		}

		// The nearest named location at or above this one.
		RE::BGSLocation* Named(RE::BGSLocation* a_location)
		{
			while (a_location && !(a_location->GetFullName() && *a_location->GetFullName())) {
				a_location = a_location->parentLoc;
			}
			return a_location;
		}

		std::optional<Dest> Current()
		{
			if (g_state.customRef) {
				if (const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(g_state.customRef)) {
					const auto location = Named(ref->GetCurrentLocation());
					const auto name = !g_state.customName.empty() ? g_state.customName : location ? std::string(location->GetFullName()) : "a place he knows"s;
					auto       where = Near(location);
					if (where == std::format("near {}", name)) {
						where = HoldOf(location);  // not "Riverwood near Riverwood"
					}
					return Dest{ name, std::move(where), std::format("at {}", name), Capital(name), ref };
				}
				g_state.place = RandomInn();
				logs::warn("Run-off: the reference {:08X} he was sent to is gone; he heads for {} instead", g_state.customRef, kPlaces[g_state.place].name);
				g_state.customRef = 0;
				g_state.customName.clear();
				g_state.held = false;
			}
			if (const auto inn = Inn()) {
				return Dest{ std::string(inn->name), std::string(inn->where), std::format("at {}", inn->name), LocationName(*inn), Spot(*inn) };
			}
			if (const auto spot = CurrentSpot()) {
				return Dest{ spot->name, Near(spot->owner), std::format("at {}", spot->name), Capital(spot->name), g_spotMarker.get().get() };
			}
			return std::nullopt;
		}

		bool g_remembering = false;  // the reads below are under way
		int  g_hoursLeftLogged = -1; // loitering: the countdown last logged (whole game days left), -1 = log it next tick

		void SyncOffscreen(RE::Actor* a_dog)
		{
			const auto place = Current();
			if (!a_dog || !g_state.remembered || g_state.phase == Phase::kNone || !place) {
				return;
			}
			RE::Actor* dog = a_dog;
			if (g_state.phase == Phase::kLoitering) {
				auto home = place->home;
				logs::info("Run-off: SeverActions' off-screen life now places him at '{}'{}", home, g_state.savedExcluded ? " (still excluded, as before)" : "");
				SeverNative("Native_SetHome"sv, nullptr, dog, std::move(home));
				SeverNative("Native_SetOffscreenExcluded"sv, nullptr, dog, g_state.savedExcluded);
			} else {
				SeverNative("Native_SetOffscreenExcluded"sv, nullptr, dog, true);
			}
		}

		// Reads what SeverActions has (home name, then the exclusion flag), then syncs. Once per run-off.
		void RememberOffscreen(RE::Actor* a_dog)
		{
			if (!a_dog || g_state.remembered || g_remembering) {
				return;
			}
			g_remembering = true;
			const auto id = a_dog->GetFormID();
			RE::Actor* dog = a_dog;
			SeverNative(
				"Native_GetHome"sv, [id](const RE::BSScript::Variable& a_home) {
					std::string home = a_home.IsString() ? std::string(a_home.GetString()) : ""s;
					const auto  dog = RE::TESForm::LookupByID<RE::Actor>(id);
					if (!dog) {
						return;
					}
					SeverNative(
						"Native_GetOffscreenExcluded"sv, [id, home = std::move(home)](const RE::BSScript::Variable& a_excluded) {
							const bool excluded = a_excluded.IsBool() && a_excluded.GetBool();
							SKSE::GetTaskInterface()->AddTask([id, home, excluded] {
								if (!g_remembering) {
									return;  // a load or a revert came between
								}
								g_remembering = false;
								if (g_state.phase == Phase::kNone) {
									return;
								}
								g_state.remembered = true;
								g_state.savedHome = home;
								g_state.savedExcluded = excluded;
								logs::info("Run-off: SeverActions had his home as '{}', off-screen life {}", home, excluded ? "excluded" : "on");
								SyncOffscreen(RE::TESForm::LookupByID<RE::Actor>(id));
							});
						},
						dog);
				},
				dog);
		}

		void RestoreOffscreen(RE::Actor* a_dog)
		{
			g_remembering = false;
			if (!a_dog || !g_state.remembered) {
				return;
			}
			RE::Actor* dog = a_dog;
			if (g_state.savedHome.empty()) {
				SeverNative("Native_ClearHome"sv, nullptr, dog);
			} else {
				SeverNative("Native_SetHome"sv, nullptr, dog, std::string(g_state.savedHome));
			}
			SeverNative("Native_SetOffscreenExcluded"sv, nullptr, dog, g_state.savedExcluded);
			logs::info("Run-off: SeverActions' home back to '{}', off-screen life {}", g_state.savedHome, g_state.savedExcluded ? "excluded" : "on");
		}

		// 2026-11-22 test: the user caught up with him easily, and he picked a fight with a giant on the way. While he
		// travels he's faster (Run-off: Travel Speed Boost) and won't start fights (Aggression 0); both end when he arrives,
		// so at the inn, and later on his way back, he fights as usual.
		void SetSpeedBoost(RE::Actor* a_dog, float a_boost)
		{
			const auto owner = a_dog ? a_dog->AsActorValueOwner() : nullptr;
			const float delta = a_boost - g_state.boost;
			if (!owner || std::abs(delta) < 0.01f) {
				return;
			}
			owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kPermanent, RE::ActorValue::kSpeedMult, delta);
			// A new speed only takes hold when his carry weight changes: nudge it up and back (as Progression does).
			owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kPermanent, RE::ActorValue::kCarryWeight, 0.1f);
			owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kPermanent, RE::ActorValue::kCarryWeight, -0.1f);
			g_state.boost = a_boost;
			logs::info("Run-off: speed {:+.0f} (boost now {:.0f})", delta, a_boost);
		}

		void SetCalm(RE::Actor* a_dog, bool a_calm)
		{
			const auto owner = a_dog ? a_dog->AsActorValueOwner() : nullptr;
			if (!owner) {
				return;
			}
			if (a_calm && g_state.aggression < 0.0f) {
				g_state.aggression = owner->GetBaseActorValue(RE::ActorValue::kAggression);
				owner->SetBaseActorValue(RE::ActorValue::kAggression, 0.0f);
				logs::info("Run-off: aggression {:.0f} -> 0 while he's away", g_state.aggression);
			} else if (!a_calm && g_state.aggression >= 0.0f) {
				owner->SetBaseActorValue(RE::ActorValue::kAggression, g_state.aggression);
				logs::info("Run-off: aggression back to {:.0f}", g_state.aggression);
				g_state.aggression = -1.0f;
			}
		}

		void ClearPackages(RE::Actor* a_dog)
		{
			Override(a_dog, Ours<RE::TESPackage>(kTravelPackage), false);
			Override(a_dog, Ours<RE::TESPackage>(kSandboxPackage), false);
			if (const auto keyword = Ours<RE::BGSKeyword>(kTargetKeyword); a_dog && keyword) {
				a_dog->extraList.SetLinkedRef(nullptr, keyword);
			}
			if (a_dog) {
				a_dog->EvaluatePackage(true);
			}
			g_applied = false;
		}

		// The spot he waits at once he has found the player: a marker dropped where he stands (made again after a load).
		RE::TESObjectREFR* WaitMarker(RE::Actor* a_dog)
		{
			if (const auto marker = g_marker.get()) {
				return marker.get();
			}
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(kXMarker);
			const auto made = a_dog && base ? a_dog->PlaceObjectAtMe(base, false) : RE::NiPointer<RE::TESObjectREFR>{};
			g_marker = made ? made->CreateRefHandle() : RE::ObjectRefHandle{};
			return made.get();
		}

		// What the phase aims him at: the destination, the player, or the spot he waits at (nothing while greeting:
		// the greet runs him).
		RE::TESObjectREFR* Target(RE::Actor* a_dog)
		{
			switch (g_state.phase) {
			case Phase::kTravelling:
			case Phase::kLoitering:
				if (const auto place = Current(); place && g_state.customRef) {
					return place->ref;
				}
				if (const auto inn = Inn()) {
					if (const auto inside = Inside(*inn)) {
						if (const auto marker = SpotMarker(a_dog, *inside)) {
							return marker;
						}
					}
					logs::warn("Run-off: no way into {} found; he stays at its door", inn->name);
					return Spot(*inn);
				}
				if (const auto spot = CurrentSpot()) {
					return SpotMarker(a_dog, *spot);
				}
				return nullptr;
			case Phase::kSeeking:
				return RE::PlayerCharacter::GetSingleton();
			case Phase::kWaiting:
				return WaitMarker(a_dog);
			default:
				return nullptr;
			}
		}

		// Puts the phase's package on him (also after a load, or once the dog is known this session).
		void ApplyPhase(RE::Actor* a_dog)
		{
			const auto keyword = Ours<RE::BGSKeyword>(kTargetKeyword);
			const auto travel = Ours<RE::TESPackage>(kTravelPackage);
			const auto sandbox = Ours<RE::TESPackage>(kSandboxPackage);
			if (g_state.remembered) {
				SyncOffscreen(a_dog);
			} else {
				RememberOffscreen(a_dog);
			}
			if (g_state.phase == Phase::kGreeting) {
				g_applied = true;  // the greet's own package runs him; ours waits underneath
				return;
			}
			const auto target = Target(a_dog);
			if (!a_dog || !target || !keyword || !travel || !sandbox) {
				logs::warn("Run-off: can't apply (dog {}, target {}, keyword {}, travel {}, sandbox {})", a_dog != nullptr,
					target != nullptr, keyword != nullptr, travel != nullptr, sandbox != nullptr);
				return;
			}
			a_dog->extraList.SetLinkedRef(target, keyword);
			const bool still = g_state.phase == Phase::kLoitering || g_state.phase == Phase::kWaiting;
			Override(a_dog, still ? travel : sandbox, false);
			Override(a_dog, still ? sandbox : travel, true);
			a_dog->EvaluatePackage(true);
			g_applied = true;
			g_checkPackageAt = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		}

		void UpdateFact(RE::Actor* a_dog)
		{
			const auto place = Current();
			const auto name = DogName(a_dog);
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto playerName = player && player->GetDisplayFullName() ? std::string(player->GetDisplayFullName()) : "his companion"s;
			if (g_state.phase == Phase::kSeeking && !place) {
				SetFact(std::format("{} is making his way across country, on the trail of {}.", name, playerName));  // set out from home
				return;
			}
			if (g_state.phase == Phase::kNone || (!place && g_state.phase < Phase::kSeeking)) {
				SetFact("");
				return;
			}
			const int  days = static_cast<int>(Today() - g_state.leftDay);
			const auto ago = days <= 0 ? "earlier today"s : days == 1 ? "a day ago"s : std::format("{} days ago", days);
			switch (g_state.phase) {
			case Phase::kTravelling:
				SetFact(std::format("{} slipped away {}, following his nose; he is on his way to {} {}.", name, ago, place->name, place->where));
				break;
			case Phase::kLoitering:
				SetFact(std::format("{} slipped away {} and has been hanging about {} {}.", name, ago, place->at, place->where));
				break;
			case Phase::kSeeking:
				SetFact(std::format("{} slipped away {} and spent some time around {} {}; now he is making his way back to {}.", name, ago,
					place->name, place->where, playerName));
				break;
			default:
				SetFact(std::format("{} slipped away {} and has just found {} again. He isn't travelling with {} for now; whether he comes along "
									"again is up to {}.",
					name, ago, playerName, playerName, playerName));
				break;
			}
		}

		// The nearest loaded person to the player (a companion, usually) other than the dog, within earshot.
		RE::Actor* NearestToPlayer(RE::Actor* a_dog)
		{
			constexpr float kEarshot = 2000.0f;
			const auto      player = RE::PlayerCharacter::GetSingleton();
			const auto      lists = RE::ProcessLists::GetSingleton();
			if (!player || !lists) {
				return nullptr;
			}
			RE::Actor* best = nullptr;
			float      bestDistance = kEarshot;
			for (const auto& handle : lists->highActorHandles) {
				const auto actor = handle.get();
				if (!actor || actor.get() == a_dog || actor->IsDead() || !actor->Is3DLoaded() || Actions::IsDog(actor.get()) ||
					!actor->HasKeywordString("ActorTypeNPC")) {
					continue;
				}
				const float distance = actor->GetPosition().GetDistance(player->GetPosition());
				if (distance < bestDistance) {
					best = actor.get();
					bestDistance = distance;
				}
			}
			return best;
		}

		void DropMarker()
		{
			if (const auto marker = g_marker.get()) {
				marker->Disable();
				marker->SetDelete(true);
			}
			g_marker = {};
		}

		// A trip to a place: the start of a run-off, or after he gave up waiting for the player.
		struct Custom
		{
			RE::FormID  ref = 0;
			std::string name;
		};

		void StartTrip(RE::Actor* a_dog, std::int32_t a_place, const NamedSpot* a_spot = nullptr, const Custom* a_custom = nullptr)
		{
			if (g_state.phase != Phase::kNone) {
				ClearPackages(a_dog);
			}
			DropMarker();
			DropSpotMarker();
			// Whatever he's doing ends first: a nap pauses his AI and a roam has its own package on him (2026-11-21: the
			// behavior loop put him down for a nap a second after a test run-off, and he never left).
			Actions::Wake("a run-off");
			Actions::StopRoam("a run-off");
			// A new trip keeps what we changed on him and what SeverActions had before (put back when it ends).
			SetPhase(Phase::kTravelling);
			++g_trigger.tripId;
			g_state.place = a_spot || a_custom ? -1 : a_place;
			g_state.customRef = a_custom ? a_custom->ref : 0;
			g_state.customName = a_custom ? a_custom->name : ""s;
			g_state.held = a_custom != nullptr;
			g_state.spotKey = a_spot ? a_spot->key : ""s;
			g_spot = a_spot ? std::optional<NamedSpot>(*a_spot) : std::nullopt;
			g_state.leftDay = Today();
			g_state.arrivedDay = 0.0f;
			g_state.nearDay = 0.0f;
			SetSpeedBoost(a_dog, static_cast<float>(SnapshotSettings().runoffSpeedBoost));
			SetCalm(a_dog, true);
			g_active = true;
			g_recruitCheckFrom = std::chrono::steady_clock::now() + kRecruitGrace;
			ApplyPhase(a_dog);
			UpdateFact(a_dog);
		}

		// His days away are up: back to the player.
		void Seek(RE::Actor* a_dog)
		{
			SetPhase(Phase::kSeeking);
			g_nextAim = std::chrono::steady_clock::now() + kAimEvery;
			logs::info("Run-off: his days away are up; he comes looking for the player");
			ApplyPhase(a_dog);
			UpdateFact(a_dog);
		}

		// Found the player (the greet done, or no greet possible): he stays where he is until recruited.
		void Wait(RE::Actor* a_dog)
		{
			DropMarker();
			SetPhase(Phase::kWaiting);
			g_state.nearDay = Today();
			logs::info("Run-off: he waits by the player to be taken back");
			ApplyPhase(a_dog);
			UpdateFact(a_dog);
		}

		struct Pick
		{
			std::int32_t             inn = 0;
			std::optional<NamedSpot> spot;
		};
		Pick RandomPlace();
		void TellLeft(RE::Actor* a_dog, bool a_sent = false);

		// a_sent: the player told him to go home and he has none (the spoken command), so he wasn't following his nose.
		void Start(RE::Actor* a_dog, const Pick& a_pick, bool a_sent = false)
		{
			if (!a_dog || a_dog->IsDead()) {
				logs::warn("Run-off: he isn't here");
				return;
			}
			if (a_pick.spot) {
				logs::info("Run-off: {} slips away for {} {} (a named spot)", DogName(a_dog), a_pick.spot->name, Near(a_pick.spot->owner));
			} else {
				logs::info("Run-off: {} slips away for {} {}", DogName(a_dog), kPlaces[a_pick.inn].name, kPlaces[a_pick.inn].where);
			}
			Sever(a_dog, "UnregisterFollower"sv, true);
			StartTrip(a_dog, a_pick.inn, a_pick.spot ? &*a_pick.spot : nullptr);
			TellLeft(a_dog, a_sent);
		}

		void TellLeft(RE::Actor* a_dog, bool a_sent)
		{
			// The player must know he went on purpose, so this one shows even with notifications off.
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (vm) {
				std::string text = a_sent ?
					std::format("{} whimpers and heads off on his own. He'll turn up again, or you may find him first.", DogName(a_dog)) :
					std::format("{} caught a scent on the wind and slipped away. He'll turn up again, or you may find him first.", DogName(a_dog));
				std::unique_ptr<RE::BSScript::IFunctionArguments> args{ RE::MakeFunctionArguments(std::move(text)) };
				RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
				vm->DispatchStaticCall("Debug", "Notification", args.get(), none);
			}
			// The people with the player: a narration one of them (the nearest) reacts to aloud, so the player hears that
			// he left on purpose (2026-11-21: the notification is easy to miss); or, with Run-off: As Narration off, a
			// quiet event they remember.
			const auto line = a_sent ?
				std::format("Told to go home, {} whimpered and trotted off on his own. He has no home to go to, so he went wherever his nose takes him.",
					DogName(a_dog)) :
				std::format("{}'s ears pricked up at something on the wind, and the next moment he was gone, off on some errand of his own nose.",
					DogName(a_dog));
			const auto witness = NearestToPlayer(a_dog);
			if (SnapshotSettings().runoffNarrate && witness) {
				Bridge::PostEvent(line, witness->GetFormID(), RE::PlayerCharacter::GetSingleton()->GetFormID(), true);
				logs::info("Run-off: told as a narration, {} reacts", witness->GetDisplayFullName());
			} else if (witness) {
				Bridge::PostEvent(line, witness->GetFormID(), 0);
			} else if (a_dog->Is3DLoaded()) {
				Bridge::PostEvent(line, a_dog->GetFormID(), 0);
			}
		}

		void End(RE::Actor* a_dog, bool a_recover)
		{
			if (g_state.phase == Phase::kNone && !a_recover) {
				logs::info("Run-off: nothing to end");
				return;
			}
			ClearPackages(a_dog);
			DropMarker();
			DropSpotMarker();
			SetSpeedBoost(a_dog, 0.0f);
			SetCalm(a_dog, false);
			RestoreOffscreen(a_dog);
			g_state = {};
			g_spot.reset();
			g_active = false;
			SetFact("");
			g_trigger.backDay = Today();  // the wait counts from now
			++g_trigger.trips;            // ...and is longer each time
			g_trigger.nextRollDay = 0.0f;
			g_trigger.urge = false;
			if (a_recover && a_dog) {
				const auto player = RE::PlayerCharacter::GetSingleton();
				if (player) {
					a_dog->MoveTo(player);
				}
				Sever(a_dog, "RegisterFollower"sv, false);
				logs::info("Run-off: recovered; he's beside the player and following again");
				Notify::Show(std::format("{} is back at your side.", DogName(a_dog)));
			} else {
				logs::info("Run-off: ended");
			}
		}

		void Where(RE::Actor* a_dog)
		{
			const auto place = Current();
			const auto cell = a_dog ? a_dog->GetParentCell() : nullptr;
			constexpr std::array<std::string_view, 6> kNames{ "not away", "travelling", "loitering", "seeking the player", "greeting", "waiting" };
			const auto text = std::format("Run-off: {} | {} | left day {:.1f} | {} | {}", kNames[static_cast<std::size_t>(g_state.phase)],
				place ? place->name : "-"s, g_state.leftDay, cell && cell->GetFullName() ? cell->GetFullName() : "no cell",
				a_dog ? std::format("{:.0f},{:.0f}", a_dog->GetPosition().x, a_dog->GetPosition().y) : "no dog"s);
			logs::info("{}", text);
			Notify::Show(text);
		}

		// Game thread: in sight of the player, close enough to count as found.
		bool SeesPlayer(RE::Actor* a_dog, float a_range, bool a_sight = true)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (!player || !a_dog->Is3DLoaded() ||
				!(a_dog->GetParentCell() == player->GetParentCell() || a_dog->GetWorldspace() && a_dog->GetWorldspace() == player->GetWorldspace()) ||
				a_dog->GetPosition().GetDistance(player->GetPosition()) > a_range) {
				return false;
			}
			bool unused = false;
			return !a_sight || a_dog->HasLineOfSight(player, unused);
		}

		std::mt19937& Rng()
		{
			static std::mt19937 rng{ std::random_device{}() };
			return rng;
		}

		std::int32_t RandomInn()
		{
			std::int32_t pick = std::uniform_int_distribution<std::int32_t>(0, static_cast<std::int32_t>(kPlaces.size()) - 1)(Rng());
			if (pick == g_state.place) {
				pick = (pick + 1) % static_cast<std::int32_t>(kPlaces.size());
			}
			return pick;
		}

		// Any inn or named spot, evenly; never where he just was.
		Pick RandomPlace()
		{
			auto spots = ListSpots();
			std::erase_if(spots, [](const NamedSpot& a_spot) { return a_spot.key == g_state.spotKey; });
			const auto total = static_cast<std::int32_t>(kPlaces.size() + spots.size());
			for (int tries = 0; tries < 4; ++tries) {
				const auto pick = std::uniform_int_distribution<std::int32_t>(0, total - 1)(Rng());
				if (pick >= static_cast<std::int32_t>(kPlaces.size())) {
					return Pick{ 0, std::move(spots[pick - kPlaces.size()]) };
				}
				if (pick != g_state.place) {
					return Pick{ pick, std::nullopt };
				}
			}
			return Pick{ RandomInn(), std::nullopt };
		}

		std::string Lower(std::string_view a_text)
		{
			std::string out(a_text);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return out;
		}

		// -- The trigger (2026-11-22, proof of concept: random) ----------------------------------------------------
		// After Days Between back with the player, a roll for each game hour he's with them, wherever they are (fast travel
		// and waiting count). Each failed roll adds Restlessness Growth to the next. A roll that hits gives him the urge;
		// he goes the next moment the player isn't watching him, outdoors in Skyrim (never from inside), nothing else going on.
		bool CanGo(RE::Actor* a_dog, RE::PlayerCharacter* a_player)
		{
			const auto world = a_player->GetWorldspace();
			if (!world || !world->GetFormEditorID() || std::string_view(world->GetFormEditorID()) != "Tamriel"sv) {
				// Outdoors in Skyrim only (2026-11-26): from inside he'd need doors, which he doesn't open reliably, and
				// some interiors have one-way exits or conditionally locked doors he could never get out through. Not
				// from Solstheim, Blackreach and the like either: his places are in Skyrim.
				return false;
			}
			const auto cell = a_dog->GetParentCell();
			if (!cell || cell->IsInteriorCell() || a_dog->GetWorldspace() != world) {
				return false;  // he's outdoors with the player, not still inside somewhere
			}
			const auto ui = RE::UI::GetSingleton();
			if (!ui || ui->GameIsPaused() || a_dog->IsDead() || !a_dog->Is3DLoaded() || a_dog->IsInCombat() || a_player->IsInCombat()) {
				return false;
			}
			if (Actions::Napping() || Actions::Roaming() || Actions::Singing()) {
				return false;
			}
			const auto  owner = a_dog->AsActorValueOwner();
			const float health = owner ? owner->GetActorValue(RE::ActorValue::kHealth) : 0.0f;
			const float maxHealth = owner ? owner->GetPermanentActorValue(RE::ActorValue::kHealth) : 0.0f;
			return maxHealth <= 0.0f || health >= maxHealth * 0.5f;  // not while badly hurt
		}

		bool Unseen(RE::Actor* a_dog, RE::PlayerCharacter* a_player)
		{
			if (a_dog->GetPosition().GetDistance(a_player->GetPosition()) < kUnseenRange) {
				return false;
			}
			if (std::fabs(a_player->GetHeadingAngle(a_dog->GetPosition(), false)) > kViewHalfAngle) {
				return true;
			}
			bool unused = false;
			return !a_player->HasLineOfSight(a_dog, unused);
		}

		// The wait before the rolls start grows with each trip home: while he barely knows the player he's soon off again
		// (the user, 2026-11-22). 1, 3, 5 days, then Days Between; never more than Days Between.
		float WaitDays(const Settings& a_settings)
		{
			constexpr float kSteps[] = { 1.0f, 3.0f, 5.0f };
			const float     full = static_cast<float>(a_settings.runoffCooldown);
			return g_trigger.trips < std::size(kSteps) ? (std::min)(kSteps[g_trigger.trips], full) : full;
		}

		float RollChance(const Settings& a_settings)
		{
			return static_cast<float>(a_settings.runoffChance) + g_trigger.restlessness;
		}

		void CheckTrigger(RE::Actor* a_dog, const Settings& a_settings)
		{
			const auto  player = RE::PlayerCharacter::GetSingleton();
			const float now = Today();
			if (g_sessionDay < 0.0f) {
				g_sessionDay = now;
			}
			// First time with him (a new game, or the mod added to a running one): Days Between counts from today, not from
			// the start of the game, which on an old save is long past (he left within the first session, 2026-11-22).
			if (g_trigger.backDay == 0.0f && now > 0.0f) {
				g_trigger.backDay = now;
				logs::info("Run-off: first time with him; the first wait ({} days) counts from now", WaitDays(a_settings));
			}
			// Only while he's with the player; the hours start counting once he is.
			if (!a_settings.runoffEnabled || !player || a_dog->IsDead() || !Actions::IsFollowing(a_dog) || now - g_trigger.backDay < WaitDays(a_settings)) {
				g_trigger.nextRollDay = 0.0f;
				return;
			}
			if (g_trigger.urge) {
				if (now - g_sessionDay >= kHour && CanGo(a_dog, player) && Unseen(a_dog, player)) {
					logs::info("Run-off: the urge takes him while the player isn't looking (restlessness was {:.1f}%)", g_trigger.restlessness);
					g_trigger.urge = false;
					g_trigger.restlessness = 0.0f;
					g_trigger.nextRollDay = 0.0f;
					Start(a_dog, RandomPlace());
				}
				return;
			}
			if (g_trigger.nextRollDay <= 0.0f) {
				g_trigger.nextRollDay = now + kHour;
				return;
			}
			if (now < g_trigger.nextRollDay) {
				return;
			}
			// One roll for every game hour gone by: fast travel, waiting and sleeping count (the user, 2026-11-22).
			const int hours = (std::min)(1 + static_cast<int>((now - g_trigger.nextRollDay) / kHour), 24 * 14);
			g_trigger.nextRollDay += hours * kHour;
			for (int i = 0; i < hours; ++i) {
				const float chance = RollChance(a_settings);
				const float roll = std::uniform_real_distribution<float>(0.0f, 100.0f)(Rng());
				if (roll < chance) {
					g_trigger.urge = true;
					logs::info("Run-off: roll {} of {}: {:.1f} < {:.1f}%: he gets the urge to wander; he goes when the player isn't watching", i + 1,
						hours, roll, chance);
					return;
				}
				g_trigger.restlessness += static_cast<float>(a_settings.runoffGrowth);
			}
			logs::info("Run-off: {} roll(s), he stays; next roll {:.1f}%", hours, RollChance(a_settings));
		}
	}

	namespace
	{
		constexpr float kAtDoor = 400.0f;  // unloaded this close to the inn's outside door: at it
		float           g_atDoorDay = -1.0f;

		std::optional<std::chrono::steady_clock::time_point> g_wanderLogAt;
		RE::NiPoint3 g_wanderFrom;
		int          g_wanderLogs = 0;

		// Whether he really wanders where he's staying, every 30 s while he's in sight (the first 20 a session).
		void LogWander(RE::Actor* a_dog)
		{
			if (!a_dog->Is3DLoaded()) {
				g_wanderLogAt.reset();
				return;
			}
			const auto now = std::chrono::steady_clock::now();
			if (g_wanderLogs >= 20 || (g_wanderLogAt && now < *g_wanderLogAt)) {
				return;
			}
			const auto pos = a_dog->GetPosition();
			const auto cell = a_dog->GetParentCell();
			const auto package = a_dog->GetCurrentPackage();
			if (g_wanderLogAt) {
				++g_wanderLogs;
				logs::info("Run-off: staying: {:.0f} units from where he was 30 s ago, at ({:.0f}, {:.0f}, {:.0f}) in {} {:08X}, package {:08X}",
					pos.GetDistance(g_wanderFrom), pos.x, pos.y, pos.z, cell && cell->IsInteriorCell() ? "interior" : "exterior",
					cell ? cell->GetFormID() : 0, package ? package->GetFormID() : 0);
			}
			g_wanderFrom = pos;
			g_wanderLogAt = now + std::chrono::seconds(30);
		}
	}

	static void Step(RE::Actor* a_dog, const Settings& a_settings)
	{
		if (g_state.phase == Phase::kNone) {
			if (!Errand::Active()) {
				CheckTrigger(a_dog, a_settings);  // no slipping away in the middle of an errand
			}
			return;
		}
		if (!g_applied) {
			g_recruitCheckFrom = std::chrono::steady_clock::now() + kRecruitGrace;
			ApplyPhase(a_dog);  // first tick after a load
		}
		if (g_checkPackageAt && std::chrono::steady_clock::now() >= *g_checkPackageAt) {
			g_checkPackageAt.reset();
			const auto package = a_dog->GetCurrentPackage();
			const auto ours = package && (package == Ours<RE::TESPackage>(kTravelPackage) || package == Ours<RE::TESPackage>(kSandboxPackage));
			logs::info("Run-off: 5 s on he runs package {:08X}{} | {}", package ? package->GetFormID() : 0,
				ours ? " (ours)" : " (NOT ours: something else wins)", a_dog->Is3DLoaded() ? "loaded" : "not loaded");
		}
		const auto now = std::chrono::steady_clock::now();
		// Taken back by the player in any phase (SeverActions' recruit, or any follower framework): the run-off is over.
		if (now >= g_recruitCheckFrom && Actions::IsFollowing(a_dog)) {
			logs::info("Run-off: the player took him back");
			End(a_dog, false);
			return;
		}
		switch (g_state.phase) {
		case Phase::kTravelling:
			{
				const auto place = Current();
				const auto spot = place ? place->ref : nullptr;
				bool there = false;
				const auto inn = g_state.customRef ? nullptr : Inn();
				if (const auto inside = inn ? Inside(*inn) : std::nullopt) {
					there = a_dog->GetParentCell() == inside->space && a_dog->GetPosition().GetDistance(inside->pos) < kArrived;
					// Stuck at the outside door with nobody to see it (it's locked, say): in he goes. He'd never arrive
					// otherwise, and so never come back.
					const bool atDoor = !there && spot && !a_dog->Is3DLoaded() && a_dog->GetWorldspace() && a_dog->GetWorldspace() == spot->GetWorldspace() &&
					                    a_dog->GetPosition().GetDistance(spot->GetPosition()) < kAtDoor;
					if (!atDoor) {
						g_atDoorDay = -1.0f;
					} else if (g_atDoorDay < 0.0f) {
						g_atDoorDay = Today();
					} else if (Today() - g_atDoorDay > kHour) {
						g_atDoorDay = -1.0f;
						if (const auto marker = SpotMarker(a_dog, *inside)) {
							logs::info("Run-off: an hour at the door of {}, out of sight; moved inside", inn->name);
							a_dog->MoveTo(marker);
							there = true;
						}
					}
				} else {
					const bool sameSpace = spot && (spot->GetWorldspace() ? a_dog->GetWorldspace() == spot->GetWorldspace() :
					                                                        a_dog->GetParentCell() == spot->GetParentCell());
					there = sameSpace && a_dog->GetPosition().GetDistance(spot->GetPosition()) < kArrived;
				}
				if (there) {
					SetPhase(Phase::kLoitering);
					g_state.arrivedDay = Today();
					logs::info("Run-off: he has reached {}", place->name);
					SetSpeedBoost(a_dog, 0.0f);
					SetCalm(a_dog, false);  // at the inn he helps if the town is attacked (the user, 2026-11-22)
					ApplyPhase(a_dog);
				}
				break;
			}
		case Phase::kLoitering:
			{
				LogWander(a_dog);
				if (g_state.held) {
					break;  // sent here through the C API: he stays until asked to move, or recruited
				}
				const float left = static_cast<float>(a_settings.runoffDays) - (Today() - g_state.arrivedDay);
				if (left <= 0.0f) {
					g_hoursLeftLogged = -1;
					Seek(a_dog);
					break;
				}
				// The countdown, once per game day (and after a load): the user, 2026-11-22.
				const int days = static_cast<int>(std::ceil(left));
				if (days != g_hoursLeftLogged) {
					g_hoursLeftLogged = days;
					const auto place = Current();
					logs::info("Run-off: he comes looking for the player in {:.1f} game days ({:.0f} hours; Days Away {}, at {})", left,
						left * 24.0f, a_settings.runoffDays, place ? place->name : "-"s);
				}
				break;
			}
		case Phase::kSeeking:
			if (SeesPlayer(a_dog, kSeeRange)) {
				// The greet may have started on its own (it arms whenever the player is away); otherwise start it.
				if (Actions::Roaming() || Actions::GreetNow(a_dog)) {
					SetPhase(Phase::kGreeting);
					logs::info("Run-off: he has found the player");
					UpdateFact(a_dog);
				} else {
					Wait(a_dog);
				}
			} else if (now >= g_nextAim) {
				g_nextAim = now + kAimEvery;
				a_dog->EvaluatePackage(true);  // the travel package re-aims at where the player is now
			}
			break;
		case Phase::kGreeting:
			if (!Actions::Roaming()) {
				Wait(a_dog);
			}
			break;
		case Phase::kWaiting:
			if (g_state.nearDay <= 0.0f || SeesPlayer(a_dog, kStayRange, false)) {
				g_state.nearDay = Today();
			} else if (Today() - g_state.nearDay >= kGiveUpDays) {
				auto pick = RandomPlace();
				logs::info("Run-off: the player left without him; he gives up and wanders off to {}",
					pick.spot ? pick.spot->name : std::string(kPlaces[pick.inn].name));
				StartTrip(a_dog, pick.inn, pick.spot ? &*pick.spot : nullptr);
			}
			break;
		default:
			break;
		}
		UpdateFact(a_dog);
	}

	namespace
	{
		template <std::size_t N>
		void CopyText(char (&a_out)[N], std::string_view a_text)
		{
			const auto length = (std::min)(a_text.size(), N - 1);
			std::memcpy(a_out, a_text.data(), length);
			a_out[length] = '\0';
		}

		// Game thread, every tick: the C API's travel snapshot.
		void PublishTravel(RE::Actor* a_dog)
		{
			CDAPI_TravelV1 travel{};
			travel.structSize = sizeof(CDAPI_TravelV1);
			travel.apiVersion = CDAPI_VERSION;
			travel.dogRefID = a_dog->GetFormID();
			const bool following = g_state.phase == Phase::kNone && Actions::IsFollowing(a_dog);
			if (following) {
				g_trigger.everFollowed = true;
			}
			g_withPlayer = following;
			switch (g_state.phase) {
			case Phase::kNone:
				travel.state = following ? CDAPI_TRAVEL_WITH_PLAYER : CDAPI_TRAVEL_UNRECRUITED;
				break;
			case Phase::kTravelling:
				travel.state = CDAPI_TRAVEL_TRAVELLING;
				break;
			case Phase::kLoitering:
				travel.state = CDAPI_TRAVEL_STAYING;
				break;
			case Phase::kSeeking:
			case Phase::kGreeting:
				travel.state = CDAPI_TRAVEL_RETURNING;
				break;
			default:
				travel.state = CDAPI_TRAVEL_WAITING;
				break;
			}
			if (a_dog->IsDead()) {
				travel.state = CDAPI_TRAVEL_UNKNOWN;
			}
			const bool away = g_state.phase != Phase::kNone;
			const bool outbound = g_state.phase == Phase::kTravelling || g_state.phase == Phase::kLoitering;
			std::optional<Dest> place;
			if (outbound) {
				place = Current();
			}
			travel.tripID = g_trigger.tripId;
			travel.leftGameTime = away ? g_state.leftDay : 0.0f;
			travel.arrivedGameTime = away ? g_state.arrivedDay : 0.0f;
			travel.stateSinceGameTime = away ? g_state.sinceDay : (std::max)(g_trigger.backDay, 0.0f);
			travel.flags = (g_trigger.everFollowed ? CDAPI_TRAVEL_FLAG_EVER_RECRUITED : 0u) | (a_dog->Is3DLoaded() ? CDAPI_TRAVEL_FLAG_LOADED : 0u) |
			               (outbound && g_state.held ? CDAPI_TRAVEL_FLAG_HELD : 0u);

			// Where he is: the named location he stands in; unloaded and unknown to the game, the town he's staying in,
			// else where he was last seen.
			const auto destLocation = place && place->ref ? Named(place->ref->GetCurrentLocation()) : nullptr;
			if (const auto here = Named(a_dog->GetCurrentLocation())) {
				g_lastSeen = { here->GetFullName(), here->GetFormID() };
				travel.flags |= CDAPI_TRAVEL_FLAG_LOCATION_LIVE;
			} else if (g_state.phase == Phase::kLoitering && place) {
				g_lastSeen = { place->home, destLocation ? destLocation->GetFormID() : 0 };
			}
			CopyText(travel.currentLocation, g_lastSeen.name);
			travel.currentLocationID = g_lastSeen.id;

			if (place) {
				CopyText(travel.destination, place->name);
				CopyText(travel.destinationWhere, place->where);
				travel.destinationRefID = place->ref ? place->ref->GetFormID() : 0;
				travel.destinationLocationID = destLocation ? destLocation->GetFormID() : 0;
			} else if (g_state.phase == Phase::kSeeking || g_state.phase == Phase::kGreeting) {
				travel.destinationRefID = 0x14;
			} else if (const auto marker = g_marker.get(); marker && g_state.phase == Phase::kWaiting) {
				travel.destinationRefID = marker->GetFormID();
			}

			std::scoped_lock lock(g_travelLock);
			g_travel = travel;
			g_travelPublished = true;
		}

		void Unpublish()
		{
			g_dogId = 0;
			g_withPlayer = false;
			g_lastSeen = {};
			std::scoped_lock lock(g_travelLock);
			g_travelPublished = false;
		}

		// He comes looking for the player now: from a trip, or (not a follower, no trip) from wherever he is.
		bool SeekNow(RE::Actor* a_dog)
		{
			if (!a_dog || a_dog->IsDead()) {
				return false;
			}
			if (g_state.phase == Phase::kTravelling || g_state.phase == Phase::kLoitering || g_state.phase == Phase::kWaiting) {
				SetSpeedBoost(a_dog, 0.0f);
				SetCalm(a_dog, false);
				Seek(a_dog);
				return true;
			}
			if (g_state.phase == Phase::kNone && !Actions::IsFollowing(a_dog)) {
				// A trip with no destination: it starts at the way back.
				Actions::Wake("a run-off");
				Actions::StopRoam("a run-off");
				++g_trigger.tripId;
				g_state.place = -1;
				g_state.leftDay = Today();
				g_active = true;
				g_recruitCheckFrom = std::chrono::steady_clock::now() + kRecruitGrace;
				Seek(a_dog);
				return true;
			}
			return false;
		}
	}

	// The spoken commands (2026-12-07): three player dialogue lines on him in SN_Dog.esp (quest CD_Commands, no scripts).
	// The lines show by the global CD_CommandState, which only this DLL writes, so without the DLL or SeverActions none
	// of them shows:
	//   0  none (not loaded, dead, in a fight, or no SeverActions)
	//   1  not with the player:          "Follow me, boy."
	//   2  waiting where he was told to: "Follow me, boy."  "Go home, boy."
	//   3  following:                    "Stay here, boy."  "Go home, boy."
	// Picking a line raises the game's topic-info event, heard here; SeverActions' follower manager does the work:
	//   follow  RegisterFollower (recruit), or CompanionFollow when he's on the roster and was only waiting; a bark
	//   stay    CompanionWait (its wait package); a bark
	//   home    a whimper; with a SeverActions home, DismissCompanion (it walks him there); with none, a run-off that
	//           starts at once
	namespace
	{
		constexpr RE::FormID kCommandState = 0x838;  // CD_CommandState (GLOB)
		constexpr RE::FormID kFollowInfo = 0x83B;    // CD_CommandFollowInfo
		constexpr RE::FormID kWaitInfo = 0x83D;      // CD_CommandWaitInfo
		constexpr RE::FormID kHomeInfo = 0x83F;      // CD_CommandHomeInfo
		constexpr RE::FormID kFeedInfo = 0x844;      // CD_CommandFeedInfo ("Hungry, boy? Let's see what I have.")
		constexpr RE::FormID kPetInfo = 0x847;       // CD_CommandPetInfo ("Who's a good boy? Come here.")
		// 2026-12-09: "Go find your ball, boy." Shown by its own global, 1 while the sphere is somewhere he can go and
		// get it (lying in the world, in a container, or on someone else) and nothing else has him.
		constexpr RE::FormID kBallFindable = 0x84A;  // CD_BallFindable (GLOB)
		constexpr RE::FormID kBallInfo = 0x84C;      // CD_CommandBallInfo
		constexpr RE::FormID kSeverWaiting = 0x12D489;  // SeverActions.esp SeverActions_WaitingFaction

		enum class Command
		{
			kFollow,
			kWait,
			kHome,
			kFeed,  // not SeverActions': opens the food gift menu on him (always offered)
			kPet,   // not SeverActions': the hotkey's pet (always offered)
			kBall   // not SeverActions': the find-your-sphere errand (offered while it's somewhere to be found)
		};

		// Parked by SeverActions' wait (its faction), or by a framework's own wait (the WaitingForPlayer flag).
		bool SeverWaiting(RE::Actor* a_dog)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto faction = data ? data->LookupForm<RE::TESFaction>(kSeverWaiting, kSeverPlugin) : nullptr;
			if (faction && a_dog->GetFactionRank(faction, false) >= 0) {
				return true;
			}
			return a_dog->AsActorValueOwner()->GetActorValue(RE::ActorValue::kWaitingForPlayer) > 0.0f;
		}

		int CommandState(RE::Actor* a_dog)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			if (!a_dog || !data || a_dog->IsDead() || !a_dog->Is3DLoaded() || a_dog->IsInCombat() || !data->LookupModByName(kSeverPlugin)) {
				return 0;
			}
			if (SeverWaiting(a_dog)) {
				return 2;
			}
			return Actions::IsFollowing(a_dog) ? 3 : 1;
		}

		int g_commandState = -1;  // the value last written (-1: not yet this session)
		int g_ballFindable = -1;

		bool BallFindable(RE::Actor* a_dog)
		{
			if (!a_dog || a_dog->IsDead() || !a_dog->Is3DLoaded() || a_dog->IsInCombat() || g_state.phase != Phase::kNone || Errand::Active()) {
				return false;
			}
			const auto where = Sphere::Location();
			return where == Sphere::Where::kWorld || where == Sphere::Where::kContainer || where == Sphere::Where::kActor;
		}

		void PublishCommandState(RE::Actor* a_dog)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto global = data ? data->LookupForm<RE::TESGlobal>(kCommandState, kPlugin) : nullptr;
			if (!global) {
				return;  // an SN_Dog.esp from before the commands
			}
			if (const auto ball = data->LookupForm<RE::TESGlobal>(kBallFindable, kPlugin)) {  // absent in an older SN_Dog.esp
				const int findable = BallFindable(a_dog) ? 1 : 0;
				ball->value = static_cast<float>(findable);
				if (findable != g_ballFindable) {
					logs::info("Commands: the find-your-ball line is {}", findable ? "offered" : "not offered");
					g_ballFindable = findable;
				}
			}
			const int state = CommandState(a_dog);
			global->value = static_cast<float>(state);
			if (state != g_commandState) {
				static constexpr std::array kNames{ "none", "follow", "follow, go home", "stay, go home" };
				logs::info("Commands: lines offered now: {}", kNames[static_cast<std::size_t>(state)]);
				g_commandState = state;
			}
		}

		std::chrono::steady_clock::time_point g_lastCommand{};

		// The dialogue menu on him (2026-12-19: his lines sometimes showed but couldn't be picked, with nothing in the
		// log to say what he was doing). Logged when it opens and when it closes without a line; a nap ends as it
		// opens, since a settled nap has his AI off and an actor with no AI can't answer a line.
		bool                                  g_dialogueOnHim = false;  // game thread
		bool                                  g_dialoguePicked = false;
		std::chrono::steady_clock::time_point g_dialogueOpened{};

		// What the game's own topic manager says about the open menu: a line still being spoken, a greeting under way or
		// a wait to advance are what keep a topic from being picked.
		std::string TopicState()
		{
			const auto topics = RE::MenuTopicManager::GetSingleton();
			if (!topics) {
				return "no topic manager";
			}
			int lines = 0;
			if (topics->dialogueList) {
				for (const auto line : *topics->dialogueList) {
					lines += line ? 1 : 0;
				}
			}
			return std::format("{} line(s) listed, speaking info {:08X}, greeting {}, waiting to advance {}, advance requested {}, can skip {}, "
							   "force goodbye {}, shutting {}",
				lines, topics->currentTopicInfo ? topics->currentTopicInfo->GetFormID() : 0, topics->isGreetingPlayer, topics->waitingToAdvance,
				topics->advanceRequested, topics->canSkip, topics->forceGoodbye, topics->shutMenu);
		}

		// What sits round the dialogue menu: every open menu (the last one listed gets the input first), the control
		// contexts, and the switches that make the game ignore keys. The topic list was healthy on a broken open
		// (2026-12-19: 7 lines listed, nothing speaking), so the block is on the input side.
		std::string MenuState()
		{
			std::string out = "menus:";
			if (const auto ui = RE::UI::GetSingleton()) {
				for (const auto& menu : ui->menuStack) {
					std::string name = "?";
					for (const auto& [key, entry] : ui->menuMap) {
						if (entry.menu.get() == menu.get()) {
							name = key.c_str();
							break;
						}
					}
					out += std::format(" {} [flags {:X}, context {}, depth {}]", name, menu ? menu->menuFlags.underlying() : 0u,
						menu ? static_cast<int>(menu->inputContext.underlying()) : -1, menu ? static_cast<int>(menu->depthPriority) : 0);
				}
				out += std::format("; pausing {}, menu system visible {}, closing all {}", ui->numPausesGame, ui->menuSystemVisible, ui->closingAllMenus);
			}
			if (const auto map = RE::ControlMap::GetSingleton()) {
				const auto& data = map->GetRuntimeData();
				out += "; contexts:";
				for (const auto context : data.contextPriorityStack) {
					out += std::format(" {}", static_cast<int>(context));
				}
				out += std::format("; controls enabled {:X}, text entry {}, ignoring keyboard and mouse {}", data.enabledControls.underlying(),
					static_cast<int>(data.textEntryCount), data.ignoreKeyboardMouse);
			}
			if (const auto menus = RE::MenuControls::GetSingleton()) {
				const auto& data = menus->GetRuntimeData();
				out += std::format("; menu controls: processing {}, remap {}, beast form {}", data.isProcessing, data.remapMode, data.beastForm);
			}
			return out;
		}

		// Deeper than MenuState (2026-12-20: a broken open matched a working one on menus, contexts, controls and
		// presses arriving): the topic manager's remaining switches, each listed line, his own speech state, and what
		// the menu's movie itself says about taking a pick.
		std::string DeepState()
		{
			std::string out;
			const auto topics = RE::MenuTopicManager::GetSingleton();
			if (topics) {
				out += std::format("manager: menu open {}, advance in progress {}, close in progress {}, line skipped {}, skip head response {}, "
								   "selected node {}, last picked '{}', root info {:08X}, last info {:08X}, blocking branches {}",
					topics->menuOpen, topics->advanceInProgress, topics->closeInProgress, topics->lineSkipped, topics->skipHeadResponse,
					topics->selectedResponseNode != nullptr, topics->lastSelectedDialogue ? topics->lastSelectedDialogue->topicText.c_str() : "",
					topics->rootTopicInfo ? topics->rootTopicInfo->GetFormID() : 0, topics->lastTopicInfo ? topics->lastTopicInfo->GetFormID() : 0,
					topics->blockingBranches.size());
				if (topics->dialogueList) {
					out += "; lines:";
					for (const auto line : *topics->dialogueList) {
						if (line) {
							out += std::format(" ['{}' topic {:08X} info {:08X} flags {}{}{} never said {}]", line->topicText.c_str(),
								line->parentTopic ? line->parentTopic->GetFormID() : 0, line->parentTopicInfo ? line->parentTopicInfo->GetFormID() : 0,
								line->unk10 ? 1 : 0, line->unk11 ? 1 : 0, line->unk12 ? 1 : 0, line->neverSaid);
						}
					}
				}
			}
			if (const auto dog = g_dog.get().get()) {
				const auto& data = dog->GetActorRuntimeData();
				out += std::format("; him: bool bits {:X}, voice timer {:.2f}", data.boolBits.underlying(), data.voiceTimer);
			}
			const auto ui = RE::UI::GetSingleton();
			const auto menu = ui ? ui->GetMenu(RE::DialogueMenu::MENU_NAME) : nullptr;
			if (menu && menu->uiMovie) {
				out += "; movie:";
				static constexpr std::array kPaths{ "eMenuState", "bAllowProgress", "bFadedIn", "iAllowProgressTimerID", "TopicList.iSelectedIndex",
					"TopicList.selectedIndex", "TopicList.EntriesA.length", "TopicList.entryList.length", "TopicList.bDisableInput",
					"TopicList.disableInput", "TopicList.bDisableSelection", "TopicList.disableSelection", "TopicList.iPlatform",
					"TopicListHolder._visible", "TopicListHolder._alpha", "TopicListHolder._currentframe", "_visible", "_alpha" };
				for (const auto path : kPaths) {
					RE::GFxValue value;
					const auto full = std::format("_root.DialogueMenu_mc.{}", path);
					if (!menu->uiMovie->GetVariable(&value, full.c_str()) || value.IsUndefined()) {
						continue;
					}
					if (value.IsNumber()) {
						out += std::format(" {}={}", path, value.GetNumber());
					} else if (value.IsBool()) {
						out += std::format(" {}={}", path, value.GetBool());
					} else if (value.IsString()) {
						out += std::format(" {}='{}'", path, value.GetString());
					} else {
						out += std::format(" {}=(object)", path);
					}
				}
			} else {
				out += "; no dialogue movie";
			}
			return out;
		}

		// The menu's movie takes a pick only once bAllowProgress is true, and only the game's "voice ready" notice
		// (then a 750 ms timer) sets it. Open on him with nothing being said and the flag still false, the notice
		// never came: every click is dropped. The movie's own SetAllowProgress is called for it.
		void AllowPicks(const char* a_when)
		{
			const auto topics = RE::MenuTopicManager::GetSingleton();
			const auto ui = RE::UI::GetSingleton();
			const auto menu = ui ? ui->GetMenu(RE::DialogueMenu::MENU_NAME) : nullptr;
			if (!topics || topics->currentTopicInfo || topics->isGreetingPlayer || !menu || !menu->uiMovie) {
				return;
			}
			RE::GFxValue allowed;
			if (!menu->uiMovie->GetVariable(&allowed, "_root.DialogueMenu_mc.bAllowProgress") || !allowed.IsBool() || allowed.GetBool()) {
				return;
			}
			const bool done = menu->uiMovie->Invoke("_root.DialogueMenu_mc.SetAllowProgress", nullptr, nullptr, 0);
			logs::info("Commands: dialogue: {}: the menu was never told his voice was ready, so it took no picks; picks allowed ({})", a_when,
				done ? "done" : "the call failed");
		}

		// The input that reaches the game while his dialogue is open: presses that arrive here and still pick nothing
		// were swallowed by a menu; none arriving at all means the input stopped before the game's own listeners.
		int g_pressKeyboard = 0;
		int g_pressMouse = 0;
		int g_pressGamepad = 0;
		int g_mouseMoves = 0;
		int g_pressLogged = 0;

		class DialogueInputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_events || !g_dialogueOnHim) {
					return RE::BSEventNotifyControl::kContinue;
				}
				for (auto event = *a_events; event; event = event->next) {
					if (event->GetEventType() == RE::INPUT_EVENT_TYPE::kMouseMove) {
						++g_mouseMoves;
						continue;
					}
					const auto button = event->AsButtonEvent();
					if (!button || !button->IsDown()) {
						continue;
					}
					const auto device = button->GetDevice();
					++(device == RE::INPUT_DEVICE::kKeyboard ? g_pressKeyboard : device == RE::INPUT_DEVICE::kMouse ? g_pressMouse : g_pressGamepad);
					if (g_pressLogged < 6) {
						// What the press changed, once the menu has had a moment to act on it.
						std::thread([session = Bridge::Session()] {
							std::this_thread::sleep_for(std::chrono::milliseconds(350));
							SKSE::GetTaskInterface()->AddTask([session] {
								if (session == Bridge::Session() && g_dialogueOnHim) {
									logs::info("Commands: dialogue: after a press: {} | {}", TopicState(), DeepState());
									if (!g_dialoguePicked && std::chrono::steady_clock::now() - g_dialogueOpened > std::chrono::milliseconds(1500)) {
										AllowPicks("after a press");
									}
								}
							});
						}).detach();
					}
					if (g_pressLogged < 12) {
						++g_pressLogged;
						logs::info("Commands: dialogue: press seen: device {}, code {}, event '{}'", static_cast<int>(device), button->GetIDCode(),
							button->QUserEvent().c_str());
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		DialogueInputSink g_dialogueInputSink;

		void DialogueOpened()
		{
			const auto handle = g_dog.get();
			const auto dog = handle.get();
			const auto topics = RE::MenuTopicManager::GetSingleton();
			if (!dog || !topics) {
				return;
			}
			const auto speaker = topics->speaker.get();
			const auto last = topics->lastSpeaker.get();
			if (speaker.get() != dog && !(speaker.get() == nullptr && last.get() == dog)) {
				return;  // someone else's dialogue
			}
			g_dialogueOnHim = true;
			g_dialoguePicked = false;
			g_dialogueOpened = std::chrono::steady_clock::now();
			g_pressKeyboard = g_pressMouse = g_pressGamepad = g_mouseMoves = g_pressLogged = 0;
			bool driven = false;
			bool noHeadTrack = false;
			dog->GetGraphVariableBool("bAnimationDriven", driven);
			dog->GetGraphVariableBool("bDisableHeadTrack", noHeadTrack);
			const auto package = dog->GetCurrentPackage();
			logs::info("Commands: dialogue opened on him: AI {}, nap {}, pose {}, downed {}, roam {}, run-off {}, combat {}, animation-driven {}, "
					   "head track off {}, sit {}, package {:08X}, command state {}",
				dog->IsAIEnabled() ? "on" : "OFF", Actions::NapOn(), Actions::PoseOn(), Actions::Downed(), Actions::Roaming(),
				g_state.phase != Phase::kNone, dog->IsInCombat(), driven, noHeadTrack,
				dog->AsActorState() ? static_cast<int>(dog->AsActorState()->GetSitSleepState()) : -1, package ? package->GetFormID() : 0,
				CommandState(dog));
			logs::info("Commands: dialogue: as it opens: {}", TopicState());
			logs::info("Commands: dialogue: as it opens: {}", MenuState());
			logs::info("Commands: dialogue: as it opens: {}", DeepState());
			std::thread([session = Bridge::Session()] {
				std::this_thread::sleep_for(std::chrono::milliseconds(1500));
				SKSE::GetTaskInterface()->AddTask([session] {
					if (session == Bridge::Session() && g_dialogueOnHim && !g_dialoguePicked) {
						logs::info("Commands: dialogue: 1.5 s on: {}", DeepState());
						AllowPicks("1.5 s on");
					}
				});
			}).detach();
			// Once more when the menu has settled: a greeting or a line of his that never ends shows here.
			std::thread([session = Bridge::Session()] {
				std::this_thread::sleep_for(std::chrono::seconds(3));
				SKSE::GetTaskInterface()->AddTask([session] {
					if (session == Bridge::Session() && g_dialogueOnHim && !g_dialoguePicked) {
						logs::info("Commands: dialogue: 3 s on, still open: {}", TopicState());
						logs::info("Commands: dialogue: 3 s on, still open: {}", MenuState());
						logs::info("Commands: dialogue: 3 s on, still open: {}", DeepState());
					}
				});
			}).detach();
			if (Actions::NapOn() || !dog->IsAIEnabled()) {
				logs::info("Commands: dialogue: he's woken so he can answer");
				Actions::Wake("spoken to");
				if (!dog->IsAIEnabled()) {
					dog->EnableAI(true);
					logs::info("Commands: dialogue: his AI was still off; switched on");
				}
			}
		}

		void DialogueClosed()
		{
			if (!g_dialogueOnHim) {
				return;
			}
			g_dialogueOnHim = false;
			logs::info("Commands: dialogue on him closed: line picked {}, presses seen: keyboard {}, mouse {}, gamepad {}, mouse moves {}",
				g_dialoguePicked, g_pressKeyboard, g_pressMouse, g_pressGamepad, g_mouseMoves);
			if (!g_dialoguePicked) {
				logs::info("Commands: dialogue on him closed after {:.1f} s with none of his lines picked ({})",
					std::chrono::duration<double>(std::chrono::steady_clock::now() - g_dialogueOpened).count(), TopicState());
			}
		}

		class DialogueSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
			{
				if (a_event && a_event->menuName == RE::DialogueMenu::MENU_NAME) {
					SKSE::GetTaskInterface()->AddTask([opening = a_event->opening] { opening ? DialogueOpened() : DialogueClosed(); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		DialogueSink g_dialogueSink;

		// Game thread: the player picked one of the lines.
		void Obey(Command a_command)
		{
			const auto handle = g_dog.get();
			const auto dog = handle.get();
			const auto now = std::chrono::steady_clock::now();
			if (!dog || dog->IsDead() || now - g_lastCommand < std::chrono::seconds(2)) {
				return;
			}
			g_lastCommand = now;
			g_dialoguePicked = true;
			const int state = CommandState(dog);
			switch (a_command) {
			case Command::kFeed:
				SoundCues::Play(dog, SoundCues::Cue::kHappyWhine);
				Actions::OfferFood(dog);
				break;
			case Command::kPet:
				Inputs::PetByDialogue(dog);
				break;
			case Command::kBall:
				SoundCues::Play(dog, SoundCues::Cue::kBark);
				if (!BallFindable(dog)) {
					logs::info("Commands: find your ball: nothing to go and get any more; nothing done");
					break;
				}
				Actions::Wake("told to find his ball");
				Actions::StopRoam("told to find his ball");
				if (Errand::StartFetchSphere(0, "dialogue line") != 0) {
					logs::info("Commands: find your ball: he sets off for it");
				} else {
					logs::info("Commands: find your ball: the errand couldn't start");
				}
				break;
			case Command::kFollow:
				SoundCues::Play(dog, SoundCues::Cue::kBark);
				Actions::Wake("told to follow");
				Actions::StopRoam("told to follow");
				if (state == 2) {
					// CompanionFollow never puts him on SeverActions' roster: a dog at home with an old wait mark on him
					// followed but wasn't a companion (2026-12-15). Only one already on the roster resumes; any other is
					// recruited, which ends the wait too.
					const auto id = dog->GetFormID();
					RE::Actor* asked = dog;
					const bool called = SeverStatic(
						"SeverActionsNativeExt"sv, "Native_GetIsFollower"sv, [id](const RE::BSScript::Variable& a_onRoster) {
							const bool onRoster = a_onRoster.IsBool() && a_onRoster.GetBool();
							SKSE::GetTaskInterface()->AddTask([id, onRoster] {
								const auto dog = RE::TESForm::LookupByID<RE::Actor>(id);
								if (!dog || dog->IsDead() || g_dogId.load() != id) {
									return;  // a load came between
								}
								if (onRoster) {
									logs::info("Commands: follow: a companion who was waiting; SeverActions' CompanionFollow");
									Sever(dog, "CompanionFollow"sv, false);
								} else {
									logs::info("Commands: follow: waiting but not on the roster; SeverActions' RegisterFollower (recruit)");
									Sever(dog, "RegisterFollower"sv, false);
								}
							});
						},
						asked);
					if (!called) {
						logs::info("Commands: follow: the roster couldn't be asked; SeverActions' RegisterFollower (recruit)");
						Sever(dog, "RegisterFollower"sv, false);
					}
				} else {
					logs::info("Commands: follow: SeverActions' RegisterFollower (recruit)");
					Sever(dog, "RegisterFollower"sv, false);
				}
				break;
			case Command::kWait:
				SoundCues::Play(dog, SoundCues::Cue::kBark);
				if (state != 3) {
					logs::info("Commands: stay: he isn't following (state {}); nothing done", state);
					break;
				}
				Actions::Wake("told to stay");
				Actions::StopRoam("told to stay");
				logs::info("Commands: stay: SeverActions' CompanionWait");
				Sever(dog, "CompanionWait"sv, false);
				break;
			case Command::kHome:
				SoundCues::Play(dog, SoundCues::Cue::kWhineSad);
				if (g_state.phase != Phase::kNone) {
					// Away already; and while he is, his SeverActions home name is the place he's staying at, not his home.
					logs::info("Commands: go home: a run-off is under way already; nothing done");
					break;
				}
				{
					const auto id = dog->GetFormID();
					RE::Actor* asked = dog;
					SeverNative(
						"Native_GetHome"sv, [id](const RE::BSScript::Variable& a_home) {
							std::string home = a_home.IsString() ? std::string(a_home.GetString()) : ""s;
							SKSE::GetTaskInterface()->AddTask([id, home = std::move(home)] {
								const auto dog = RE::TESForm::LookupByID<RE::Actor>(id);
								if (!dog || dog->IsDead() || g_dogId.load() != id || g_state.phase != Phase::kNone) {
									return;  // a load came between, or he has left already
								}
								Actions::Wake("told to go home");
								Actions::StopRoam("told to go home");
								if (!home.empty()) {
									logs::info("Commands: go home: his SeverActions home is '{}'; DismissCompanion", home);
									Sever(dog, "DismissCompanion"sv, false);
								} else {
									logs::info("Commands: go home: no SeverActions home; a run-off starts now");
									Start(dog, RandomPlace(), true);
								}
							});
						},
						asked);
				}
				break;
			}
		}

		class CommandSink final : public RE::BSTEventSink<RE::TESTopicInfoEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESTopicInfoEvent* a_event, RE::BSTEventSource<RE::TESTopicInfoEvent>*) override
			{
				if (!a_event || a_event->type != RE::TESTopicInfoEvent::TopicInfoEventType::kTopicBegin) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto data = RE::TESDataHandler::GetSingleton();
				if (!data) {
					return RE::BSEventNotifyControl::kContinue;
				}
				std::optional<Command> command;
				const auto info = a_event->topicInfoFormID;
				if (info == data->LookupFormID(kFollowInfo, kPlugin)) {
					command = Command::kFollow;
				} else if (info == data->LookupFormID(kWaitInfo, kPlugin)) {
					command = Command::kWait;
				} else if (info == data->LookupFormID(kHomeInfo, kPlugin)) {
					command = Command::kHome;
				} else if (info == data->LookupFormID(kFeedInfo, kPlugin)) {
					command = Command::kFeed;
				} else if (info == data->LookupFormID(kPetInfo, kPlugin)) {
					command = Command::kPet;
				} else if (info == data->LookupFormID(kBallInfo, kPlugin)) {
					command = Command::kBall;
				}
				if (command && info != 0) {
					SKSE::GetTaskInterface()->AddTask([command = *command] { Obey(command); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		CommandSink g_commandSink;
	}

	void RegisterCommands()
	{
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESTopicInfoEvent>(&g_commandSink);
		}
		if (const auto ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_dialogueSink);
			if (const auto input = RE::BSInputDeviceManager::GetSingleton()) {
				input->AddEventSink<RE::InputEvent*>(&g_dialogueInputSink);
			}
		}
	}

	void Update(RE::Actor* a_dog, const Settings& a_settings)
	{
		g_dog = a_dog ? a_dog->GetHandle() : RE::ActorHandle{};
		g_dogId = a_dog ? a_dog->GetFormID() : 0;
		PublishCommandState(a_dog);
		if (!a_dog) {
			return;
		}
		Step(a_dog, a_settings);
		PublishTravel(a_dog);
	}

	bool Active()
	{
		return g_active.load();
	}

	bool ApiTravel(std::uint32_t a_ref, CDAPI_TravelV1& a_out)
	{
		std::scoped_lock lock(g_travelLock);
		if (!g_travelPublished || a_ref == 0 || a_ref != g_travel.dogRefID) {
			return false;
		}
		a_out = g_travel;
		return true;
	}

	bool ApiRequestReturn(std::uint32_t a_ref)
	{
		if (a_ref == 0 || a_ref != g_dogId.load() || g_withPlayer.load()) {
			return false;
		}
		SKSE::GetTaskInterface()->AddTask([] {
			const auto dog = g_dog.get();
			if (SeekNow(dog.get())) {
				logs::info("Run-off: asked through the C API to come and find the player");
			} else {
				logs::info("Run-off: a C API request to find the player was dropped (he's with them, already on his way, or gone)");
			}
		});
		return true;
	}

	void SetFollower(RE::Actor* a_dog, bool a_follow)
	{
		Sever(a_dog, a_follow ? "RegisterFollower"sv : "UnregisterFollower"sv, !a_follow);
	}

	bool ApiRequestTravel(std::uint32_t a_ref, std::uint32_t a_target, const char* a_name)
	{
		if (a_ref == 0 || a_ref != g_dogId.load() || a_target == 0) {
			return false;
		}
		Custom custom{ a_target, a_name ? std::string(a_name).substr(0, 127) : ""s };
		SKSE::GetTaskInterface()->AddTask([custom = std::move(custom)] {
			const auto dog = g_dog.get();
			if (!dog || dog->IsDead()) {
				logs::warn("Run-off: a C API request to travel to {:08X} was dropped: he isn't here", custom.ref);
				return;
			}
			if (custom.ref == 0x14) {
				SeekNow(dog.get());
				return;
			}
			const auto target = RE::TESForm::LookupByID<RE::TESObjectREFR>(custom.ref);
			if (!target || target->IsDeleted()) {
				logs::warn("Run-off: a C API request to travel to {:08X} was dropped: no such reference (it must be persistent)", custom.ref);
				return;
			}
			const bool following = g_state.phase == Phase::kNone && Actions::IsFollowing(dog.get());
			if (following) {
				Sever(dog.get(), "UnregisterFollower"sv, true);
			}
			StartTrip(dog.get(), 0, nullptr, &custom);
			const auto place = Current();
			logs::info("Run-off: asked through the C API to travel to {} {} ({:08X}); he stays there until asked to move", place ? place->name : "-"s,
				place ? place->where : ""s, custom.ref);
			if (following) {
				TellLeft(dog.get());
			}
		});
		return true;
	}

	std::string Fact()
	{
		std::scoped_lock lock(g_factLock);
		return g_fact;
	}

	bool ApplyDebugSet(std::string_view a_text)
	{
		if (a_text != "runoff" && !a_text.starts_with("runoff ")) {
			return false;
		}
		const auto dog = g_dog.get();
		const auto rest = a_text.size() > 7 ? a_text.substr(7) : ""sv;
		if (rest.empty()) {
			Start(dog.get(), RandomPlace());  // an inn or a named spot
		} else if (rest == "end") {
			End(dog.get(), false);
		} else if (rest == "recover") {
			End(dog.get(), true);
		} else if (rest == "where") {
			Where(dog.get());
		} else if (rest == "seek") {
			if (!SeekNow(dog.get())) {
				logs::info("Run-off: nothing to seek from (he's with the player, or already on his way back)");
			}
		} else if (rest == "restless") {
			const auto s = SnapshotSettings();
			const auto text = std::format("Run-off: {:.1f} game days since he came back (wait {} days after {} trip(s), Days Between {}), restlessness {:.1f}%, next roll {:.1f}%{}{}",
				Today() - g_trigger.backDay, WaitDays(s), g_trigger.trips, s.runoffCooldown, g_trigger.restlessness, RollChance(s), g_trigger.urge ? ", has the urge" : "",
				s.runoffEnabled ? "" : " (Run-off: Enabled is off)");
			logs::info("{}", text);
			Notify::Show(text);
		} else if (rest == "urge") {
			g_trigger.urge = true;
			g_trigger.backDay = -1000.0f;  // well past Days Between (0 would mean "first time" and start it afresh)
			g_sessionDay = Today() - kHour;
			logs::info("Run-off: urge given; he slips away the next time the player isn't watching (outdoors in Skyrim)");
		} else if (rest == "spots") {
			const auto spots = ListSpots();
			logs::info("Run-off: {} named spot(s) from SkyrimNet's Places", spots.size());
			for (const auto& spot : spots) {
				logs::info("Run-off:   '{}' {} | {} | {:.0f},{:.0f},{:.0f} in {:08X}", spot.name, Near(spot.owner), spot.key, spot.pos.x, spot.pos.y,
					spot.pos.z, spot.space->GetFormID());
			}
			Notify::Show(std::format("Run-off: {} named spot(s); see CanineDrives.log", spots.size()));
		} else if (rest == "spot" || rest.starts_with("spot ")) {
			auto       spots = ListSpots();
			const auto want = Lower(rest.size() > 5 ? rest.substr(5) : ""sv);
			std::erase_if(spots, [&](const NamedSpot& a_spot) { return !want.empty() && Lower(a_spot.name).find(want) == std::string::npos; });
			if (spots.empty()) {
				logs::warn("debug.set '{}': no named spot{} (mark one in SkyrimNet's Places with an HJ_ prefix)", a_text,
					want.empty() ? ""s : std::format(" matching '{}'", want));
			} else {
				const auto pick = std::uniform_int_distribution<std::size_t>(0, spots.size() - 1)(Rng());
				Start(dog.get(), Pick{ 0, std::move(spots[pick]) });
			}
		} else {
			const auto it = std::ranges::find(kPlaces, rest, &Place::key);
			if (it == kPlaces.end()) {
				logs::warn("debug.set '{}': unknown place; one of banneredmare, sleepinggiant, winkingskeever, silverblood, candlehearth, "
						   "beeandbarb, moorside, windpeak, frozenhearth, deadmansdrink, frostfruit, braidwood, nightgate, oldhroldan, vilemyr",
					a_text);
			} else {
				Start(dog.get(), Pick{ static_cast<std::int32_t>(it - kPlaces.begin()), std::nullopt });
			}
		}
		return true;
	}

	void ResetSession()
	{
		g_sessionDay = -1.0f;
		g_atDoorDay = -1.0f;
		g_wanderLogAt.reset();
		g_wanderLogs = 0;
		g_applied = false;
		g_commandState = -1;
		g_ballFindable = -1;
		g_dog = {};
		Unpublish();
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		if (a_intfc->OpenRecord(kTriggerRecord, 3)) {
			a_intfc->WriteRecordData(g_trigger.backDay);
			a_intfc->WriteRecordData(g_trigger.restlessness);
			a_intfc->WriteRecordData(g_trigger.nextRollDay);
			a_intfc->WriteRecordData(g_trigger.urge);
			a_intfc->WriteRecordData(g_trigger.trips);
			a_intfc->WriteRecordData(g_trigger.tripId);
			a_intfc->WriteRecordData(g_trigger.everFollowed);
		}
		if (g_state.phase == Phase::kNone || !a_intfc->OpenRecord(kRecord, 6)) {
			return;
		}
		a_intfc->WriteRecordData(g_state.phase);
		a_intfc->WriteRecordData(g_state.place);
		a_intfc->WriteRecordData(g_state.leftDay);
		a_intfc->WriteRecordData(g_state.arrivedDay);
		a_intfc->WriteRecordData(g_state.boost);
		a_intfc->WriteRecordData(g_state.aggression);
		a_intfc->WriteRecordData(g_state.nearDay);
		// v4: what SeverActions had before.
		a_intfc->WriteRecordData(g_state.remembered);
		a_intfc->WriteRecordData(g_state.savedExcluded);
		const auto length = static_cast<std::uint32_t>(g_state.savedHome.size());
		a_intfc->WriteRecordData(length);
		if (length > 0) {
			a_intfc->WriteRecordData(g_state.savedHome.data(), length);
		}
		// v5: the named spot.
		const auto keyLength = static_cast<std::uint32_t>(g_state.spotKey.size());
		a_intfc->WriteRecordData(keyLength);
		if (keyLength > 0) {
			a_intfc->WriteRecordData(g_state.spotKey.data(), keyLength);
		}
		a_intfc->WriteRecordData(g_state.spotMarker);
		// v6: a C API trip, and when the phase began.
		a_intfc->WriteRecordData(g_state.customRef);
		const auto nameLength = static_cast<std::uint32_t>(g_state.customName.size());
		a_intfc->WriteRecordData(nameLength);
		if (nameLength > 0) {
			a_intfc->WriteRecordData(g_state.customName.data(), nameLength);
		}
		a_intfc->WriteRecordData(g_state.held);
		a_intfc->WriteRecordData(g_state.sinceDay);
	}

	bool LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_type, std::uint32_t a_version)
	{
		if (a_type == kTriggerRecord) {
			Trigger trigger;
			if (a_version >= 1 && a_version <= 3 && a_intfc->ReadRecordData(trigger.backDay) == sizeof(trigger.backDay) &&
				a_intfc->ReadRecordData(trigger.restlessness) == sizeof(trigger.restlessness) &&
				a_intfc->ReadRecordData(trigger.nextRollDay) == sizeof(trigger.nextRollDay) && a_intfc->ReadRecordData(trigger.urge) == sizeof(trigger.urge) &&
				(a_version < 2 || a_intfc->ReadRecordData(trigger.trips) == sizeof(trigger.trips)) &&
				(a_version < 3 || (a_intfc->ReadRecordData(trigger.tripId) == sizeof(trigger.tripId) &&
									  a_intfc->ReadRecordData(trigger.everFollowed) == sizeof(trigger.everFollowed)))) {
				if (a_version < 3) {
					trigger.tripId = trigger.trips;         // a save from before the API: his trips so far, as near as it's known
					trigger.everFollowed = trigger.trips > 0;  // (he's also marked the first tick he's seen following)
				}
				g_trigger = trigger;  // a v1 save: no trips yet
			}
			return true;
		}
		if (a_type != kRecord) {
			return false;
		}
		const auto readString = [a_intfc](std::string& a_out) {
			std::uint32_t length = 0;
			if (a_intfc->ReadRecordData(length) != sizeof(length) || length >= 4096) {
				return false;
			}
			a_out.resize(length);
			return length == 0 || a_intfc->ReadRecordData(a_out.data(), length) == length;
		};
		State state;
		bool  ok = a_version >= 1 && a_version <= 6 && a_intfc->ReadRecordData(state.phase) == sizeof(state.phase) &&
		          a_intfc->ReadRecordData(state.place) == sizeof(state.place) && a_intfc->ReadRecordData(state.leftDay) == sizeof(state.leftDay) &&
		          a_intfc->ReadRecordData(state.arrivedDay) == sizeof(state.arrivedDay) &&
		          (a_version < 2 || (a_intfc->ReadRecordData(state.boost) == sizeof(state.boost) &&
		                                a_intfc->ReadRecordData(state.aggression) == sizeof(state.aggression))) &&
		          (a_version < 3 || a_intfc->ReadRecordData(state.nearDay) == sizeof(state.nearDay)) && state.phase <= Phase::kWaiting;
		if (ok && a_version >= 4) {
			if (!(a_intfc->ReadRecordData(state.remembered) == sizeof(state.remembered) &&
					a_intfc->ReadRecordData(state.savedExcluded) == sizeof(state.savedExcluded) && readString(state.savedHome))) {
				state.remembered = false;
				state.savedHome.clear();
				ok = a_version < 5;  // v4 ended here anyway; v5 needs what follows
			}
		}
		if (ok && a_version >= 5) {
			ok = readString(state.spotKey) && a_intfc->ReadRecordData(state.spotMarker) == sizeof(state.spotMarker);
			if (ok && state.spotMarker) {
				RE::FormID resolved = 0;
				state.spotMarker = a_intfc->ResolveFormID(state.spotMarker, resolved) ? resolved : 0;
			}
		}
		if (ok && a_version >= 6) {
			ok = a_intfc->ReadRecordData(state.customRef) == sizeof(state.customRef) && readString(state.customName) &&
			     a_intfc->ReadRecordData(state.held) == sizeof(state.held) && a_intfc->ReadRecordData(state.sinceDay) == sizeof(state.sinceDay);
			if (ok && state.customRef) {
				RE::FormID resolved = 0;
				if (a_intfc->ResolveFormID(state.customRef, resolved)) {
					state.customRef = resolved;
				} else {
					logs::warn("Run-off: the reference {:08X} he was sent to is no longer in the load order; he heads for an inn instead", state.customRef);
					state.customRef = 0;
					state.customName.clear();
					state.held = false;
					state.place = 0;
				}
			}
		} else if (ok) {
			state.sinceDay = state.phase == Phase::kTravelling ? state.leftDay : state.phase == Phase::kLoitering ? state.arrivedDay : 0.0f;
		}
		// No place at all: he set out from home to find the player (seeking, then waiting).
		const bool placeOk = (state.place >= 0 && state.place < static_cast<std::int32_t>(kPlaces.size())) ||
		                     (state.place == -1 && (!state.spotKey.empty() || state.customRef != 0 || state.phase >= Phase::kSeeking));
		if (ok && placeOk) {
			// A load in mid-greet: the greet itself isn't saved, so he waits where he is.
			if (state.phase == Phase::kGreeting) {
				state.phase = Phase::kWaiting;
				state.nearDay = 0.0f;  // set on the first tick
			}
			g_state = state;
			g_active = g_state.phase != Phase::kNone;
		}
		g_applied = false;
		g_remembering = false;
		g_hoursLeftLogged = -1;
		g_marker = {};  // made again where he stands
		g_spot.reset();
		g_spotMarker = {};
		return true;
	}

	void Revert()
	{
		g_trigger = {};
		g_sessionDay = -1.0f;
		g_state = {};
		g_spot.reset();
		g_spotMarker = {};
		g_active = false;
		g_applied = false;
		g_remembering = false;
		SetFact("");
		Unpublish();
	}
}
