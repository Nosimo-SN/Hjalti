// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "stink.h"

namespace Canine::Stink
{
	namespace
	{
		constexpr std::uint32_t kRecordVersion = 1;
		constexpr float  kRoll = 100.0f;          // a roll: reeking
		constexpr double kFadePerHour = 100.0 / 36.0;   // game hours: reeking ~12 h, still strong to ~24 h, a whiff to ~36 h
		constexpr float  kSwimWashPerSecond = 9.0f;     // real seconds in the water: about 11 s washes out a fresh roll
		constexpr float  kStrong = 66.0f, kNoticeable = 33.0f;

		std::mutex  g_lock;
		float       g_level = 0.0f;     // under g_lock (read by prompt threads)
		std::string g_what;             // under g_lock
		double      g_lastHours = -1.0; // game thread
		std::chrono::steady_clock::time_point g_lastSwimCheck{};
		int         g_loggedBand = -1;  // game thread: the last band logged (0 clean .. 3 reeking)

		int Band(float a_level)
		{
			return a_level <= 0.0f ? 0 : a_level < kNoticeable ? 1 : a_level < kStrong ? 2 : 3;
		}

		void LogBand(float a_level, const char* a_why)
		{
			if (const int band = Band(a_level); band != g_loggedBand) {
				constexpr std::array<const char*, 4> kBands{ "clean", "a faint whiff", "still smelly", "reeking" };
				logs::info("Stink: {} ({:.0f}, {})", kBands[static_cast<std::size_t>(band)], a_level, a_why);
				g_loggedBand = band;
			}
		}
	}

	void Rolled(std::string a_what)
	{
		std::scoped_lock lock(g_lock);
		g_level = kRoll;
		if (!a_what.empty()) {
			g_what = std::move(a_what);
		} else if (g_what.empty()) {
			g_what = "something strong-smelling";
		}
		logs::info("Stink: rolled in {} ({:.0f})", g_what, g_level);
		g_loggedBand = Band(g_level);
	}

	void Update(RE::Actor* a_dog)
	{
		const auto calendar = RE::Calendar::GetSingleton();
		if (!calendar) {
			return;
		}
		const double now = calendar->GetHoursPassed();
		const double hours = g_lastHours < 0.0 ? 0.0 : std::clamp(now - g_lastHours, 0.0, 24.0 * 30.0);
		g_lastHours = now;
		const auto real = std::chrono::steady_clock::now();
		const float seconds = g_lastSwimCheck.time_since_epoch().count() == 0 ? 0.0f :
		                      std::chrono::duration<float>(real - g_lastSwimCheck).count();
		g_lastSwimCheck = real;
		const bool swimming = a_dog && a_dog->Is3DLoaded() && a_dog->AsActorState()->IsSwimming();
		std::scoped_lock lock(g_lock);
		if (g_level <= 0.0f) {
			return;
		}
		g_level = (std::max)(0.0f, g_level - static_cast<float>(hours * kFadePerHour));
		if (swimming) {
			g_level = (std::max)(0.0f, g_level - kSwimWashPerSecond * (std::min)(seconds, 5.0f));
		}
		LogBand(g_level, swimming ? "washing off in the water" : "fading");
		if (g_level <= 0.0f) {
			g_what.clear();
		}
	}

	void Wash(float a_amount, const char* a_why)
	{
		std::scoped_lock lock(g_lock);
		if (g_level <= 0.0f) {
			return;
		}
		g_level = (std::max)(0.0f, g_level - a_amount);
		LogBand(g_level, a_why);
		if (g_level <= 0.0f) {
			g_what.clear();
		}
	}

	float Level()
	{
		std::scoped_lock lock(g_lock);
		return g_level;
	}

	std::string Fact(std::string_view a_name)
	{
		std::scoped_lock lock(g_lock);
		switch (Band(g_level)) {
		// Both noses, as facts (2026-11-18): foul to people, a rich scent to a dog; how he feels about it is his own.
		case 3:
			return std::format("{}'s coat is full of the smell of {} he rolled in. To people it's foul; to a dog's nose it's a rich, "
							   "strong scent that covers his own. A swim would wash most of it out.", a_name, g_what);
		case 2:
			return std::format("{} still carries the smell of {} he rolled in, strong enough that people notice it; water would wash "
							   "it out sooner than time will.", a_name, g_what);
		case 1:
			return std::format("A faint trace of {} he rolled in still clings to {}'s coat; people barely notice it now.", g_what, a_name);
		default:
			return "";
		}
	}

	void Save(SKSE::SerializationInterface* a_intfc)
	{
		if (!a_intfc->OpenRecord(kRecord, kRecordVersion)) {
			logs::error("Could not open the stink co-save record");
			return;
		}
		std::scoped_lock lock(g_lock);
		a_intfc->WriteRecordData(g_level);
		const auto size = static_cast<std::uint32_t>((std::min)(g_what.size(), std::size_t{ 200 }));
		a_intfc->WriteRecordData(size);
		if (size) {
			a_intfc->WriteRecordData(g_what.data(), size);
		}
	}

	void LoadRecord(SKSE::SerializationInterface* a_intfc, std::uint32_t a_version)
	{
		if (a_version != kRecordVersion) {
			logs::warn("Stink co-save record version {} not understood; his coat starts clean", a_version);
			return;
		}
		float level = 0.0f;
		std::uint32_t size = 0;
		if (a_intfc->ReadRecordData(level) != sizeof(level) || a_intfc->ReadRecordData(size) != sizeof(size) || size > 200) {
			return;
		}
		std::string what(size, '\0');
		if (size && a_intfc->ReadRecordData(what.data(), size) != size) {
			return;
		}
		std::scoped_lock lock(g_lock);
		g_level = std::isfinite(level) ? std::clamp(level, 0.0f, 100.0f) : 0.0f;
		g_what = g_level > 0.0f ? what : "";
		g_lastHours = -1.0;
		g_loggedBand = Band(g_level);
		if (g_level > 0.0f) {
			logs::info("Stink loaded: {} ({:.0f})", g_what, g_level);
		}
	}

	void Revert()
	{
		std::scoped_lock lock(g_lock);
		g_level = 0.0f;
		g_what.clear();
		g_lastHours = -1.0;
		g_loggedBand = -1;
	}
}
