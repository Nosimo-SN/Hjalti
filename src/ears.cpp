// SPDX-License-Identifier: GPL-3.0-or-later
#include "ears.h"
#include "ears_math.h"

namespace Canine::Ears
{
	namespace
	{
		std::atomic<RE::FormID> g_target{0};
		std::atomic<std::uint32_t> g_generation{0};
		struct Ear
		{
			RE::NiAVObject* node = nullptr;  // identity only; never dereferenced across calls
			RE::NiMatrix3 base, applied;
			bool written = false;
		};
		struct State
		{
			RE::NiAVObject* root = nullptr;
			std::uint32_t generation = 0;
			Ear ears[2];
			Math::Listening listening;
			std::chrono::steady_clock::time_point lastFrame{};
			bool logged = false;
		} g_state;
		RE::NiAVObject* Find(RE::NiAVObject* root, const char* name)
		{
			return root ? root->GetObjectByName(RE::BSFixedString(name)) : nullptr;
		}
		bool HasAnchor(RE::NiAVObject* root, std::string_view name, int depth=0)
		{
			if (!root || depth>32) return false;
			if (std::string_view(root->name.c_str()).ends_with(name)) return true;
			if (auto node = root->AsNode()) for (auto& child : node->GetChildren())
				if (child && HasAnchor(child.get(),name,depth+1)) return true;
			return false;
		}
		Math::Q Read(const RE::NiMatrix3& m)
		{
			const RE::NiQuaternion q(m);
			return Math::Unit({q.x,q.y,q.z,q.w});
		}
		RE::NiMatrix3 Matrix(Math::Q q)
		{
			return RE::NiQuaternion(q.w,q.x,q.y,q.z).ToRotation();
		}
		bool Same(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			for (int i=0;i<3;++i) for (int j=0;j<3;++j)
				if (std::abs(a.entry[i][j]-b.entry[i][j]) > 0.00001f) return false;
			return true;
		}
		constexpr const char* kWolf[2] = {"Canine_LEar_Wolf","Canine_REar_Wolf"};
		constexpr const char* kDog[2] = {"Canine_LEar01","Canine_REar01"};
		RE::NiAVObject* Root(RE::Character* actor)
		{
			if (!actor || actor->GetFormID() != g_target.load()) return nullptr;
			return actor->Get3D(false);
		}
	}
	void SetTarget(RE::FormID ref)
	{
		if (g_target.exchange(ref) != ref) ++g_generation;
	}
	void BeforeAnimation(RE::Character* actor)
	{
		auto root = Root(actor);
		if (!root) return;
		// Re-resolve current nodes before touching them: skin-stage swaps and 3D
		// rebuilds invalidate old pointers. Remove only a transform we still own.
		for (int side=0;side<2;++side) {
			auto node = Find(root,kWolf[side]);
			auto& e = g_state.ears[side];
			if (node && root == g_state.root && g_state.generation == g_generation.load() && node == e.node && e.written && Same(node->local.rotate,e.applied)) {
				node->local.rotate = e.base;
				RE::NiUpdateData update;
				node->Update(update);
			}
			e.written = false;
		}
	}
	void AfterAnimation(RE::Character* actor, float dt)
	{
		auto root = Root(actor);
		if (!root) return;
		const auto generation = g_generation.load();
		if (g_state.root != root || g_state.generation != generation) {
			g_state = {};
			g_state.root = root; g_state.generation = generation;
		}
		// Only the current custom husky rig: leave ordinary dogs and older meshes
		// alone, even if they become the configured Canine Drives target.
		if (!HasAnchor(root,"Hjalti Ear L Anchor") || !HasAnchor(root,"Hjalti Ear R Anchor")) return;
		auto head = Find(root,"Canine_Head");
		auto ribs = Find(root,"Canine_Ribcage");
		if (!head || !ribs || actor->IsDead()) { g_state.listening = {}; return; }
		bool disabled = false, driven = false;
		actor->GetGraphVariableBool("bDisableHeadTrack",disabled);
		actor->GetGraphVariableBool("bAnimationDriven",driven);
		const auto state = actor->AsActorState();
		const bool listening = state && state->actorState2.headTracking && !disabled && !driven && !actor->IsInCombat();
		// Head-forward in ribcage space removes whole-body/world turns. Local
		// +Z points along the nose/spine; +X is his right. Refresh via local chain
		// instead of reading world transforms that the animation may not update yet.
		RE::NiMatrix3 relative;
		auto part = head;
		int depth = 0;
		for (; part && part != ribs && depth<8; part=part->parent,++depth)
			relative = part->local.rotate * relative;
		if (part != ribs) return;
		const auto forward = relative * RE::NiPoint3{0,0,1};
		const auto now = std::chrono::steady_clock::now();
		if (g_state.lastFrame != std::chrono::steady_clock::time_point{} && now-g_state.lastFrame > 500ms)
			g_state.listening = {};
		g_state.lastFrame = now;
		g_state.listening.Step(std::atan2(forward.x,forward.z),listening,dt);
		int connected = 0;
		for (int side=0;side<2;++side) {
			auto wolf = Find(root,kWolf[side]);
			auto dog = Find(root,kDog[side]);
			if (!wolf || !dog || wolf->parent != head || dog->parent != head) continue;
			++connected;
			auto& e = g_state.ears[side];
			e.node = wolf; e.base = wolf->local.rotate;
			// First reconnect authored dog-ear motion to the visible wolf-ear root.
			const auto relay = Math::Relay(Read(dog->local.rotate),Read(e.base),side);
			// Deliberate ear posing wins over the small listening response.
			const float pose = (std::max)(Math::Angle(relay),Math::Angle(Math::Mul(Read(e.base),Math::Conj(Math::kWolfNeutral[side]))));
			const float weight = std::clamp(1-pose/(12*Math::kRad),0.0f,1.0f);
			RE::NiMatrix3 swivel, perk;
			swivel.MakeRotation(g_state.listening.Swivel(side)*weight,RE::NiPoint3{0,-1,0});
			perk.MakeXRotation(-std::abs(g_state.listening.yaw)*0.04f*weight);
			e.applied = swivel * perk * Matrix(relay) * e.base;
			wolf->local.rotate = e.applied;
			e.written = true;
			RE::NiUpdateData update;
			wolf->Update(update);  // kinematic anchors follow; FSMP owns Flex/Tip
		}
		if (!g_state.logged) {
			if (connected == 2)
				logs::info("Ears: husky rig connected for {:08X}; dog-to-wolf pose relay and head-turn listening active",actor->GetFormID());
			else
				logs::warn("Ears: only {} of 2 ear pairs found for {:08X}; check runtime skeleton and bone parents",connected,actor->GetFormID());
			g_state.logged = true;
		}
	}
}
