// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "ball.h"
#include "ears.h"

#include "actions.h"
#include "magelight.h"
#include "notify.h"

namespace Canine::Ball
{
	namespace
	{
		using Clock = std::chrono::steady_clock;

		constexpr auto        kPlugin = "SN_Dog.esp"sv;
		constexpr RE::FormID  kBallId = 0x000832;   // HjaltiBall (MISC), filled in once the record is written
		constexpr RE::FormID  kPowerId = 0x000834;  // HjaltiBallThrowPower (SPEL, lesser power)

		// Wind-up: a tap is a soft toss, a full charge (kFullCharge s held) the longest throw.
		constexpr float kMinHold = 0.10f;
		constexpr float kFullCharge = 1.20f;
		constexpr float kMinSpeed = 400.0f;   // game units / s
		constexpr float kMaxSpeed = 1100.0f;  // the range cap: ~1300 u carry on flat ground; at 1600 throws went 3000+ and the follower catch-up teleported him back (2026-11-25)
		constexpr float kLift = 0.45f;        // added to the aim's up component: a level aim leaves at about 24 degrees
		constexpr auto  kThrowGap = 600ms;    // one throw per press; also stops double events

		// Flight and landing. In the air: no drag, so it carries. On the first impact (it was falling and suddenly
		// isn't): heavy damping, so it skids and rolls a short way, then stops.
		constexpr float kLandedLinearDamping = 2.5f;
		constexpr float kLandedAngularDamping = 6.0f;
		constexpr float kFallingZ = -150.0f;  // u/s: falling fast enough that a sudden stop is a landing
		constexpr auto  kWatchStep = 30ms;
		constexpr int   kWatchSteps = 200;  // 6 s, then it is left to the physics as set

		std::atomic<RE::FormID> g_lastThrown{ 0 };
		std::atomic<RE::FormID> g_landed{ 0 };  // the last thrown sphere that has come down (first impact)
		bool                    g_winding = false;  // the Shout button went down with the power selected
		Clock::time_point       g_lastThrow{};

		RE::TESObjectMISC* BallForm()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data && kBallId ? data->LookupForm<RE::TESObjectMISC>(kBallId, kPlugin) : nullptr;
		}

