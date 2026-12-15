// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "settingspage.h"

#include "bridge.h"
#include "runoff.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "MagelightUI_Mod.h"

namespace Canine::SettingsPage
{
	namespace
	{
		namespace ML = MAGELIGHT_API;
		using json = nlohmann::json;

		// Its own Magelight mod: the toasts' "CanineDrives" mod is driven through Papyrus, which may not touch a mod
		// a plugin registered.
		constexpr auto kModId = "Hjalti";
		constexpr auto kDebugSet = "debug.set"sv;  // a one-shot command, never kept

		struct Entry
		{
			std::string value;
			std::string dashboard;  // the dashboard's value when the book set this one ("" = not known)
		};

		ML::MagelightMod             g_mod;
		ML::ViewId                   g_view = 0;
		std::mutex                   g_lock;
		std::map<std::string, Entry> g_over;
		bool                         g_loaded = false;
		std::atomic_bool             g_changed{ false };
		std::atomic<RE::FormID>      g_dog{ 0 };

		std::filesystem::path FilePath()
		{
			auto dir = logs::log_directory();
			return dir ? *dir / "CanineDrives" / "settings.json" : std::filesystem::path{};
		}

		// g_lock held.
		void Load()
		{
			if (std::exchange(g_loaded, true)) {
				return;
			}
			const auto path = FilePath();
			std::ifstream in(path);
			if (!in) {
				return;
			}
			const auto doc = json::parse(in, nullptr, false);
			if (!doc.is_object()) {
				logs::warn("Settings book: {} could not be read; starting without its values", path.string());
				return;
			}
			for (const auto& [key, item] : doc.items()) {
				if (item.is_object() && item.contains("value") && item["value"].is_string()) {
					g_over[key] = { item["value"].get<std::string>(), item.value("dashboard", std::string()) };
				}
			}
			logs::info("Settings book: {} of its own values loaded", g_over.size());
		}

		// g_lock held.
		void Save()
		{
			const auto path = FilePath();
			if (path.empty()) {
				return;
			}
			json doc = json::object();
			for (const auto& [key, entry] : g_over) {
				if (key != kDebugSet) {
					doc[key] = { { "value", entry.value }, { "dashboard", entry.dashboard } };
				}
			}
			std::error_code ec;
			std::filesystem::create_directories(path.parent_path(), ec);
			std::ofstream out(path, std::ios::trunc);
			if (!out) {
				logs::warn("Settings book: {} could not be written", path.string());
				return;
			}
			out << doc.dump(1, '\t');
		}

		// g_lock held. Drops the entry (and says so) when the dashboard's value has changed since the book set it.
		// An empty dashboard value means "not known" (SkyrimNet absent or not ready) and never drops anything, except
		// for the debug command, where empty is a real value.
		bool Stands(const std::string& a_path, Entry& a_entry, bool& a_dirty)
		{
			const auto now = Bridge::ConfigValue(a_path, "");
			if (a_path == kDebugSet) {
				return now == a_entry.dashboard;
			}
			if (now.empty() || now == a_entry.dashboard) {
				return true;
			}
			if (a_entry.dashboard.empty()) {
				a_entry.dashboard = now;  // first sight of the dashboard's value
				a_dirty = true;
				return true;
			}
			logs::info("Settings book: {} was changed in the SkyrimNet dashboard ({}); the dashboard's value is used", a_path, now);
			return false;
		}

		std::string PagePath(const wchar_t* a_file)
		{
			wchar_t buf[MAX_PATH]{};
			GetModuleFileNameW(nullptr, buf, MAX_PATH);
			const auto p = std::filesystem::path(buf).parent_path() / L"Data" / L"Magelight" / L"Hjalti" / a_file;
			const auto u = p.u8string();
			return std::string(reinterpret_cast<const char*>(u.data()), u.size());
		}

		// Where someone is, for the Debug tab. Game thread.
		json Where(RE::Actor* a_actor)
		{
			json out = json::object();
			const auto name = [](const RE::TESForm* a_form) {
				const char* text = a_form ? a_form->GetName() : nullptr;
				return std::string(text ? text : "");
			};
			const auto pos = a_actor->GetPosition();
			const auto cell = a_actor->GetParentCell();
			out["name"] = a_actor->GetDisplayFullName();
			out["location"] = name(a_actor->GetCurrentLocation());
			out["cell"] = name(cell);
			out["loaded"] = cell != nullptr && a_actor->Is3DLoaded();
			out["interior"] = cell != nullptr && cell->IsInteriorCell();
			out["world"] = name(a_actor->GetWorldspace());
			out["x"] = std::lround(pos.x);
			out["y"] = std::lround(pos.y);
			out["z"] = std::lround(pos.z);
			return out;
		}

		void SendWhere(void*)
		{
			json out = json::object();
			const auto player = RE::PlayerCharacter::GetSingleton();
			const auto id = g_dog.load();
			const auto dog = id ? RE::TESForm::LookupByID<RE::Actor>(id) : nullptr;
			if (player) {
				out["player"] = Where(player);
			}
			if (dog) {
				out["dog"] = Where(dog);
				out["dog"]["ref"] = std::format("{:08X}", id);
				out["dog"]["runoff"] = RunOff::Fact();
				if (player && dog->GetParentCell() && player->GetParentCell() &&
					(dog->GetParentCell() == player->GetParentCell() || (dog->GetWorldspace() && dog->GetWorldspace() == player->GetWorldspace()))) {
					out["dog"]["distance"] = std::lround(dog->GetPosition().GetDistance(player->GetPosition()));
				}
			}
			if (g_view) {
				const auto js = "window.hjWhere&&window.hjWhere(" + out.dump(-1, ' ', true, json::error_handler_t::replace) + ")";
				g_mod.v4()->InvokeJS(g_view, js.c_str());
			}
		}

