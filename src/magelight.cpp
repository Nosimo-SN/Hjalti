// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Nosimo-SN. Part of Canine Drives.
#include "magelight.h"

#include <nlohmann/json.hpp>

namespace Canine::Magelight
{
	namespace
	{
		constexpr auto kModId = "CanineDrives"sv;
		constexpr auto kViewName = "toast"sv;
		constexpr auto kPage = "views/toast/index.html"sv;
		constexpr auto kShowFor = 6500ms;       // the page fades its card out at 5.5 s; the view hides after
		constexpr auto kFirstReadyWait = 1500ms;  // a view made just now: give its page a moment to load

		std::atomic_int32_t g_view{ 0 };
		std::atomic_bool    g_creating{ false };
		std::atomic_bool    g_missing{ false };   // Magelight isn't installed (a dispatch failed)
		std::mutex          g_pendingLock;
		std::optional<std::string> g_pending;     // a toast asked for before the view existed

		using Clock = std::chrono::steady_clock;

		using Callback = std::function<void(RE::BSScript::Variable)>;

		class Result final : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit Result(Callback a_then) :
				_then(std::move(a_then))
			{}
			void operator()(RE::BSScript::Variable a_result) override { _then(a_result); }
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			Callback _then;
		};

		template <class... Args>
		bool CallGlobal(std::string_view a_function, Callback a_then, Args... a_args)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return false;
			}
			std::unique_ptr<RE::BSScript::IFunctionArguments> args{ RE::MakeFunctionArguments(std::move(a_args)...) };
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> result;
			if (a_then) {
				result.reset(new Result(std::move(a_then)));
			}
			const bool sent = vm->DispatchStaticCall("Magelight", a_function, args.get(), result);
			if (!sent && !g_missing.exchange(true)) {
				logs::info("Magelight: Magelight.{} could not be called (not installed?); toasts fall back to notifications", a_function);
			}
			return sent;
		}

		void Notification(const std::string& a_text)
		{
			const auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			if (!vm) {
				return;
			}
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> none;
			std::unique_ptr<RE::BSScript::IFunctionArguments>          args{ RE::MakeFunctionArguments(std::string(a_text)) };
			vm->DispatchStaticCall("Debug", "Notification", args.get(), none);
		}

		// The one view carries the toast and the throw meter: it hides only once neither is up. Game thread.
		bool              g_charging = false;
		Clock::time_point g_toastUntil{};

		void HideLater(std::int32_t a_view, std::chrono::milliseconds a_after)
		{
			std::thread([a_view, a_after] {
				std::this_thread::sleep_for(a_after);
				SKSE::GetTaskInterface()->AddTask([a_view] {
					if (!g_charging && Clock::now() >= g_toastUntil) {
						CallGlobal("ShowView", {}, a_view, false);
					}
				});
			}).detach();
		}

		void ShowNow(std::int32_t a_view, const std::string& a_json)
		{
			g_toastUntil = Clock::now() + kShowFor;
			CallGlobal("ShowView", {}, a_view, true);
			CallGlobal("Call", {}, a_view, std::string("toast"), std::string(a_json));
			HideLater(a_view, kShowFor + 50ms);
		}

		void Adopt(std::int32_t a_view, bool a_fresh)
		{
			g_view = a_view;
			g_creating = false;
			if (a_view <= 0) {
				logs::warn("Magelight: no toast view (CreateView refused; see Magelight.log); toasts fall back to notifications");
				g_missing = true;
				std::optional<std::string> pending;
				{
					std::scoped_lock lock(g_pendingLock);
					pending.swap(g_pending);
				}
				if (pending) {
					const auto d = nlohmann::json::parse(*pending, nullptr, false);
					if (!d.is_discarded()) {
						const auto title = d.value("title", std::string());
						const auto body = d.value("body", std::string());
						Notification(title + (body.empty() ? "" : ": " + body));
					}
				}
				return;
			}
			logs::info("Magelight: toast view {} {}", a_view, a_fresh ? "created" : "found");
			std::optional<std::string> pending;
			{
				std::scoped_lock lock(g_pendingLock);
				pending.swap(g_pending);
			}
			if (pending) {
				std::thread([a_view, json = std::move(*pending), a_fresh] {
					std::this_thread::sleep_for(a_fresh ? kFirstReadyWait : 200ms);
					SKSE::GetTaskInterface()->AddTask([a_view, json] { ShowNow(a_view, json); });
				}).detach();
			}
		}

		void Create()
		{
			CallGlobal("RegisterMod", {}, std::string(kModId), std::string("Canine Drives"));
			// Fullscreen (w = h = 0), click-through, on the HUD layer, hidden until a toast: the page centres its own card.
			CallGlobal("CreateView", [](RE::BSScript::Variable a_view) {
				const auto view = a_view.IsInt() ? a_view.GetSInt() : 0;
				SKSE::GetTaskInterface()->AddTask([view] { Adopt(view, true); });
			}, std::string(kModId), std::string(kViewName), std::string(kPage), 0, 0, 0, 0, std::string("hud"), std::string("top-left"), true, false);
		}
	}

	void OnGameLoaded()
	{
		if (g_view.load() > 0 || g_creating.exchange(true)) {
			return;
		}
		const bool sent = CallGlobal("FindView", [](RE::BSScript::Variable a_view) {
			const auto view = a_view.IsInt() ? a_view.GetSInt() : 0;
			SKSE::GetTaskInterface()->AddTask([view] {
				if (view > 0) {
					Adopt(view, false);
				} else {
					Create();
				}
			});
		}, std::string(kModId), std::string(kViewName));
		if (!sent) {
			g_creating = false;
		}
	}

	void Toast(std::string a_kicker, std::string a_title, std::string a_body)
	{
		nlohmann::json payload{ { "kicker", a_kicker }, { "title", a_title }, { "body", a_body } };
		auto json = payload.dump();
		logs::info("Toast: {} - {}", a_kicker, a_title);
		if (g_missing.load()) {
			Notification(a_title + (a_body.empty() ? "" : ": " + a_body));
			return;
		}
		if (const auto view = g_view.load(); view > 0) {
			ShowNow(view, json);
			return;
		}
		{
			std::scoped_lock lock(g_pendingLock);
			g_pending = std::move(json);
		}
		OnGameLoaded();
		if (g_missing.load()) {
			std::scoped_lock lock(g_pendingLock);
			g_pending.reset();
			Notification(a_title + (a_body.empty() ? "" : ": " + a_body));
		}
	}
}

namespace Canine::Magelight
{
	void ChargeStart(int a_delayMs, int a_fullMs)
	{
		const auto view = g_view.load();
		if (view <= 0 || g_missing.load()) {
			return;
		}
		g_charging = true;
		CallGlobal("ShowView", {}, view, true);
		CallGlobal("Call", {}, view, std::string("chargeStart"), std::format("{{\"delay\":{},\"full\":{}}}", a_delayMs, a_fullMs));
	}

	void ChargeEnd()
	{
		const auto view = g_view.load();
		if (view <= 0 || !g_charging) {
			return;
		}
		g_charging = false;
		CallGlobal("Call", {}, view, std::string("chargeEnd"), std::string("{}"));
		HideLater(view, 700ms);
	}
}