		RE::SpellItem* PowerForm()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data && kPowerId ? data->LookupForm<RE::SpellItem>(kPowerId, kPlugin) : nullptr;
		}

		std::int32_t BallsCarried(RE::PlayerCharacter* a_player, RE::TESObjectMISC* a_ball)
		{
			const auto counts = a_player->GetInventoryCounts([a_ball](RE::TESBoundObject& a_object) { return &a_object == a_ball; });
			const auto it = counts.find(a_ball);
			return it != counts.end() ? it->second : 0;
		}

		// NPCDogHuskyBarkDistant, at the player (the clip itself is the far-off one). Game thread.
		void DistantBark()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto data = RE::TESDataHandler::GetSingleton();
			const auto descriptor = data ? data->LookupForm<RE::BGSSoundDescriptorForm>(0x002877, "Dawnguard.esm"sv) : nullptr;
			const auto audio = RE::BSAudioManager::GetSingleton();
			const auto node = player ? player->Get3D() : nullptr;
			if (!descriptor || !audio || !node) {
				logs::info("Ball: distant bark not played");
				return;
			}
			RE::BSSoundHandle handle;
			if (audio->GetSoundHandle(handle, descriptor) && handle.IsValid()) {
				handle.SetPosition(player->GetPosition());
				handle.SetObjectToFollow(node);
				handle.Play();
			}
		}

		void Teach(RE::PlayerCharacter* a_player)
		{
			const auto power = PowerForm();
			if (power && a_player && !a_player->HasSpell(power)) {
				a_player->AddSpell(power);
				logs::info("Ball: taught {}", power->GetName());
				// The first time: a distant husky bark, and the popup.
				std::thread([] {
					std::this_thread::sleep_for(700ms);
					SKSE::GetTaskInterface()->AddTask([] { DistantBark(); });
				}).detach();
				Magelight::Toast("Power added", power->GetName(), "Hold the power key to wind up, release to throw. Somewhere, a dog is listening.");
			}
		}

		bool PowerSelected(RE::PlayerCharacter* a_player)
		{
			const auto power = PowerForm();
			return power && a_player && a_player->GetActorRuntimeData().selectedPower == power;
		}

		// Where the sphere leaves from: the right hand in third person, a little in front of the eyes in first.
		RE::NiPoint3 ReleasePoint(RE::PlayerCharacter* a_player, const RE::NiPoint3& a_forward)
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			const bool firstPerson = camera && camera->IsInFirstPerson();
			if (!firstPerson) {
				if (const auto root = a_player->Get3D(false)) {
					if (const auto hand = root->GetObjectByName("NPC R Hand [RHnd]"sv)) {
						return hand->world.translate + a_forward * 20.0f;
					}
				}
			}
			if (camera && camera->cameraRoot) {
				return camera->cameraRoot->world.translate + a_forward * 45.0f + RE::NiPoint3{ 0.0f, 0.0f, -15.0f };
			}
			auto pos = a_player->GetPosition();
			pos.z += 100.0f;
			return pos + a_forward * 40.0f;
		}

		RE::NiPoint3 AimDirection(RE::PlayerCharacter* a_player)
		{
			RE::NiPoint3 dir;
			const auto   camera = RE::PlayerCamera::GetSingleton();
			if (camera && camera->cameraRoot) {
				const auto& m = camera->cameraRoot->world.rotate;
				dir = { m.entry[0][1], m.entry[1][1], m.entry[2][1] };  // the camera's forward (Y) axis
			} else {
				const float yaw = a_player->GetAngleZ();
				dir = { std::sin(yaw), std::cos(yaw), 0.0f };
			}
			dir.z += kLift;
			const float len = dir.Length();
			return len > 0.0f ? dir / len : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
		}

		RE::hkpRigidBody* HavokBody(RE::TESObjectREFR* a_ref)
		{
			const auto root = a_ref ? a_ref->Get3D() : nullptr;
			const auto collision = root ? root->GetCollisionObject() : nullptr;
			const auto body = collision ? collision->GetRigidBody() : nullptr;
			return body ? body->GetRigidBody() : nullptr;
		}

		// The glow and sparkle (defined further down) switched on as it leaves the hand, and the light kept on it in flight.
		void GlowNow(RE::TESObjectREFR* a_sphere);
		void LightFollow(RE::TESObjectREFR* a_sphere);

		// Polls the thrown sphere's vertical speed; the first time a fall stops short (it hit something), damps it
		// down so it doesn't roll far. Game thread.
		void WatchFlight(RE::FormID a_ref, float a_lastZ, int a_stepsLeft)
		{
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref);
			const auto hk = ref && !ref->IsDeleted() ? HavokBody(ref) : nullptr;
			if (!hk || a_stepsLeft <= 0) {
				g_landed = a_ref;  // no body any more, or watched long enough: count it as down
				return;
			}
			if (a_stepsLeft % 3 == 0) {
				LightFollow(ref);  // ~10 times a second while it's up
			}
			alignas(16) float v[4];
			_mm_store_ps(v, hk->motion.linearVelocity.quad);
			const float z = v[2] * RE::bhkWorld::GetWorldScaleInverse();  // back to game units
			if (a_lastZ < kFallingZ && z > a_lastZ * 0.5f) {
				hk->motion.motionState.linearDamping = kLandedLinearDamping;
				hk->motion.motionState.angularDamping = kLandedAngularDamping;
				logs::info("Ball: {:08X} landed (fall {:.0f} -> {:.0f} u/s), damping on", a_ref, a_lastZ, z);
				g_landed = a_ref;
				return;
			}
			std::thread([=] {
				std::this_thread::sleep_for(kWatchStep);
				SKSE::GetTaskInterface()->AddTask([=] { WatchFlight(a_ref, z, a_stepsLeft - 1); });
			}).detach();
		}

		// The dropped sphere has no body until its 3D loads (a frame or two): keep trying for a moment, then set
		// its velocity once. Game thread.
		void Launch(RE::FormID a_ref, RE::NiPoint3 a_from, RE::NiPoint3 a_velocity, int a_triesLeft)
		{
			const auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_ref);
			if (!ref || ref->IsDeleted()) {
				return;
			}
			const auto root = ref->Get3D();
			const auto collision = root ? root->GetCollisionObject() : nullptr;
			const auto body = collision ? collision->GetRigidBody() : nullptr;
			if (!body) {
				if (a_triesLeft <= 0) {
					logs::warn("Ball: {:08X} never got a physics body; it just drops", a_ref);
					return;
				}
				std::thread([=] {
					std::this_thread::sleep_for(50ms);
					SKSE::GetTaskInterface()->AddTask([=] { Launch(a_ref, a_from, a_velocity, a_triesLeft - 1); });
				}).detach();
				return;
			}
			ref->SetPosition(a_from);
			if (const auto hk = body->GetRigidBody()) {
				hk->motion.motionState.linearDamping = 0.0f;
				hk->motion.motionState.angularDamping = 0.5f;
			}
			const float scale = RE::bhkWorld::GetWorldScale();  // game units -> havok units
			body->SetLinearVelocity(RE::hkVector4(a_velocity.x * scale, a_velocity.y * scale, a_velocity.z * scale, 0.0f));
			body->SetAngularVelocity(RE::hkVector4(0.0f, 0.0f, 0.0f, 0.0f));  // no spin: spin is what made it roll on
			logs::info("Ball: {:08X} launched at {:.0f} u/s", a_ref, a_velocity.Length());
			GlowNow(ref);
			WatchFlight(a_ref, a_velocity.z, kWatchSteps);
		}

		// Game thread.
		void Throw(float a_held)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ball = BallForm();
			const auto ui = RE::UI::GetSingleton();
			if (!player || !ball || (ui && ui->GameIsPaused()) || player->IsDead()) {
				return;
			}
			if (Clock::now() - g_lastThrow < kThrowGap) {
				return;
			}
			if (BallsCarried(player, ball) <= 0) {
				Notify::Show("You don't have the sphere.");
				return;
			}
			g_lastThrow = Clock::now();

			const float charge = std::clamp((a_held - kMinHold) / (kFullCharge - kMinHold), 0.0f, 1.0f);
			const float speed = kMinSpeed + (kMaxSpeed - kMinSpeed) * charge;
			const auto  dir = AimDirection(player);
			const auto  from = ReleasePoint(player, dir);

			const auto handle = player->RemoveItem(ball, 1, RE::ITEM_REMOVE_REASON::kDropping, nullptr, nullptr, &from);
			const auto dropped = handle.get();
			if (!dropped) {
				logs::warn("Ball: drop returned no reference");
				return;
			}
			g_lastThrown = dropped->GetFormID();
			logs::info("Ball: thrown (held {:.2f} s, charge {:.0f}%)", a_held, charge * 100.0f);
			Launch(dropped->GetFormID(), from, dir * speed, 40);
			Actions::Fetch(dropped->GetFormID());  // he's off after it while it's still in the air
		}

		// The underhand toss (2026-11-29, tools\Hjalti-Animations): the player plays IdleSalute, which the OAR submod
		// "Hjalti Ball Toss" swaps for the 2 s toss while this power is selected; the sphere leaves on the clip's
		// BallRelease annotation (0.9 s in). Where the idle can't play (first person, weapon out, moving, mounted) the
		// throw is instant, as before.
		constexpr auto kTossIdle = "IdleSalute"sv;
		constexpr auto kReleaseTag = "BallRelease"sv;
		constexpr auto kReleaseTimeout = 1500ms;  // no marker by then (OAR off, clip swapped out): throw anyway

		std::atomic<bool>          g_tossPending{ false };
		std::atomic<float>         g_tossHeld{ 0.0f };
		std::atomic<std::uint32_t> g_tossSerial{ 0 };

		class ReleaseSink final : public RE::BSTEventSink<RE::BSAnimationGraphEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (a_event && a_event->holder && a_event->holder->IsPlayerRef() && a_event->tag == kReleaseTag && g_tossPending.exchange(false)) {
					const float held = g_tossHeld.load();
					SKSE::GetTaskInterface()->AddTask([held] { Throw(held); });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		ReleaseSink g_releaseSink;

		bool CanToss(RE::PlayerCharacter* a_player)
		{
			const auto camera = RE::PlayerCamera::GetSingleton();
			const auto state = a_player->AsActorState();
			return camera && !camera->IsInFirstPerson() && state && !state->IsWeaponDrawn() && !state->IsSwimming() && !state->IsSprinting() &&
			       state->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal && !a_player->IsOnMount() && a_player->Is3DLoaded();
		}

		// Game thread: on release of the power key.
		void Toss(float a_held)
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ball = BallForm();
			if (!player || !ball || player->IsDead() || g_tossPending.load()) {
				return;
			}
			if (BallsCarried(player, ball) <= 0) {
				Notify::Show("You don't have the sphere.");
				return;
			}
			if (!CanToss(player)) {
				Throw(a_held);
				return;
			}
			player->AddAnimationGraphEventSink(&g_releaseSink);  // the player's graph is rebuilt with their 3D: added each time (no duplicates)
			g_tossHeld = a_held;
			g_tossPending = true;
			if (!player->NotifyAnimationGraph(kTossIdle)) {
				g_tossPending = false;
				logs::info("Ball: the toss idle didn't play; instant throw");
				Throw(a_held);
				return;
			}
			const auto serial = ++g_tossSerial;
			std::thread([serial] {
				std::this_thread::sleep_for(kReleaseTimeout);
				SKSE::GetTaskInterface()->AddTask([serial] {
					if (g_tossSerial.load() == serial && g_tossPending.exchange(false)) {
						logs::info("Ball: no BallRelease from the toss; thrown anyway");
						Throw(g_tossHeld.load());
					}
				});
			}).detach();
		}

		class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_events, RE::BSTEventSource<RE::InputEvent*>*) override
			{
				if (!a_events) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto& shout = RE::UserEvents::GetSingleton()->shout;
				for (auto event = *a_events; event; event = event->next) {
					const auto button = event->AsButtonEvent();
					if (!button || button->QUserEvent() != shout) {
						continue;
					}
					if (button->IsDown()) {
						g_winding = PowerSelected(RE::PlayerCharacter::GetSingleton());
						if (g_winding) {
							// The wind-up meter: the page fills it on its own over the full-charge time.
							SKSE::GetTaskInterface()->AddTask([] {
								const auto player = RE::PlayerCharacter::GetSingleton();
								const auto ball = BallForm();
								if (player && ball && BallsCarried(player, ball) > 0) {
									Magelight::ChargeStart(static_cast<int>(kMinHold * 1000.0f), static_cast<int>(kFullCharge * 1000.0f));
								}
							});
						}
					} else if (button->IsUp() && g_winding) {
						g_winding = false;
						const float held = button->HeldDuration();
						SKSE::GetTaskInterface()->AddTask([held] {
							Magelight::ChargeEnd();
							Toss(held);
						});
					}
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		// A sphere arriving in the player's pack (picked up, taken from a chest, given) teaches the power; one
		// leaving it clears LastThrown once it's back in hand.
		class ContainerSink final : public RE::BSTEventSink<RE::TESContainerChangedEvent>
		{
		public:
			RE::BSEventNotifyControl ProcessEvent(const RE::TESContainerChangedEvent* a_event, RE::BSTEventSource<RE::TESContainerChangedEvent>*) override
			{
				if (!a_event || !kBallId || a_event->newContainer != 0x14 || a_event->itemCount <= 0) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto ball = BallForm();
				if (!ball || a_event->baseObj != ball->GetFormID()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				if (const auto picked = a_event->reference.get(); picked && picked->GetFormID() == g_lastThrown.load()) {
					g_lastThrown = 0;  // the thrown sphere is back in hand
				}
				SKSE::GetTaskInterface()->AddTask([] { Teach(RE::PlayerCharacter::GetSingleton()); });
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		InputSink     g_inputSink;
		ContainerSink g_containerSink;

		// --- the glow: a sphere lying in the world gives off a soft blue light, so it can be found in tall grass and at
		// night (2026-11-25; a sparkle effect shader was tried first but doesn't render on so small an object) --------

		constexpr RE::FormID kGlowLightId = 0x000836;  // HjaltiSphereGlowLight (LIGH, blue, radius 220, slow pulse, no shadows)
		constexpr float      kGlowRange = 6000.0f;     // ~85 m round the player
		constexpr auto       kGlowEvery = 1s;
		constexpr float      kLightFollow = 15.0f;     // the sphere moved this far: the light is moved after it
		std::unordered_map<RE::FormID, RE::ObjectRefHandle> g_lights;  // sphere ref -> its light ref. Game thread.

		// The rising sparkle (2026-11-26: the light alone was hard to find in daylight or mid-fight): the vanilla frost
		// hand effect, blue ice wisps and glowing sparks, attached to the sphere as an art object, so it moves with it.
		constexpr RE::FormID kSparkleArtId = 0x020BF5;  // Skyrim.esm FrostHandFX01 (Magic\FrostBoltHandFX01.nif)
		std::unordered_map<RE::FormID, const RE::NiAVObject*> g_sparkled;  // sphere ref -> the 3D the art is on. Game thread.

		RE::BGSArtObject* SparkleArt()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<RE::BGSArtObject>(kSparkleArtId, "Skyrim.esm"sv) : nullptr;
		}

		// The hand effect is sized for a hand and rose only a little off the sphere (2026-11-26: too subtle in tall
		// grass): scaled up so it's bigger and climbs higher, and turned to cancel the sphere's own roll so it always
		// rises straight up. The art's 3D loads in the background and hangs off the sphere's root beside its own mesh;
		// any child node there (the sphere itself is a single shape) is the effect. Game thread, every pass.
		constexpr float kSparkleScale = 3.0f;

		void ShapeSparkle(RE::NiAVObject* a_root)
		{
			const auto root = a_root ? a_root->AsNode() : nullptr;
			if (!root) {
				return;
			}
			const auto upright = root->world.rotate.Transpose();  // undoes the sphere's rotation
			bool       changed = false;
			for (const auto& child : root->GetChildren()) {
				const auto node = child ? child->AsNode() : nullptr;
				if (!node) {
					continue;
				}
				if (node->local.scale != kSparkleScale) {
					node->local.scale = kSparkleScale;
					changed = true;
				}
				node->local.rotate = upright;
				changed = true;
			}
			if (changed) {
				RE::NiUpdateData update;
				root->Update(update);
			}
		}

		RE::TESObjectLIGH* GlowLightForm()
		{
			const auto data = RE::TESDataHandler::GetSingleton();
			return data ? data->LookupForm<RE::TESObjectLIGH>(kGlowLightId, kPlugin) : nullptr;
		}

		void RemoveLight(RE::TESObjectREFR* a_light)
		{
			if (a_light) {
				a_light->Disable();
				a_light->SetDelete(true);
			}
		}

		// Game thread: one light per sphere near the player, placed, kept with it, and taken away with it.
		void UpdateGlowLights()
		{
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto tes = RE::TES::GetSingleton();
			const auto ball = BallForm();
			const auto lightBase = GlowLightForm();
			if (!player || !tes || !ball || !lightBase || !player->GetParentCell() || !player->Is3DLoaded()) {
				return;
			}
			std::vector<RE::TESObjectREFR*> spheres;
			std::vector<RE::TESObjectREFR*> lights;
			tes->ForEachReferenceInRange(player, kGlowRange, [&](RE::TESObjectREFR* a_ref) {
				const auto base = a_ref ? a_ref->GetBaseObject() : nullptr;
				if (base && !a_ref->IsDisabled() && !a_ref->IsDeleted()) {
					if (base == ball) {
						spheres.push_back(a_ref);
					} else if (base == lightBase) {
						lights.push_back(a_ref);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});

			// The sparkle: on each sphere once per 3D (a rebuilt 3D, after a cell change, drops the old one).
			if (const auto art = SparkleArt()) {
				std::unordered_map<RE::FormID, const RE::NiAVObject*> sparkled;
				for (const auto sphere : spheres) {
					const auto root = sphere->Get3D();
					if (!root) {
						continue;
					}
					const auto it = g_sparkled.find(sphere->GetFormID());
					if (it == g_sparkled.end() || it->second != root) {
						sphere->ApplyArtObject(art, -1.0f);
						logs::info("Ball: sparkle on sphere {:08X}", sphere->GetFormID());
					}
					sparkled[sphere->GetFormID()] = root;
					ShapeSparkle(root);
				}
				g_sparkled = std::move(sparkled);
			}

			std::unordered_map<RE::FormID, RE::ObjectRefHandle> kept;
			for (const auto sphere : spheres) {
				RE::ObjectRefHandle handle;
				if (const auto it = g_lights.find(sphere->GetFormID()); it != g_lights.end() && it->second.get()) {
					handle = it->second;
				}
				auto light = handle.get();
				if (!light) {
					light = sphere->PlaceObjectAtMe(lightBase, false);
					if (!light) {
						continue;
					}
					handle = light->CreateRefHandle();
					logs::info("Ball: glow light {:08X} on sphere {:08X}", light->GetFormID(), sphere->GetFormID());
				} else if (light->GetPosition().GetDistance(sphere->GetPosition()) > kLightFollow) {
					light->MoveTo(sphere);
				}
				kept[sphere->GetFormID()] = handle;
			}
			// Lights whose sphere is gone (picked up, out of range), and any a loaded save brought back unowned.
			for (const auto& [sphereId, handle] : g_lights) {
				if (!kept.contains(sphereId)) {
					RemoveLight(handle.get().get());
				}
			}
			for (const auto light : lights) {
				const bool owned = std::ranges::any_of(kept, [light](const auto& a_pair) { return a_pair.second.get().get() == light; });
				if (!owned) {
					RemoveLight(light);
				}
			}
			g_lights = std::move(kept);
		}

		// A thrown sphere: its sparkle and light at once, rather than at the next pass (2026-11-29: most throws had
		// landed before a pass found them, so they flew dark). The pass keeps both from here on. Game thread.
		void GlowNow(RE::TESObjectREFR* a_sphere)
		{
			if (!a_sphere) {
				return;
			}
			const auto id = a_sphere->GetFormID();
			if (const auto art = SparkleArt(); art) {
				if (const auto root = a_sphere->Get3D()) {
					const auto it = g_sparkled.find(id);
					if (it == g_sparkled.end() || it->second != root) {
						a_sphere->ApplyArtObject(art, -1.0f);
						g_sparkled[id] = root;
						logs::info("Ball: sparkle on thrown sphere {:08X}", id);
					}
					ShapeSparkle(root);
				}
			}
			const auto lightBase = GlowLightForm();
			if (const auto it = g_lights.find(id); !lightBase || (it != g_lights.end() && it->second.get())) {
				return;
			}
			if (const auto light = a_sphere->PlaceObjectAtMe(lightBase, false)) {
				g_lights[id] = light->CreateRefHandle();
				logs::info("Ball: glow light {:08X} on thrown sphere {:08X}", light->GetFormID(), id);
			}
		}

		void LightFollow(RE::TESObjectREFR* a_sphere)
		{
			if (!a_sphere) {
				return;
			}
			if (const auto root = a_sphere->Get3D()) {
				ShapeSparkle(root);  // the art's 3D loads a moment after it's applied: sized and set upright once it's there
			}
			const auto it = g_lights.find(a_sphere->GetFormID());
			const auto light = it != g_lights.end() ? it->second.get() : RE::NiPointer<RE::TESObjectREFR>{};
			if (light && light->GetPosition().GetDistance(a_sphere->GetPosition()) > kLightFollow) {
				light->MoveTo(a_sphere);
			}
		}

		void StartGlowLights()
		{
			if (!GlowLightForm()) {
				logs::warn("Ball: glow light {:06X} not found in {}; spheres won't glow", kGlowLightId, kPlugin);
				return;
			}
			std::thread([] {
				for (;;) {
					std::this_thread::sleep_for(kGlowEvery);
					SKSE::GetTaskInterface()->AddTask([] { UpdateGlowLights(); });
				}
			}).detach();
		}
	}

	void Register()
	{
		if (!BallForm() || !PowerForm()) {
			logs::warn("Ball: sphere or power record not found in {}; throwing is off", kPlugin);
			return;
		}
		if (const auto input = RE::BSInputDeviceManager::GetSingleton()) {
			input->AddEventSink<RE::InputEvent*>(&g_inputSink);
		}
		if (const auto events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESContainerChangedEvent>(&g_containerSink);
		}
		StartGlowLights();
		InstallHooks();
		logs::info("Ball: throw power ready");
	}

	void OnGameLoaded()
	{
		g_winding = false;
		g_lastThrown = 0;
		g_tossPending = false;
		SKSE::GetTaskInterface()->AddTask([] {
			g_lights.clear();    // a loaded game's lights are re-found and replaced by the next pass
			g_sparkled.clear();  // and its art effects aren't running yet
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto ball = BallForm();
			if (player && ball && BallsCarried(player, ball) > 0) {
				Teach(player);
			}
		});
	}

	RE::TESBoundObject* Form()
	{
		return BallForm();
	}

	namespace
	{
		constexpr auto kSphereModel = "CanineDrives\\Sphere\\HjaltiSphere.nif";  // as the MISC names it (under meshes\)
		constexpr auto kJawBone = "Canine_JawBone"sv;
		constexpr auto kCarryNode = "HjaltiCarriedSphere"sv;
		// In jaw-bone space (dog skeleton): +Z runs forward along the tongue, -Y up toward the upper lip. The mouth sits
		// between the tongue tip (0, -1.8, 11) and the upper lips (+-4, -4.2, 11): the sphere (radius 3) is held at the
		// front of it, lips round it. A first guess (2026-11-25), to be tuned in game.
		const RE::NiPoint3 kInMouth{ 0.0f, -3.0f, 12.0f };

		// Ends the sparkle art playing on the dog (the mouth one); the engine retires an effect marked finished.
		void StopMouthSparkle(RE::Actor* a_dog)
		{
			const auto art = SparkleArt();
			const auto lists = RE::ProcessLists::GetSingleton();
			if (!art || !lists || !a_dog) {
				return;
			}
			lists->ForEachModelEffect([&](RE::ModelReferenceEffect* a_effect) {
				if (a_effect && a_effect->artObject == art && a_effect->target.get().get() == a_dog) {
					a_effect->finished = true;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		RE::NiNode* JawOf(RE::Actor* a_dog)
		{
			const auto root = a_dog ? a_dog->Get3D(false) : nullptr;
			const auto jaw = root ? root->GetObjectByName(kJawBone) : nullptr;
			return jaw ? jaw->AsNode() : nullptr;
		}

		// His mouth stays a little open round the sphere (2026-11-26: animations closed it on the ball). The animation
		// graph poses his jaw every frame, so the opening is re-applied every frame right after it, from a hook on
		// Character::UpdateAnimation: a rotation of the jaw bone down about its own side-to-side (X) axis. The sphere is
		// on the jaw, so it rides down with the lower jaw while the upper jaw lifts clear. Eased open and shut.
		constexpr float kJawOpenRad = 0.30f;   // ~17 degrees
		constexpr float kJawEaseRadPerSec = 1.4f;

		std::atomic<RE::FormID> g_jawDog{ 0 };       // the dog whose jaw is driven (set by ShowInMouth)
		std::atomic_bool        g_jawWanted{ false };  // open (carrying) or easing shut
		float                   g_jawAngle = 0.0f;     // current opening, touched only inside the hook

		void OpenJaw(RE::Character* a_dog, float a_delta)
		{
			const float target = g_jawWanted.load() ? kJawOpenRad : 0.0f;
			const float step = kJawEaseRadPerSec * (std::max)(a_delta, 0.0f);
			g_jawAngle += std::clamp(target - g_jawAngle, -step, step);
			if (g_jawAngle <= 0.001f) {
				g_jawAngle = 0.0f;
				return;
			}
			const auto jaw = JawOf(a_dog);
			if (!jaw) {
				return;
			}
			// Jaw space: +Z forward along the tongue, -Y up. Opening drops the tip (+Z) toward +Y: a negative turn about X.
			RE::NiMatrix3 open;
			open.SetEulerAnglesXYZ(-g_jawAngle, 0.0f, 0.0f);
			jaw->local.rotate = jaw->local.rotate * open;
			RE::NiUpdateData update;
			jaw->Update(update);
		}

		struct CharacterHook
		{
			static void UpdateAnimation(RE::Character* a_this, float a_delta)
			{
				Ears::BeforeAnimation(a_this);
				_original(a_this, a_delta);
				Ears::AfterAnimation(a_this, a_delta);
				if (a_this && a_this->GetFormID() == g_jawDog.load()) {
					OpenJaw(a_this, a_delta);
				}
			}
			static inline REL::Relocation<decltype(UpdateAnimation)> _original;
		};

		bool g_hooked = false;
	}

	void InstallHooks()
	{
		if (g_hooked) {
			return;
		}
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_Character[0] };
		CharacterHook::_original = vtbl.write_vfunc(0x7D, CharacterHook::UpdateAnimation);
		g_hooked = true;
		logs::info("Ball: jaw hook installed (Character::UpdateAnimation)");
	}

	void ShowInMouth(RE::Actor* a_dog, bool a_show)
	{
		const auto jaw = JawOf(a_dog);
		if (!jaw) {
			return;
		}
		if (a_show) {
			g_jawDog = a_dog->GetFormID();
		}
		g_jawWanted = a_show;
		const auto existing = jaw->GetObjectByName(kCarryNode);
		if (!a_show) {
			if (existing) {
				StopMouthSparkle(a_dog);
				jaw->DetachChild(existing);
				logs::info("Ball: out of his mouth");
			}
			return;
		}
		if (existing) {
			ShapeSparkle(existing);  // kept at the ground sparkle's size
			return;
		}
		RE::NiPointer<RE::NiNode> model;
		const RE::BSModelDB::DBTraits::ArgsType args{};
		if (RE::BSModelDB::Demand(kSphereModel, model, args) != RE::BSResource::ErrorCode::kNone || !model) {
			logs::warn("Ball: couldn't load {} to show it in his mouth", kSphereModel);
			return;
		}
		// Only the geometry: the mesh's collision must never ride on an actor's skeleton.
		RE::BSGeometry* shape = nullptr;
		RE::BSVisit::TraverseScenegraphGeometries(model.get(), [&shape](RE::BSGeometry* a_geometry) {
			shape = a_geometry;
			return RE::BSVisit::BSVisitControl::kStop;
		});
		const auto clone = shape ? static_cast<RE::NiAVObject*>(shape->Clone()) : nullptr;
		if (!clone) {
			logs::warn("Ball: couldn't copy the sphere's geometry for his mouth");
			return;
		}
		const auto holder = RE::NiNode::Create(1);
		holder->name = kCarryNode;
		holder->local.translate = kInMouth;
		holder->AttachChild(clone);
		jaw->AttachChild(holder);
		RE::NiUpdateData update;
		holder->Update(update);
		// The same sparkle as a sphere on the ground (2026-11-26: without it the carried sphere looked different),
		// on him, attached at the sphere in his mouth. Any left from a rebuilt 3D is stopped first.
		StopMouthSparkle(a_dog);
		if (const auto art = SparkleArt()) {
			a_dog->ApplyArtObject(art, -1.0f, nullptr, false, false, holder);
		}
		logs::info("Ball: in his mouth");
	}

	bool Landed(RE::FormID a_ref)
	{
		return a_ref != 0 && g_landed.load() == a_ref;
	}

	RE::FormID LastThrown()
	{
		return g_lastThrown.load();
	}
}
