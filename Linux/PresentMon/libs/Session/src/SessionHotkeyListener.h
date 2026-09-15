// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::ses {
/// Reads keyboard evdev nodes and detects the configured capture-toggle chord.
class SessionHotkeyListener
{
public:
	/// Parsed global hotkey chord for capture toggle (evdev KEY_* codes).
	struct Binding
	{
		static constexpr uint32_t kModCtrl = 1U << 0;
		static constexpr uint32_t kModShift = 1U << 1;
		static constexpr uint32_t kModAlt = 1U << 2;
		static constexpr uint32_t kModSuper = 1U << 3;

		uint32_t requiredModifiers = 0;
		int keyCode = 0;

		/// Parses strings like `Ctrl+Shift+C` into evdev modifier mask and key code.
		[[nodiscard]] static std::optional<Binding> Parse(const std::string& spec);
		/// Default chord: Ctrl+Shift+C.
		[[nodiscard]] static Binding Default();
	};

	/// Opens evdev keyboard nodes and watches for the binding; errorMessage set on failure.
	[[nodiscard]] static std::optional<SessionHotkeyListener> Create(const Binding& binding, std::string& errorMessage);

	/// Reads and dispatches pending key events from pollFds_.
	void PumpEvents();
	/// Returns true once when the bound chord was pressed since the last consume.
	[[nodiscard]] bool ConsumeToggle();
	/// FDs to poll alongside capture sockets (keyboard devices).
	[[nodiscard]] const std::vector<int>& PollFds() const { return pollFds_; }
	/// Last setup or I/O error; empty when healthy.
	[[nodiscard]] const std::string& ErrorMessage() const { return errorMessage_; }

	SessionHotkeyListener(const SessionHotkeyListener&) = delete;
	SessionHotkeyListener& operator=(const SessionHotkeyListener&) = delete;
	/// Transfers device FD ownership from other.
	SessionHotkeyListener(SessionHotkeyListener&&) noexcept;
	SessionHotkeyListener& operator=(SessionHotkeyListener&&) noexcept;
	/// Closes opened evdev FDs.
	~SessionHotkeyListener();
private:
	explicit SessionHotkeyListener(Binding binding);

	/// Updates modifier/key state from one evdev KEY event (sourceFd for trace logs).
	void OnKeyEvent(int sourceFd, int code, int value);
	/// True when all requiredModifiers in binding_ are currently held.
	[[nodiscard]] bool ModifiersMatch() const;
	/// Human-readable modifier snapshot for trace logging.
	[[nodiscard]] std::string ModifiersHeldForLog() const;

	Binding binding_;
	std::vector<int> deviceFds_;
	std::vector<int> pollFds_;
	std::string errorMessage_;
	bool togglePending_ = false;
	bool leftCtrlDown_ = false;
	bool rightCtrlDown_ = false;
	bool leftShiftDown_ = false;
	bool rightShiftDown_ = false;
	bool leftAltDown_ = false;
	bool rightAltDown_ = false;
	bool leftSuperDown_ = false;
	bool rightSuperDown_ = false;
};
} // namespace pmon::lin::ses
