// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "errand.h"

#include "actions.h"
#include "ball.h"
#include "bridge.h"
#include "notify.h"
#include "runoff.h"
#include "sphere.h"

#include <atomic>

namespace Canine::Errand
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto       kPlugin = "SN_Dog.esp"sv;
		constexpr auto       kSeverPlugin = "SeverActions.esp"sv;
		constexpr RE::FormID kQuestId = 0x000849;     // CD_ErrandQuest
		constexpr std::uint32_t kTargetAlias = 2;     // Target: keeps a lead's target persistent while it runs
		constexpr RE::FormID kRunPackage = 0x00082F;  // CD_RunOffTravel (run to the linked ref, cross-cell)
		constexpr RE::FormID kRunKeyword = 0x00082E;  // CD_RunOffTargetKW
		constexpr RE::FormID kWalkPackage = 0x02B051; // SeverActions_TravelWalk (the same at a walk)
		constexpr RE::FormID kWalkKeyword = 0x02B050; // SeverActions_TravelTargetKW
		constexpr RE::FormID kHoldPackage = 0x0654E2; // Skyrim.esm: the wait the naps use
		constexpr std::int32_t kPriority = 95;        // over the run-off's 90 and his follow

		constexpr float kDefaultRadius = 250.0f;   // a lead's "there"
		constexpr float kLeadWait = 1000.0f;       // the player this far behind: he stops for them...
		constexpr float kLeadResume = 500.0f;      // ...until they're this close
		constexpr float kLeadDone = 700.0f;        // the player this close to the target: reached
		constexpr float kTakeReachLoaded = 180.0f; // close enough to take the sphere (in sight)
		constexpr float kTakeReachUnseen = 400.0f; // ...out of sight (positions are coarse while unloaded)
		constexpr float kHomeDrop = 300.0f;        // back beside the player: the fetch is done (his held-sphere drop lets it go)
		constexpr float kFarAway = 3500.0f;        // a fetch further than this (or in another cell): he leaves the follower list
		constexpr float kHeadway = 60.0f;
		constexpr auto  kNoHeadway = 60s;          // in sight and no closer for this long: he can't get there
		constexpr auto  kNudge = 3s;               // standing still with ground to cover: his AI is restarted
		constexpr auto  kAimEvery = 8s;            // the run to the player re-aimed (the player moves)
		constexpr auto  kBarkEvery = 10s;
		constexpr float kMaxDaysUnseen = 2.0f;     // a fetch out of sight gives up after this many game days
		// Load doors (2026-12-09: with the sphere a cell or two away he stood at the door, and the errand timed out).
		constexpr auto  kDoorWait = 3s;            // standing this long by a load door on the way elsewhere: he's put through it
		constexpr float kDoorStill = 40.0f;        // moved less than this: standing
		constexpr float kLoadDoorReach = 250.0f;
		constexpr float kElsewhereStride = 300.0f; // the target elsewhere: moving on this far counts as headway

		constexpr std::size_t kMaxText = 512;      // a description or source in the save

		enum class Mode : std::uint32_t { kNone = CDAPI_ERRAND_MODE_NONE, kLead = CDAPI_ERRAND_MODE_LEAD, kFetch = CDAPI_ERRAND_MODE_FETCH };
		enum class State : std::uint32_t
		{
			kIdle = CDAPI_ERRAND_IDLE,
			kGoing = CDAPI_ERRAND_GOING,
			kWaiting = CDAPI_ERRAND_WAITING,
			kAtTarget = CDAPI_ERRAND_AT_TARGET,
			kReturning = CDAPI_ERRAND_RETURNING,
			kDone = CDAPI_ERRAND_DONE,
			kFailed = CDAPI_ERRAND_FAILED,
			kCancelled = CDAPI_ERRAND_CANCELLED,
		};

		struct Run
		{
			std::uint32_t id = 0;
			Mode          mode = Mode::kNone;
			State         state = State::kIdle;
			std::uint32_t flags = 0;
			RE::FormID    target = 0;
			float         radius = kDefaultRadius;
			std::string   description;
			std::string   source;
			std::string   result;
			float         startedDay = 0.0f;
			float         stateSinceDay = 0.0f;
			bool          unregistered = false;  // he was taken off the follower list for this errand
			bool          arrivedSent = false;
			bool          toldWaiting = false;
			bool          toHolder = false;      // a fetch turned lead: someone has the sphere
			float         closest = 1e9f;
			Clock::time_point closestAt{};
			Clock::time_point nudgedAt{};
			Clock::time_point nextBark{};
			Clock::time_point nextAim{};
			RE::NiPoint3      stillAt;             // where he last stood (load doors)
			Clock::time_point stillSince{};
			RE::NiPoint3      strideFrom;          // the target elsewhere: headway by ground covered
			RE::FormID        space = 0;           // the cell or worldspace he was last in
			std::vector<RE::FormID> doors;         // load doors he went through this leg, and their far sides (never back)
		};

		Run               g_run;      // game thread
		bool              g_active = false;
		std::atomic_bool  g_activeFlag{ false };
		std::atomic<RE::FormID> g_dogId{ 0 };
		std::atomic_uint32_t    g_nextId{ 0 };
		RE::TESPackage*   g_applied = nullptr;
		std::uint32_t     g_loadEnded = 0;  // an errand a load cut short: its ErrandEnded goes out on the next tick
		RE::FormID        g_loadEndedTarget = 0;

		// The errand in the save (2026-12-20). Read before the dog is found again, so it waits for the first tick with him.
		struct Saved
		{
			std::uint32_t id = 0;
			std::uint32_t mode = 0;
			std::uint32_t state = 0;
			std::uint32_t flags = 0;
			std::uint32_t package = 0;  // the override on him: 0 none, 1 run, 2 walk, 3 hold
			RE::FormID    target = 0;
			float         startedDay = 0.0f;
			std::uint8_t  unregistered = 0;
			std::uint8_t  toHolder = 0;
			std::string   description;
			std::string   source;

			// The player's own "go find your ball" carries on; what another mod asked for is that mod's to ask again.
			bool Resumes() const
			{
				return source != "C API" && (mode == CDAPI_ERRAND_MODE_FETCH || toHolder);
			}
		};
		std::optional<Saved> g_saved;
		bool                 g_recordRead = false;  // the save had an errand record (0.26.46 on)
		bool                 g_checkOld = false;    // a save from before that: look for a fetch under way in it

		std::mutex     g_lock;
		CDAPI_ErrandV1 g_snap{};
		std::string    g_fact;
		bool           g_snapValid = false;

		float Today()
		{
			const auto calendar = RE::Calendar::GetSingleton();
			return calendar ? calendar->GetCurrentGameTime() : 0.0f;
		}

		template <class T>
		T* Form(RE::FormID a_id, std::string_view a_plugin)
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<T>(a_id, a_plugin) : nullptr;
		}

		std::string Name(RE::TESObjectREFR* a_ref, std::string_view a_fallback)
		{
			const char* name = a_ref ? a_ref->GetDisplayFullName() : nullptr;
			return name && *name ? name : std::string(a_fallback);
		}

		bool SameSpace(RE::TESObjectREFR* a_a, RE::TESObjectREFR* a_b)
		{
			if (!a_a || !a_b) {
				return false;
			}
			const auto cellA = a_a->GetParentCell();
			const auto cellB = a_b->GetParentCell();
			if (!cellA || !cellB) {
				return false;
			}
			if (cellA->IsInteriorCell() || cellB->IsInteriorCell()) {
				return cellA == cellB;
			}
			return a_a->GetWorldspace() == a_b->GetWorldspace();
		}

		float Distance(RE::TESObjectREFR* a_a, RE::TESObjectREFR* a_b)
		{
			return SameSpace(a_a, a_b) ? a_a->GetPosition().GetDistance(a_b->GetPosition()) : -1.0f;
		}

		void SendEvent(const char* a_name, std::string_view a_str, RE::FormID a_sender)
		{
			if (const auto source = SKSE::GetModCallbackEventSource()) {
				SKSE::ModCallbackEvent event{ a_name, RE::BSFixedString(std::string(a_str)), static_cast<float>(g_run.id),
					a_sender ? RE::TESForm::LookupByID(a_sender) : nullptr };
				source->SendEvent(&event);
			}
		}

		// --- packages: PapyrusUtil's ActorUtil overrides, as the run-off and the roams use ---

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
				logs::warn("Errand: ActorUtil could not be called (is PapyrusUtil installed?)");
			}
		}

		RE::TESPackage* RunPackage() { return Form<RE::TESPackage>(kRunPackage, kPlugin); }
		RE::TESPackage* WalkPackage() { return Form<RE::TESPackage>(kWalkPackage, kSeverPlugin); }
		RE::TESPackage* HoldPackage() { return Form<RE::TESPackage>(kHoldPackage, "Skyrim.esm"sv); }

		// One of ours at a time; the same one again is left alone.
		void Apply(RE::Actor* a_dog, RE::TESPackage* a_package)
		{
			if (a_package == g_applied) {
				return;
			}
			if (g_applied) {
				Override(a_dog, g_applied, false);
			}
			g_applied = a_package;
			if (a_package) {
				Override(a_dog, a_package, true);
			}
		}

		void Aim(RE::Actor* a_dog, RE::TESObjectREFR* a_at)
		{
			if (const auto keyword = Form<RE::BGSKeyword>(kRunKeyword, kPlugin)) {
				a_dog->extraList.SetLinkedRef(a_at, keyword);
			}
			if (const auto keyword = Form<RE::BGSKeyword>(kWalkKeyword, kSeverPlugin)) {
				a_dog->extraList.SetLinkedRef(a_at, keyword);
			}
		}

		void FillTarget(RE::TESObjectREFR* a_ref)
		{
			const auto quest = Form<RE::TESQuest>(kQuestId, kPlugin);
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (quest && player) {
				if (!quest->IsRunning()) {
					quest->Start();
				}
				quest->ForceRefIntoAlias(kTargetAlias, a_ref ? a_ref : player);
			}
		}

		void Tell(RE::Actor* a_dog, std::string a_line)
		{
			if (g_run.flags & CDAPI_ERRAND_FLAG_SILENT || !a_dog) {
				return;
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			Bridge::PostEvent(std::move(a_line), a_dog->GetFormID(), player ? player->GetFormID() : 0);
		}

		void SetState(State a_state)
		{
			if (g_run.state != a_state) {
				g_run.state = a_state;
				g_run.stateSinceDay = Today();
			}
		}

		void Publish(RE::Actor* a_dog)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto target = g_run.target ? RE::TESForm::LookupByID<RE::TESObjectREFR>(g_run.target) : nullptr;
			CDAPI_ErrandV1 snap{};
			snap.structSize = sizeof(snap);
			snap.apiVersion = CDAPI_VERSION;
			snap.dogRefID = g_dogId.load();
			snap.errandID = g_run.id;
			snap.mode = static_cast<std::uint32_t>(g_run.mode);
			snap.state = static_cast<std::uint32_t>(g_run.state);
			snap.flags = g_run.flags | (a_dog && a_dog->Is3DLoaded() ? CDAPI_ERRAND_FLAG_LOADED : 0u);
			snap.targetRefID = g_run.state == State::kReturning ? 0x14 : g_run.target;
			snap.startedGameTime = g_run.startedDay;
			snap.stateSinceGameTime = g_run.stateSinceDay;
			snap.targetDistance = g_run.state == State::kReturning ? Distance(a_dog, player) : Distance(a_dog, target);
			snap.playerDistance = Distance(a_dog, player);
			const auto copy = [](char* a_dst, std::size_t a_size, std::string_view a_text) {
				const auto n = (std::min)(a_size - 1, a_text.size());
				std::memcpy(a_dst, a_text.data(), n);
				a_dst[n] = '\0';
			};
			copy(snap.description, sizeof(snap.description), g_run.description);
			copy(snap.result, sizeof(snap.result), g_run.result);

			std::string fact;
			const std::string dog = a_dog ? Name(a_dog, "The dog") : "The dog";
			const std::string who = player ? Name(player, "the player") : "the player";
			if (g_active) {
				switch (g_run.state) {
				case State::kGoing:
					fact = g_run.mode == Mode::kFetch ? std::format("{} is off to fetch his sphere from {}.", dog, g_run.description) :
					                                    std::format("{} is leading {} to {}.", dog, who, g_run.description);
					break;
				case State::kWaiting:
					fact = std::format("{} is leading {} to {}, and has stopped to let them catch up.", dog, who, g_run.description);
					break;
				case State::kAtTarget:
					fact = std::format("{} has found {} and is waiting there for {}.", dog, g_run.description, who);
					break;
				case State::kReturning:
					fact = std::format("{} has his sphere in his jaws and is bringing it back to {}.", dog, who);
					break;
				default:
					break;
				}
			}
			std::scoped_lock lock(g_lock);
			g_snap = snap;
			g_fact = std::move(fact);
			g_snapValid = true;
		}

		void Finish(RE::Actor* a_dog, State a_state, std::string a_result)
		{
			if (!g_active) {
				return;
			}
			if (a_dog) {
				Apply(a_dog, nullptr);
				a_dog->EvaluatePackage(true, true);
				if (g_run.unregistered) {
					RunOff::SetFollower(a_dog, true);
				}
			}
			FillTarget(nullptr);
			const auto target = g_run.target;
			g_run.result = std::move(a_result);
			SetState(a_state);
			g_active = false;
			g_activeFlag = false;
			logs::info("Errand {}: ended, {}", g_run.id, g_run.result);
			SendEvent("CanineDrives_ErrandEnded", g_run.result, target);
			Publish(a_dog);
		}

		bool CanStart(RE::Actor* a_dog, std::string& a_why)
		{
			if (!a_dog || a_dog->IsDead()) {
				a_why = "failed: he isn't here";
			} else if (RunOff::Active()) {
				a_why = "failed: he's away on his own";
			} else if (Actions::Downed()) {
				a_why = "failed: he's hurt";
			} else {
				return true;
			}
			return false;
		}

		std::uint32_t Begin(RE::Actor* a_dog, Mode a_mode, RE::TESObjectREFR* a_target, float a_radius, std::string a_description,
			std::uint32_t a_flags, std::string_view a_source, std::uint32_t a_id)
		{
			if (g_active) {
				Finish(a_dog, State::kCancelled, "replaced");
			}
			g_saved.reset();  // one from the save not taken up yet: this one takes its place
			g_checkOld = false;
			g_run = {};
			g_run.id = a_id ? a_id : ++g_nextId;
			g_run.mode = a_mode;
			g_run.flags = a_flags;
			g_run.target = a_target->GetFormID();
			g_run.radius = a_radius > 0.0f ? a_radius : kDefaultRadius;
			g_run.description = std::move(a_description);
			g_run.source = std::string(a_source);
			g_run.startedDay = Today();
			g_run.closestAt = Clock::now();
			g_active = true;
			g_activeFlag = true;
			SetState(State::kGoing);
			Actions::StopRoam("an errand");
			Actions::Wake("an errand");
			FillTarget(a_target);
			Aim(a_dog, a_target);
			const bool distant = !SameSpace(a_dog, a_target) || a_dog->GetPosition().GetDistance(a_target->GetPosition()) > kFarAway;
			if (a_mode == Mode::kFetch && distant && Actions::IsFollowing(a_dog)) {
				RunOff::SetFollower(a_dog, false);
				g_run.unregistered = true;
			}
			Apply(a_dog, a_mode == Mode::kFetch || (a_flags & CDAPI_ERRAND_FLAG_RUN) ? RunPackage() : WalkPackage());
			const float d = Distance(a_dog, a_target);
			logs::info("Errand {} ({}): {} to {:08X} '{}' ({}), radius {:.0f}, flags {:#x}", g_run.id, g_run.source,
				a_mode == Mode::kFetch ? "fetch" : "lead", g_run.target, g_run.description, d >= 0 ? std::format("{:.0f} units", d) : "elsewhere"s,
				g_run.radius, a_flags);
			if (!(a_flags & CDAPI_ERRAND_FLAG_SILENT) && a_dog->Is3DLoaded()) {
				Actions::Bark(a_dog, false);
			}
			Publish(a_dog);
			return g_run.id;
		}

		// The fetch's target this tick: the sphere or its holder; someone carrying it turns the fetch into a lead.
		RE::TESObjectREFR* FetchTarget(RE::Actor* a_dog)
		{
			const auto where = Sphere::Location();
			if (where == Sphere::Where::kActor && !g_run.toHolder) {
				const auto holder = Sphere::Holder();
				g_run.toHolder = true;
				g_run.mode = Mode::kLead;
				g_run.description = std::format("{}, who has his sphere", Name(holder, "someone"));
				logs::info("Errand {}: someone has the sphere ({}); he'll lead the player to them instead", g_run.id, Name(holder, "?"));
				if (holder) {
					g_run.target = holder->GetFormID();
					FillTarget(holder);
					Aim(a_dog, holder);
				}
				if (g_run.unregistered) {
					RunOff::SetFollower(a_dog, true);  // a lead goes with the player
					g_run.unregistered = false;
				}
				Apply(a_dog, WalkPackage());
			}
			return Sphere::Target();
		}

		void TakeSphere(RE::Actor* a_dog)
		{
			const auto ball = Ball::Form();
			const auto where = Sphere::Location();
			if (where == Sphere::Where::kWorld) {
				if (const auto world = Sphere::WorldRef(); world && ball) {
					// Into his jaws (his inventory, as Fetch does): the container event moves the sphere's tracking to him.
					a_dog->AddObjectToContainer(ball, nullptr, 1, nullptr);
					world->Disable();
					world->SetDelete(true);
				}
			} else if (where == Sphere::Where::kContainer) {
				if (const auto holder = Sphere::Holder(); holder && ball) {
					holder->RemoveItem(ball, 1, RE::ITEM_REMOVE_REASON::kStoreInContainer, nullptr, a_dog);
				}
			}
			if (a_dog->Is3DLoaded()) {
				Ball::ShowInMouth(a_dog, true);
			}
			const auto player = RE::PlayerCharacter::GetSingleton();
			logs::info("Errand {}: took the sphere ({}); bringing it back", g_run.id, a_dog->Is3DLoaded() ? "in sight" : "out of sight");
			Tell(a_dog, std::format("{} snatched up his sphere and set off back to {} with it in his jaws.", Name(a_dog, "The dog"), Name(player, "the player")));
			g_run.closest = 1e9f;
			g_run.closestAt = Clock::now();
			g_run.nextAim = Clock::now() + kAimEvery;
			g_run.doors.clear();  // the way back goes through the doors he came by
			SetState(State::kReturning);
			Aim(a_dog, player);
			Apply(a_dog, RunPackage());
			a_dog->EvaluatePackage(true, true);
		}

		RE::FormID SpaceOf(RE::TESObjectREFR* a_ref)
		{
			const auto cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (cell && cell->IsInteriorCell()) {
				return cell->GetFormID();
			}
			const auto world = a_ref ? a_ref->GetWorldspace() : nullptr;
			return world ? world->GetFormID() : 0;
		}

		// The target is in another cell and he has stood a few seconds by a load door: he's put through it (his travel
		// package brought him to it; the engine's own door use is slow and now and then never happens). A door that
		// leads straight to the target's space is preferred; a door he came through this leg is never taken back.
		void LoadDoorAssist(RE::Actor* a_dog, RE::TESObjectREFR* a_target)
		{
			const auto now = Clock::now();
			const auto pos = a_dog->GetPosition();
			if (!a_dog->Is3DLoaded() || !a_target || SameSpace(a_dog, a_target) || a_dog->IsInCombat() || pos.GetDistance(g_run.stillAt) > kDoorStill) {
				g_run.stillAt = pos;
				g_run.stillSince = now;
				return;
			}
			const auto tes = RE::TES::GetSingleton();
			if (now - g_run.stillSince < kDoorWait || !tes) {
				return;
			}
			const auto         wanted = SpaceOf(a_target);
			RE::TESObjectREFR* best = nullptr;
			RE::FormID         bestFar = 0;
			float              bestScore = 1e9f;
			tes->ForEachReferenceInRange(a_dog, kLoadDoorReach, [&](RE::TESObjectREFR* a_ref) {
				using Result = RE::BSContainer::ForEachResult;
				const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
				if (!base || !base->Is(RE::FormType::Door) || a_ref->IsDisabled() || a_ref->IsDeleted() || a_ref->IsLocked()) {
					return Result::kContinue;
				}
				const auto teleport = a_ref->extraList.GetByType<RE::ExtraTeleport>();
				const auto farDoor = teleport && teleport->teleportData ? teleport->teleportData->linkedDoor.get() : RE::NiPointer<RE::TESObjectREFR>{};
				if (!farDoor || std::ranges::find(g_run.doors, a_ref->GetFormID()) != g_run.doors.end()) {
					return Result::kContinue;
				}
				float score = a_ref->GetPosition().GetDistance(pos);
				if (wanted != 0 && SpaceOf(farDoor.get()) == wanted) {
					score -= 10000.0f;  // straight to where the target is
				}
				if (score < bestScore) {
					bestScore = score;
					best = a_ref;
					bestFar = farDoor->GetFormID();
				}
				return Result::kContinue;
			});
			g_run.stillSince = now;  // with no door here: look again in a few seconds
			if (!best) {
				return;
			}
			g_run.doors.push_back(best->GetFormID());
			g_run.doors.push_back(bestFar);
			const auto base = best->GetBaseObject();
			const bool done = best->ActivateRef(a_dog, 0, nullptr, 1, false);
			logs::info("Errand {}: he stood at load door {:08X} '{}' ({:.0f} units); put through it{}{}", g_run.id, best->GetFormID(),
				base && base->GetName() ? base->GetName() : "", best->GetPosition().GetDistance(pos), bestScore < 0.0f ? " (it leads to where the target is)" : "",
				done ? "" : " - the activation was refused");
			g_run.closestAt = now;
		}

		// In sight, no closer for a long while: he can't get there. Standing still with ground to cover: restart his AI.
		bool Progress(RE::Actor* a_dog, float a_distance, float a_reach)
		{
			const auto now = Clock::now();
			if (a_distance >= 0.0f && a_distance <= g_run.closest - kHeadway) {
				g_run.closest = a_distance;
				g_run.closestAt = now;
			}
			// The target elsewhere (no distance to measure): a new cell, or ground covered, is headway.
			if (const auto space = SpaceOf(a_dog); space != g_run.space) {
				if (g_run.space != 0) {
					logs::info("Errand {}: he's through to {:08X}", g_run.id, space);
				}
				g_run.space = space;
				g_run.closest = 1e9f;
				g_run.closestAt = now;
				g_run.strideFrom = a_dog->GetPosition();
			} else if (a_distance < 0.0f && a_dog->GetPosition().GetDistance(g_run.strideFrom) > kElsewhereStride) {
				g_run.strideFrom = a_dog->GetPosition();
				g_run.closestAt = now;
			}
			if (!a_dog->Is3DLoaded()) {
				g_run.closestAt = now;  // unloaded positions move in jumps: no stall test out of sight
				return true;
			}
			if (now - g_run.closestAt >= kNoHeadway) {
				return false;
			}
			if (a_distance > a_reach && !a_dog->IsMoving() && now - g_run.nudgedAt >= kNudge) {
				g_run.nudgedAt = now;
				a_dog->EvaluatePackage(true, true);
			}
			return true;
		}

		void Signal(RE::Actor* a_dog)
		{
			const auto now = Clock::now();
			if (now < g_run.nextBark || !a_dog->Is3DLoaded() || g_run.flags & CDAPI_ERRAND_FLAG_SILENT) {
				return;
			}
			g_run.nextBark = now + kBarkEvery;
			Actions::Bark(a_dog, false);
		}

		void UpdateLead(RE::Actor* a_dog, RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_target)
		{
			const float toTarget = Distance(a_dog, a_target);
			const float playerBehind = Distance(a_dog, a_player);
			const float playerToTarget = Distance(a_player, a_target);
			switch (g_run.state) {
			case State::kGoing:
				if (toTarget >= 0.0f && toTarget <= g_run.radius) {
					SetState(State::kAtTarget);
					Apply(a_dog, HoldPackage());
					logs::info("Errand {}: at the target", g_run.id);
					Tell(a_dog, std::format("{} stopped at {} and barked, waiting for {}.", Name(a_dog, "The dog"), g_run.description, Name(a_player, "the player")));
					if (!g_run.arrivedSent) {
						g_run.arrivedSent = true;
						SendEvent("CanineDrives_ErrandArrived", "", g_run.target);
					}
					break;
				}
				if (!(g_run.flags & CDAPI_ERRAND_FLAG_NO_WAIT) && a_dog->Is3DLoaded() && (playerBehind < 0.0f || playerBehind > kLeadWait)) {
					SetState(State::kWaiting);
					Apply(a_dog, HoldPackage());
					if (!g_run.toldWaiting) {
						g_run.toldWaiting = true;
						Tell(a_dog, std::format("{} stopped and looked back for {}, waiting for them to catch up.", Name(a_dog, "The dog"), Name(a_player, "the player")));
					}
					break;
				}
				// At the player's pace: a run while they run (or always, with the RUN flag), else a walk.
				Apply(a_dog, g_run.flags & CDAPI_ERRAND_FLAG_RUN || a_player->IsRunning() || a_player->AsActorState()->IsSprinting() ? RunPackage() : WalkPackage());
				LoadDoorAssist(a_dog, a_target);
				if (!Progress(a_dog, toTarget, g_run.radius)) {
					Finish(a_dog, State::kFailed, "failed: can't get there");
				}
				break;
			case State::kWaiting:
				if (playerBehind >= 0.0f && playerBehind <= kLeadResume) {
					SetState(State::kGoing);
					g_run.closestAt = Clock::now();
					break;
				}
				g_run.closestAt = Clock::now();
				Signal(a_dog);
				break;
			case State::kAtTarget:
				if (g_run.toHolder) {
					// He stays on whoever has his sphere, growling, until it changes hands (Update sees that).
					if (toTarget > g_run.radius * 3.0f) {
						SetState(State::kGoing);
					} else {
						Signal(a_dog);
					}
					break;
				}
				if (playerToTarget >= 0.0f && playerToTarget <= kLeadDone) {
					if (g_run.flags & CDAPI_ERRAND_FLAG_STAY) {
						if (g_run.result.empty()) {
							g_run.result = "reached";
							SendEvent("CanineDrives_ErrandEnded", "reached", g_run.target);  // he stays until cancelled
						}
						break;
					}
					Tell(a_dog, std::format("{} led {} to {}.", Name(a_dog, "The dog"), Name(a_player, "the player"), g_run.description));
					Finish(a_dog, State::kDone, "reached");
					break;
				}
				if (toTarget > g_run.radius * 3.0f) {
					SetState(State::kGoing);  // pushed off it (a fight, a crowd): back to it
					break;
				}
				Signal(a_dog);
				break;
			default:
				break;
			}
		}

		void UpdateFetch(RE::Actor* a_dog, RE::PlayerCharacter* a_player)
		{
			const auto where = Sphere::Location();
			if (g_run.state == State::kGoing) {
				if (where == Sphere::Where::kPlayer) {
					Finish(a_dog, State::kDone, "fetched");  // the player found it first
					return;
				}
				if (where == Sphere::Where::kDog) {
					SetState(State::kReturning);  // he has it already (picked up on the way)
					Aim(a_dog, a_player);
					Apply(a_dog, RunPackage());
					return;
				}
				const auto target = FetchTarget(a_dog);
				if (g_run.mode == Mode::kLead) {
					return;  // someone has it: from here it's a lead (handled next tick)
				}
				if (!target) {
					Finish(a_dog, State::kFailed, "failed: the sphere is gone");
					return;
				}
				if (target->GetFormID() != g_run.target) {
					g_run.target = target->GetFormID();
					FillTarget(target);
					Aim(a_dog, target);
					a_dog->EvaluatePackage(true, true);
				}
				const float d = Distance(a_dog, target);
				const float reach = a_dog->Is3DLoaded() ? kTakeReachLoaded : kTakeReachUnseen;
				if (d >= 0.0f && d <= reach) {
					TakeSphere(a_dog);
					return;
				}
				LoadDoorAssist(a_dog, target);
				if (!Progress(a_dog, d, reach)) {
					Finish(a_dog, State::kFailed, "failed: can't get to it");
				} else if (!a_dog->Is3DLoaded() && Today() - g_run.startedDay > kMaxDaysUnseen) {
					Finish(a_dog, State::kFailed, "failed: took too long");
				}
				return;
			}
			if (g_run.state == State::kReturning) {
				const float d = Distance(a_dog, a_player);
				if (d >= 0.0f && d <= kHomeDrop && a_dog->Is3DLoaded()) {
					// Beside the player: his held-sphere drop (Actions) lets it go at their feet in a moment.
					Finish(a_dog, State::kDone, "fetched");
					return;
				}
				const auto now = Clock::now();
				if (now >= g_run.nextAim) {
					g_run.nextAim = now + kAimEvery;
					Aim(a_dog, a_player);
					a_dog->EvaluatePackage(true);
				}
				LoadDoorAssist(a_dog, a_player);
				if (!Progress(a_dog, d, kHomeDrop)) {
					// He keeps the sphere; it comes back whenever he's next beside the player.
					Finish(a_dog, State::kFailed, "failed: can't get back");
				}
			}
		}
	}

	namespace
	{
		RE::TESPackage* PackageOf(std::uint32_t a_code)
		{
			return a_code == 1 ? RunPackage() : a_code == 2 ? WalkPackage() : a_code == 3 ? HoldPackage() : nullptr;
		}

		std::uint32_t CodeOf(RE::TESPackage* a_package)
		{
			return !a_package ? 0u : a_package == RunPackage() ? 1u : a_package == WalkPackage() ? 2u : 3u;
		}

		// A save from before errands were kept (up to 0.26.45): the quest's Target alias still holds what he was sent
		// to, where a finished errand leaves the player in it.
		std::optional<Saved> FromOldSave(RE::Actor* a_dog)
		{
			const auto quest = Form<RE::TESQuest>(kQuestId, kPlugin);
			if (!quest) {
				return std::nullopt;
			}
			RE::NiPointer<RE::TESObjectREFR> at;
			{
				RE::BSReadLockGuard locker(quest->aliasAccessLock);
				if (const auto it = quest->refAliasMap.find(kTargetAlias); it != quest->refAliasMap.end()) {
					at = it->second.get();
				}
			}
			if (!at || at->IsPlayerRef()) {
				return std::nullopt;
			}
			const auto where = Sphere::Location();
			const bool carrying = where == Sphere::Where::kDog;
			if (!carrying && ((where != Sphere::Where::kWorld && where != Sphere::Where::kContainer) || Sphere::Target() != at.get())) {
				return std::nullopt;
			}
			Saved saved;
			saved.mode = CDAPI_ERRAND_MODE_FETCH;
			saved.state = carrying ? CDAPI_ERRAND_RETURNING : CDAPI_ERRAND_GOING;
			saved.package = 1;
			saved.target = at->GetFormID();
			saved.startedDay = Today();
			saved.unregistered = Actions::IsFollowing(a_dog) ? 0 : 1;
			saved.description = "where it was left";
			saved.source = "an older save";
			return saved;
		}

		// First tick with him after a load: the errand in the save carries on, or what it left on him is cleared.
		void AfterLoad(RE::Actor* a_dog)
		{
			if (std::exchange(g_checkOld, false)) {
				g_saved = FromOldSave(a_dog);
			}
			if (!g_saved) {
				return;
			}
			const Saved saved = std::move(*g_saved);
			g_saved.reset();
			const auto left = PackageOf(saved.package);
			if (!saved.Resumes()) {
				// The run package is the run-off's too: on one, it stays.
				g_applied = left == RunPackage() && RunOff::Active() ? nullptr : left;
				Apply(a_dog, nullptr);
				FillTarget(nullptr);
				a_dog->EvaluatePackage(true, true);
				if (saved.unregistered) {
					RunOff::SetFollower(a_dog, true);
				}
				logs::info("Errand {}: under way in this save, asked for by another mod; ended", saved.id);
				return;
			}
			const auto where = Sphere::Location();
			const auto sphere = Sphere::Target();
			g_run = {};
			g_run.id = saved.id ? saved.id : ++g_nextId;
			g_run.mode = saved.toHolder ? Mode::kLead : Mode::kFetch;
			g_run.flags = saved.flags;
			g_run.target = sphere ? sphere->GetFormID() : saved.target;
			g_run.description = saved.description;
			g_run.source = saved.source;
			g_run.startedDay = saved.startedDay;
			g_run.stateSinceDay = Today();
			g_run.unregistered = saved.unregistered != 0;
			g_run.toHolder = saved.toHolder != 0;
			g_run.closestAt = Clock::now();
			// With it in his jaws he's on the way back; otherwise he's still on the way to it, whatever the save said.
			const bool back = !g_run.toHolder && where == Sphere::Where::kDog;
			g_run.state = back ? State::kReturning : State::kGoing;
			g_active = true;
			g_activeFlag = true;
			RE::TESObjectREFR* at = back ? RE::PlayerCharacter::GetSingleton() : sphere;
			if (at) {
				Aim(a_dog, at);
			}
			if (!back && sphere) {
				FillTarget(sphere);
			}
			const auto wanted = g_run.toHolder ? WalkPackage() : RunPackage();
			g_applied = left;
			if (left == wanted) {
				Override(a_dog, wanted, true);  // again: whether the save kept it isn't ours to know
			} else {
				Apply(a_dog, wanted);
			}
			a_dog->EvaluatePackage(true, true);
			logs::info("Errand {} ({}): carries on after the load, {}{}", g_run.id, g_run.source,
				back ? "bringing the sphere back"s : std::format("on the way to {:08X} '{}'", g_run.target, g_run.description),
				g_run.unregistered ? "; back on the follower list when it's done" : "");
		}
	}

	std::uint32_t StartLead(RE::TESObjectREFR* a_target, float a_radius, std::string a_description, std::uint32_t a_flags,
		std::string_view a_source, std::uint32_t a_id)
	{
		const auto dog = RE::TESForm::LookupByID<RE::Actor>(g_dogId.load());
		std::string why;
		if (!a_target) {
			why = "failed: no target";
		} else if (CanStart(dog, why)) {
			if (a_description.empty()) {
				a_description = Name(a_target, "a place he knows");
			}
			return Begin(dog, Mode::kLead, a_target, a_radius, std::move(a_description), a_flags, a_source, a_id);
		}
		g_run = {};
		g_run.id = a_id ? a_id : ++g_nextId;
		g_run.result = why;
		g_run.state = State::kFailed;
		logs::info("Errand {} ({}): lead refused, {}", g_run.id, a_source, why);
		SendEvent("CanineDrives_ErrandEnded", why, a_target ? a_target->GetFormID() : 0);
		Publish(dog);
		return 0;
	}

	std::uint32_t StartFetchSphere(std::uint32_t a_flags, std::string_view a_source, std::uint32_t a_id)
	{
		const auto dog = RE::TESForm::LookupByID<RE::Actor>(g_dogId.load());
		std::string why;
		const auto where = Sphere::Location();
		const auto target = Sphere::Target();
		if (CanStart(dog, why)) {
			if (where == Sphere::Where::kPlayer) {
				why = "failed: the player has it";
			} else if (where == Sphere::Where::kDog) {
				why = "failed: he has it already";
			} else if (!target) {
				why = "failed: nobody knows where it is";
			} else {
				CDAPI_SphereV1 info{};
				Sphere::ApiGet(info);
				std::string place = info.place[0] ? std::string(info.place) : "";
				std::string description = where == Sphere::Where::kWorld ? (place.empty() ? "where it was left"s : std::format("around {}", place)) :
				                          std::format("{}{}", Name(target, "a container"), place.empty() ? "" : std::format(" in {}", place));
				const auto mode = where == Sphere::Where::kActor ? Mode::kLead : Mode::kFetch;
				if (mode == Mode::kLead) {
					description = std::format("{}, who has his sphere", Name(target, "someone"));
				}
				const auto id = Begin(dog, mode, target, kDefaultRadius, std::move(description), a_flags, a_source, a_id);
				g_run.toHolder = mode == Mode::kLead;
				if (dog && !(a_flags & CDAPI_ERRAND_FLAG_SILENT)) {
					Tell(dog, mode == Mode::kLead ?
					              std::format("{} put his nose down and set off after the scent of his sphere, toward whoever has it.", Name(dog, "The dog")) :
					              std::format("{} put his nose down and set off to find his sphere.", Name(dog, "The dog")));
				}
				return id;
			}
		}
		g_run = {};
		g_run.id = a_id ? a_id : ++g_nextId;
		g_run.result = why;
		g_run.state = State::kFailed;
		logs::info("Errand {} ({}): fetch refused, {}", g_run.id, a_source, why);
		SendEvent("CanineDrives_ErrandEnded", why, 0);
		Publish(dog);
		return 0;
	}

	bool Cancel(std::uint32_t a_id, const char* a_result)
	{
		if (!g_active || (a_id && a_id != g_run.id)) {
			return false;
		}
		Finish(RE::TESForm::LookupByID<RE::Actor>(g_dogId.load()), State::kCancelled, a_result ? a_result : "cancelled");
		return true;
	}

	bool Active()
	{
		return g_activeFlag.load();
	}

	std::string Fact()
	{
		std::scoped_lock lock(g_lock);
		return g_fact;
	}

	void Update(RE::Actor* a_dog)
	{
		if (a_dog) {
			g_dogId = a_dog->GetFormID();
		}
		if (g_loadEnded) {
			const auto id = g_run.id;
			g_run.id = g_loadEnded;
			SendEvent("CanineDrives_ErrandEnded", "load", g_loadEndedTarget);
			g_run.id = id;
			g_loadEnded = 0;
		}
		if (a_dog && !g_active) {
			AfterLoad(a_dog);
		}
		if (!g_active) {
			Publish(a_dog);
			return;
		}
		const auto player = RE::PlayerCharacter::GetSingleton();
		if (!a_dog || a_dog->IsDead()) {
			Finish(a_dog, State::kFailed, "failed: he isn't here");
			return;
		}
		if (RunOff::Active()) {
			Finish(a_dog, State::kCancelled, "cancelled");
			return;
		}
		if (a_dog->IsInCombat() || (player && player->IsInCombat() && a_dog->Is3DLoaded())) {
			Publish(a_dog);  // a fight comes first; the errand picks up after it
			return;
		}
		if (g_run.toHolder && Sphere::Location() != Sphere::Where::kActor) {
			// The one carrying it lost it (beaten, talked out of it, traded): the player has it now, or it fell or went
			// into a container, which makes it an ordinary fetch again.
			if (Sphere::Location() == Sphere::Where::kPlayer) {
				Tell(a_dog, std::format("{} has his sphere back in {}'s hands, and his tail says so.", Name(a_dog, "The dog"), Name(player, "the player")));
				Finish(a_dog, State::kDone, "fetched");
				return;
			}
			g_run.toHolder = false;
			g_run.mode = Mode::kFetch;
			SetState(State::kGoing);
			Apply(a_dog, RunPackage());
		}
		if (g_run.mode == Mode::kFetch) {
			UpdateFetch(a_dog, player);
		} else {
			const auto target = RE::TESForm::LookupByID<RE::TESObjectREFR>(g_run.target);
			if (!target || target->IsDeleted()) {
				Finish(a_dog, State::kFailed, "failed: the target is gone");
				return;
			}
			UpdateLead(a_dog, player, target);
		}
		if (g_active) {
			Publish(a_dog);
		}
	}

	void ResetSession()
	{
		g_loadEnded = 0;
		g_checkOld = !std::exchange(g_recordRead, false);
		if (g_active && !(g_saved && g_saved->Resumes() && g_saved->id == g_run.id)) {
			g_loadEnded = g_run.id;
			g_loadEndedTarget = g_run.target;
			logs::info("Errand {}: a load cut it short", g_run.id);
		} else if (!g_active && g_saved && !g_saved->Resumes()) {
			g_loadEnded = g_saved->id;
			g_loadEndedTarget = g_saved->target;
		}
		g_active = false;
		g_activeFlag = false;
		g_applied = nullptr;  // the loaded game has its own overrides (an errand's, if saved mid-errand: AfterLoad)
		g_run.state = g_run.id ? State::kCancelled : State::kIdle;
		g_run.result = g_run.id ? "load" : "";
		std::scoped_lock lock(g_lock);
		g_snapValid = false;
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		if (g_checkOld && !g_active) {
			return;  // an older save not looked into yet: saved again as it was
		}
		if (!a_intfc->OpenRecord(kRecord, 1)) {
			return;
		}
		Saved now;
		if (g_active) {
			now = { g_run.id, static_cast<std::uint32_t>(g_run.mode), static_cast<std::uint32_t>(g_run.state), g_run.flags, CodeOf(g_applied),
				g_run.target, g_run.startedDay, static_cast<std::uint8_t>(g_run.unregistered), static_cast<std::uint8_t>(g_run.toHolder),
				g_run.description, g_run.source };
		} else if (g_saved) {
			now = *g_saved;  // loaded, and he hasn't turned up yet
		}
		const auto text = [&](const std::string& a_text) {
			const auto size = static_cast<std::uint32_t>((std::min)(a_text.size(), kMaxText));
			a_intfc->WriteRecordData(size);
			if (size) {
				a_intfc->WriteRecordData(a_text.data(), size);
			}
		};
		a_intfc->WriteRecordData(now.mode);  // 0: none under way
		a_intfc->WriteRecordData(now.id);
		a_intfc->WriteRecordData(now.state);
		a_intfc->WriteRecordData(now.flags);
		a_intfc->WriteRecordData(now.package);
		a_intfc->WriteRecordData(now.target);
		a_intfc->WriteRecordData(now.startedDay);
		a_intfc->WriteRecordData(now.unregistered);
		a_intfc->WriteRecordData(now.toHolder);
		text(now.description);
		text(now.source);
	}

	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version)
	{
		g_recordRead = true;
		if (a_version != 1) {
			return;
		}
		Saved saved;
		const auto text = [&](std::string& a_text) {
			std::uint32_t size = 0;
			if (!a_intfc->ReadRecordData(size) || size > kMaxText) {
				return false;
			}
			a_text.resize(size);
			return size == 0 || a_intfc->ReadRecordData(a_text.data(), size) == size;
		};
		if (!a_intfc->ReadRecordData(saved.mode) || !a_intfc->ReadRecordData(saved.id) || !a_intfc->ReadRecordData(saved.state) ||
			!a_intfc->ReadRecordData(saved.flags) || !a_intfc->ReadRecordData(saved.package) || !a_intfc->ReadRecordData(saved.target) ||
			!a_intfc->ReadRecordData(saved.startedDay) || !a_intfc->ReadRecordData(saved.unregistered) ||
			!a_intfc->ReadRecordData(saved.toHolder) || !text(saved.description) || !text(saved.source)) {
			logs::warn("Errand: the save's record could not be read");
			return;
		}
		if (saved.mode == CDAPI_ERRAND_MODE_NONE) {
			return;
		}
		RE::FormID resolved = 0;
		saved.target = saved.target && a_intfc->ResolveFormID(saved.target, resolved) ? resolved : 0;
		if (g_nextId < saved.id) {
			g_nextId = saved.id;  // ids stay unique
		}
		g_saved = std::move(saved);
	}

	void Revert()
	{
		g_saved.reset();
		g_recordRead = false;
		g_checkOld = false;
	}

	namespace
	{
		RE::FormID g_mark = 0;  // debug.set "errand mark": a persistent XMarker where the player stood
	}

	bool ApplyDebugSet(std::string_view a_text)
	{
		if (a_text == "errand sphere") {
			logs::info("debug.set '{}': {}", a_text, StartFetchSphere(0, "debug.set") ? "fetching" : "refused (see above)");
		} else if (a_text == "errand mark") {
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto base = RE::TESForm::LookupByID<RE::TESBoundObject>(0x00003B);  // XMarker
			const auto marker = player && base ? player->PlaceObjectAtMe(base, true) : RE::NiPointer<RE::TESObjectREFR>{};
			g_mark = marker ? marker->GetFormID() : 0;
			logs::info("debug.set '{}': marker {:08X} where the player stands", a_text, g_mark);
			Notify::Show(g_mark ? "Spot marked for his errand." : "Couldn't mark the spot.");
		} else if (a_text == "errand lead") {
			const auto mark = g_mark ? RE::TESForm::LookupByID<RE::TESObjectREFR>(g_mark) : nullptr;
			logs::info("debug.set '{}': {}", a_text, mark && StartLead(mark, 0.0f, "the spot you marked", 0, "debug.set") ? "leading" : "no mark, or refused");
		} else if (a_text == "errand cancel") {
			logs::info("debug.set '{}': {}", a_text, Cancel(0, "cancelled") ? "cancelled" : "nothing running");
		} else if (a_text == "sphere where") {
			CDAPI_SphereV1 info{};
			const char* names[] = { "unknown", "with the player", "in his jaws", "in the world", "in a container", "carried by someone" };
			const bool ok = Sphere::ApiGet(info);
			const auto text = ok ? std::format("Sphere: {} {}{} ({:.0f},{:.0f}) ref {:08X} holder {:08X}", names[info.where < 6 ? info.where : 0], info.place,
				info.holderName[0] ? std::format(" / {}", info.holderName) : ""s, info.x, info.y, info.sphereRefID, info.holderRefID) : "Sphere: not known yet"s;
			logs::info("debug.set '{}': {}", a_text, text);
			Notify::Show(text);
		} else if (a_text.starts_with("sphere place ")) {
			RE::FormID id = 0;
			try {
				id = static_cast<RE::FormID>(std::stoul(std::string(a_text.substr(13)), nullptr, 16));
			} catch (...) {
			}
			const auto holder = id ? RE::TESForm::LookupByID<RE::TESObjectREFR>(id) : nullptr;
			logs::info("debug.set '{}': {}", a_text, holder && Sphere::Place(holder) ? "placed" : "no such reference");
		} else {
			return false;
		}
		return true;
	}

	// --- C API ---

	bool ApiGet(std::uint32_t a_ref, CDAPI_ErrandV1& a_out)
	{
		if (!a_ref || a_ref != g_dogId.load()) {
			return false;
		}
		std::scoped_lock lock(g_lock);
		if (!g_snapValid) {
			return false;
		}
		a_out = g_snap;
		return true;
	}

	std::uint32_t ApiStartLead(std::uint32_t a_ref, std::uint32_t a_target, float a_radius, const char* a_description, std::uint32_t a_flags)
	{
		if (!a_ref || a_ref != g_dogId.load() || !a_target) {
			return 0;
		}
		const auto id = ++g_nextId;
		std::string description = a_description ? a_description : "";
		SKSE::GetTaskInterface()->AddTask([id, a_target, a_radius, description = std::move(description), a_flags]() mutable {
			StartLead(RE::TESForm::LookupByID<RE::TESObjectREFR>(a_target), a_radius, std::move(description), a_flags, "C API", id);
		});
		return id;
	}

	std::uint32_t ApiStartFetchSphere(std::uint32_t a_ref, std::uint32_t a_flags)
	{
		if (!a_ref || a_ref != g_dogId.load()) {
			return 0;
		}
		const auto id = ++g_nextId;
		SKSE::GetTaskInterface()->AddTask([id, a_flags] { StartFetchSphere(a_flags, "C API", id); });
		return id;
	}

	bool ApiCancel(std::uint32_t a_ref, std::uint32_t a_id)
	{
		if (!a_ref || a_ref != g_dogId.load()) {
			return false;
		}
		SKSE::GetTaskInterface()->AddTask([a_id] { Cancel(a_id, "cancelled"); });
		return true;
	}

	bool ApiPlaceSphere(std::uint32_t a_holder)
	{
		if (!a_holder) {
			return false;
		}
		SKSE::GetTaskInterface()->AddTask([a_holder] {
			const auto holder = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_holder);
			if (!Sphere::Place(holder)) {
				logs::warn("Sphere: a C API request to place it in {:08X} was dropped (not found)", a_holder);
			}
		});
		return true;
	}
}