		// Page listeners run on Magelight's page thread: no RE:: here.
		void OnOpen(ML::ViewId a_view, const char*, void*)
		{
			json state;
			state["version"] = SKSE::PluginDeclaration::GetSingleton()->GetVersion().string(".");
			state["sn"] = json::parse(Bridge::ConfigJson(), nullptr, false);
			if (!state["sn"].is_object()) {
				state["sn"] = json::object();
			}
			state["over"] = json::object();
			{
				std::scoped_lock lock(g_lock);
				Load();
				bool dirty = false;
				for (auto it = g_over.begin(); it != g_over.end();) {
					if (Stands(it->first, it->second, dirty)) {
						state["over"][it->first] = it->second.value;
						++it;
					} else {
						it = g_over.erase(it);
						dirty = true;
					}
				}
				if (dirty) {
					Save();
				}
			}
			const auto js = "window.hjState&&window.hjState(" + state.dump(-1, ' ', true, json::error_handler_t::replace) + ")";
			g_mod.v4()->InvokeJS(a_view, js.c_str());
			if (g_mod.v4()->hostVersionNumber >= 3001) {
				g_mod.v4()->PostGameTask(&SendWhere, nullptr);  // game state is read on the game thread
			}
		}

		// A JSON object of path: value; null takes the book's value away again.
		void OnSet(ML::ViewId, const char* a_arg, void*)
		{
			const auto doc = json::parse(a_arg ? a_arg : "", nullptr, false);
			if (!doc.is_object()) {
				return;
			}
			std::scoped_lock lock(g_lock);
			Load();
			for (const auto& [key, value] : doc.items()) {
				if (value.is_null()) {
					g_over.erase(key);
				} else if (value.is_string()) {
					g_over[key] = { value.get<std::string>(), Bridge::ConfigValue(key, "") };
					logs::info("Settings book: {} = {}", key, value.get<std::string>());
				}
			}
			Save();
			g_changed = true;
		}

		void OnClose(ML::ViewId a_view, const char*, void*)
		{
			g_mod.v4()->ReleaseUIMode(g_mod.id());
			g_mod.v4()->ShowView(a_view, false);
		}
	}

	void Start()
	{
		if (g_view) {
			return;
		}
		if (!g_mod.acquire(kModId, "Hjalti", 1, 5, 0)) {
			logs::info("Settings book: Magelight UI 1.5.0+ not present; the SkyrimNet dashboard is the settings page");
			return;
		}
		const auto v4 = g_mod.v4();
		const auto page = PagePath(L"views\\settings\\index.html");
		g_view = g_mod.createView("settings", page.c_str(), ML::Layer::Panel, { .fullscreen = true });
		if (!g_view) {
			logs::warn("Settings book: view refused: {}", v4->GetLastErrorMessage(g_mod.id()));
			return;
		}
		v4->SetViewLoadOnShow(g_view, true);  // rarely opened: no load cost until then
		v4->RegisterJSListenerEx(g_view, "open", &OnOpen, nullptr);
		v4->RegisterJSListenerEx(g_view, "set", &OnSet, nullptr);
		v4->RegisterJSListenerEx(g_view, "close", &OnClose, nullptr);
		if (v4->hostVersionNumber < 11100) {
			logs::warn("Settings book: Magelight {} has no mod list (1.11+), so nothing opens the book", v4->hostVersion);
			return;
		}
		const auto icon = PagePath(L"launcher-icon.png");
		ML::LauncherEntryDesc entry{};
		entry.size = sizeof(entry);
		entry.flags = ML::kLauncherFlagPause;  // a menu: the world waits while the book is open
		entry.title = "Hjalti";
		entry.iconPath = icon.c_str();
		const auto result = v4->SetViewLauncherEntry(g_view, &entry);
		if (result == ML::Result::Ok) {
			logs::info("Settings book: view {}, card in Magelight's mod list (list available: {})", g_view, v4->QueryCapability("launcher"));
		} else {
			logs::warn("Settings book: card refused ({}): {}", static_cast<int>(result), v4->GetLastErrorMessage(g_mod.id()));
		}
	}

	std::optional<std::string> Override(const std::string& a_path)
	{
		std::scoped_lock lock(g_lock);
		Load();
		const auto it = g_over.find(a_path);
		if (it == g_over.end()) {
			return std::nullopt;
		}
		bool dirty = false;
		if (!Stands(a_path, it->second, dirty)) {
			g_over.erase(it);
			Save();
			return std::nullopt;
		}
		if (dirty) {
			Save();
		}
		return it->second.value;
	}

	void SetDog(RE::FormID a_ref)
	{
		g_dog = a_ref;
	}

	bool TakeChanged()
	{
		return g_changed.exchange(false);
	}
}
