// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>

namespace Canine::Ears::Math
{
	constexpr float kRad = 0.017453292519943295f;
	struct Q { float x = 0, y = 0, z = 0, w = 1; };
	inline Q Unit(Q q)
	{
		const float n = std::sqrt(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
		return n > 0.00001f ? Q{q.x/n, q.y/n, q.z/n, q.w/n} : Q{};
	}
	inline Q Conj(Q q) { return {-q.x, -q.y, -q.z, q.w}; }
	inline Q Mul(Q a, Q b)
	{
		return Unit({a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
			a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
			a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
			a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z});
	}
	inline float Angle(Q q) { return 2*std::acos(std::clamp(std::abs(Unit(q).w), 0.0f, 1.0f)); }
	inline Q Scaled(Q q, float gain, float limit)
	{
		q = Unit(q);
		if (q.w < 0) q = {-q.x,-q.y,-q.z,-q.w};
		const float s = std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z);
		if (s < 0.00001f) return {};
		const float half = (std::min)(std::atan2(s,q.w)*gain, limit*0.5f);
		const float f = std::sin(half)/s;
		return {q.x*f,q.y*f,q.z*f,std::cos(half)};
	}
	// Measured from mt_idle frame 0, NOT the skeleton bind pose. The floppy dog
	// ears are already strongly posed in a neutral idle; transferring bind deltas
	// would pin the husky's ears permanently to the sides of his head.
	inline constexpr Q kDogNeutral[2] = {
		{0.201389188f,0.487064760f,0.483610400f,-0.698807052f},
		{0.189989800f,-0.493628044f,-0.435940232f,-0.728142393f}};
	inline constexpr Q kWolfNeutral[2] = {
		{0.655073372f,-0.315037632f,-0.298111268f,0.618675876f},
		{0.656362502f,0.313655888f,0.296729524f,0.618675876f}};
	inline Q Relay(Q dog, Q wolf, int side)
	{
		// Native wolf-ear poses (warning/attack) have priority. Both bases are
		// siblings under Head, so the delta is applied in their shared parent space.
		if (Angle(Mul(wolf, Conj(kWolfNeutral[side]))) > 4*kRad) return {};
		return Scaled(Mul(dog,Conj(kDogNeutral[side])),0.7f,22*kRad);
	}
	struct Listening
	{
		float yaw = 0, velocity = 0, last = 0;
		bool ready = false;
		void Step(float headYaw, bool enabled, float dt)
		{
			if (!std::isfinite(dt) || dt <= 0 || dt > 0.25f || !std::isfinite(headYaw)) {
				*this = {}; return;
			}
			// Unwrap crossing +/-pi; never interpret a cull/teleport as a fast turn.
			const float change = std::remainder(headYaw-last,6.28318530718f);
			const float speed = ready ? std::clamp(change/dt,-3.0f,3.0f) : 0;
			ready = true; last = headYaw;
			const float target = enabled ? std::clamp(headYaw,-0.9f,0.9f) : 0;
			const float ease = 1-std::exp(-dt/0.14f);
			yaw += (target-yaw)*ease;
			velocity += ((enabled ? speed : 0)-velocity)*ease;
		}
		float Swivel(int side) const
		{
			// Toward the object of attention: leading ear moves more; a short lag
			// term accompanies quick changes. No independent idle twitch loop.
			const float lead = (side == 0 ? yaw < 0 : yaw > 0) ? 1.0f : 0.55f;
			return std::clamp((yaw*0.13f-velocity*0.018f)*lead,-7*kRad,7*kRad);
		}
	};
}
