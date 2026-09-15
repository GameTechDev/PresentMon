// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionHotkeyListener.h"

#include <CommonUtilities/StringUtil.h>

#include <linux/input-event-codes.h>
#include <linux/input.h>

#include <optional>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

namespace pmon::lin::ses {
namespace {
using pmon::lin::util::Trim;

/// Linux evdev letter keys are not contiguous; index by `'a'`…`'z'`.
inline constexpr std::array<int, 26> kLetterKeyCodes = {
	KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L, KEY_M,
	KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
};

/// Digit keys map `'0'`…`'9'` to KEY_0…KEY_9 (also non-contiguous in the header).
inline constexpr std::array<int, 10> kDigitKeyCodes = {
	KEY_0, KEY_1, KEY_2, KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9,
};

/// ASCII-lowercases a hotkey token for modifier name matching.
[[nodiscard]] std::string Lower(const std::string& value)
{
	std::string out = value;
	std::ranges::transform(out, out.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return out;
}

/// Splits `Ctrl+Shift+C` style chords on '+'.
[[nodiscard]] std::vector<std::string> SplitPlus(const std::string& spec)
{
	std::vector<std::string> parts;
	std::string rest = spec;
	while (!rest.empty()) {
		const auto pos = rest.find('+');
		if (pos == std::string::npos) {
			parts.push_back(Trim(rest));
			break;
		}
		parts.push_back(Trim(rest.substr(0, pos)));
		rest.erase(0, pos + 1);
	}
	return parts;
}

/// Maps a single key token to evdev KEY_* (letters, digits, F1–F24).
[[nodiscard]] std::optional<int> KeyCodeFromToken(const std::string& token)
{
	const std::string lower = Lower(token);
	if (lower.size() == 1 && lower[0] >= 'a' && lower[0] <= 'z') {
		return kLetterKeyCodes[static_cast<std::size_t>(lower[0] - 'a')];
	}
	if (lower.size() == 1 && lower[0] >= '0' && lower[0] <= '9') {
		return kDigitKeyCodes[static_cast<std::size_t>(lower[0] - '0')];
	}
	if (lower.size() >= 2 && lower[0] == 'f') {
		const auto num = std::stoi(lower.substr(1));
		if (num >= 1 && num <= 24) {
			return KEY_F1 + (num - 1);
		}
	}
	return std::nullopt;
}

inline constexpr const char* kInputDir = "/dev/input";

inline constexpr int kEvdevKeyBitLongCount =
	(KEY_MAX + 1 + static_cast<int>(sizeof(unsigned long)) * 8 - 1) / static_cast<int>(sizeof(unsigned long) * 8);

[[nodiscard]] bool EvdevKeyBitSet(const int code, const unsigned long* keyBits)
{
	if (code < 0 || code > KEY_MAX) {
		return false;
	}
	const unsigned long mask = 1UL << (static_cast<unsigned long>(code) % (sizeof(unsigned long) * 8));
	return (keyBits[static_cast<std::size_t>(code / (static_cast<int>(sizeof(unsigned long)) * 8))] & mask) != 0;
}

/// True for nodes that expose ordinary keyboard keys (not mice, buttons-only, etc.).
[[nodiscard]] bool IsKeyboardEvdevFd(const int fd)
{
	std::array<unsigned long, kEvdevKeyBitLongCount> keyBits{};
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits.data()) < 0) {
		return false;
	}
	const bool hasLetterKey = EvdevKeyBitSet(KEY_A, keyBits.data()) || EvdevKeyBitSet(KEY_Q, keyBits.data());
	const bool hasCommonKey = hasLetterKey || EvdevKeyBitSet(KEY_SPACE, keyBits.data()) ||
							  EvdevKeyBitSet(KEY_ENTER, keyBits.data()) ||
							  EvdevKeyBitSet(KEY_BACKSPACE, keyBits.data());
	if (!hasCommonKey) {
		return false;
	}
	const bool hasMouseButton = EvdevKeyBitSet(BTN_LEFT, keyBits.data()) || EvdevKeyBitSet(BTN_RIGHT, keyBits.data()) ||
								EvdevKeyBitSet(BTN_MIDDLE, keyBits.data());
	return !hasMouseButton || hasLetterKey;
}

[[nodiscard]] const char* KeyEventValueLabel(const int value)
{
	switch (value) {
	case 0:
		return "up";
	case 1:
		return "down";
	case 2:
		return "repeat";
	default:
		return "other";
	}
}
} // namespace

SessionHotkeyListener::Binding SessionHotkeyListener::Binding::Default()
{
	return Binding{
		.requiredModifiers = kModCtrl | kModShift,
		.keyCode = KEY_C,
	};
}

std::optional<SessionHotkeyListener::Binding> SessionHotkeyListener::Binding::Parse(const std::string& spec)
{
	const auto parts = SplitPlus(spec);
	if (parts.empty()) {
		return std::nullopt;
	}

	Binding binding{};
	std::optional<int> keyCode;

	for (const auto& part : parts) {
		if (part.empty()) {
			return std::nullopt;
		}
		const std::string token = Lower(part);
		if (token == "ctrl" || token == "control") {
			binding.requiredModifiers |= kModCtrl;
			continue;
		}
		if (token == "shift") {
			binding.requiredModifiers |= kModShift;
			continue;
		}
		if (token == "alt") {
			binding.requiredModifiers |= kModAlt;
			continue;
		}
		if (token == "super" || token == "meta" || token == "win") {
			binding.requiredModifiers |= kModSuper;
			continue;
		}
		if (keyCode) {
			return std::nullopt;
		}
		keyCode = KeyCodeFromToken(part);
		if (!keyCode) {
			return std::nullopt;
		}
	}

	if (!keyCode || binding.requiredModifiers == 0) {
		return std::nullopt;
	}
	binding.keyCode = *keyCode;
	return binding;
}

SessionHotkeyListener::SessionHotkeyListener(Binding binding)
	: binding_(binding)
{}

SessionHotkeyListener::SessionHotkeyListener(SessionHotkeyListener&& other) noexcept
	: binding_(other.binding_)
	, deviceFds_(std::move(other.deviceFds_))
	, pollFds_(std::move(other.pollFds_))
	, errorMessage_(std::move(other.errorMessage_))
	, togglePending_(other.togglePending_)
	, leftCtrlDown_(other.leftCtrlDown_)
	, rightCtrlDown_(other.rightCtrlDown_)
	, leftShiftDown_(other.leftShiftDown_)
	, rightShiftDown_(other.rightShiftDown_)
	, leftAltDown_(other.leftAltDown_)
	, rightAltDown_(other.rightAltDown_)
	, leftSuperDown_(other.leftSuperDown_)
	, rightSuperDown_(other.rightSuperDown_)
{
	other.deviceFds_.clear();
	other.pollFds_.clear();
}

SessionHotkeyListener& SessionHotkeyListener::operator=(SessionHotkeyListener&& other) noexcept
{
	if (this != &other) {
		for (const int fd : deviceFds_) {
			close(fd);
		}
		binding_ = other.binding_;
		deviceFds_ = std::move(other.deviceFds_);
		pollFds_ = std::move(other.pollFds_);
		errorMessage_ = std::move(other.errorMessage_);
		togglePending_ = other.togglePending_;
		leftCtrlDown_ = other.leftCtrlDown_;
		rightCtrlDown_ = other.rightCtrlDown_;
		leftShiftDown_ = other.leftShiftDown_;
		rightShiftDown_ = other.rightShiftDown_;
		leftAltDown_ = other.leftAltDown_;
		rightAltDown_ = other.rightAltDown_;
		leftSuperDown_ = other.leftSuperDown_;
		rightSuperDown_ = other.rightSuperDown_;
		other.deviceFds_.clear();
		other.pollFds_.clear();
	}
	return *this;
}

SessionHotkeyListener::~SessionHotkeyListener()
{
	for (const int fd : deviceFds_) {
		close(fd);
	}
}

std::optional<SessionHotkeyListener> SessionHotkeyListener::Create(const Binding& binding, std::string& errorMessage)
{
	SessionHotkeyListener listener(binding);

	DIR* dir = opendir(kInputDir);
	if (dir == nullptr) {
		errorMessage = std::string{"opendir "} + kInputDir + " failed: " + std::strerror(errno);
		return std::nullopt;
	}

	while (const dirent* entry = readdir(dir)) {
		const std::string name(entry->d_name);
		if (!name.starts_with("event")) {
			continue;
		}
		const std::string path = std::string{kInputDir} + '/' + std::string(name);
		const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) {
			spdlog::trace("capture hotkey listener: skip {} (open failed: {})", path, std::strerror(errno));
			continue;
		}

		unsigned long evBits = 0;
		if (ioctl(fd, EVIOCGBIT(0, sizeof(evBits)), &evBits) < 0 || (evBits & (1U << EV_KEY)) == 0) {
			spdlog::trace("capture hotkey listener: skip {} fd={} (no EV_KEY)", path, fd);
			close(fd);
			continue;
		}
		if (!IsKeyboardEvdevFd(fd)) {
			spdlog::trace("capture hotkey listener: skip {} fd={} (not a keyboard)", path, fd);
			close(fd);
			continue;
		}
		spdlog::trace("capture hotkey listener: opened keyboard {} fd={}", path, fd);
		listener.deviceFds_.push_back(fd);
		listener.pollFds_.push_back(fd);
	}
	closedir(dir);

	if (listener.deviceFds_.empty()) {
		errorMessage = "no readable keyboard evdev nodes under /dev/input (add user to 'input' group or run "
					   "with appropriate permissions)";
		return std::nullopt;
	}

	spdlog::info("capture hotkey listener: watching {} keyboard device(s)", listener.deviceFds_.size());
	spdlog::trace("capture hotkey listener: binding key_code={} required_modifiers=0x{:x}", binding.keyCode,
				  binding.requiredModifiers);
	return listener;
}

bool SessionHotkeyListener::ModifiersMatch() const
{
	const auto required = binding_.requiredModifiers;
	const bool ctrlDown = leftCtrlDown_ || rightCtrlDown_;
	const bool shiftDown = leftShiftDown_ || rightShiftDown_;
	const bool altDown = leftAltDown_ || rightAltDown_;
	const bool superDown = leftSuperDown_ || rightSuperDown_;
	if ((required & Binding::kModCtrl) != 0 && !ctrlDown) {
		return false;
	}
	if ((required & Binding::kModShift) != 0 && !shiftDown) {
		return false;
	}
	if ((required & Binding::kModAlt) != 0 && !altDown) {
		return false;
	}
	if ((required & Binding::kModSuper) != 0 && !superDown) {
		return false;
	}
	return true;
}

std::string SessionHotkeyListener::ModifiersHeldForLog() const
{
	std::string out;
	auto append = [&](const char* label, const bool down) {
		if (down) {
			if (!out.empty()) {
				out += '+';
			}
			out += label;
		}
	};
	append("ctrl", leftCtrlDown_ || rightCtrlDown_);
	append("shift", leftShiftDown_ || rightShiftDown_);
	append("alt", leftAltDown_ || rightAltDown_);
	append("super", leftSuperDown_ || rightSuperDown_);
	if (out.empty()) {
		return "(none)";
	}
	return out;
}

void SessionHotkeyListener::OnKeyEvent(const int sourceFd, const int code, const int value)
{
	const bool down = value != 0;
	const bool wasModifierTracked = code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL || code == KEY_LEFTSHIFT ||
									code == KEY_RIGHTSHIFT || code == KEY_LEFTALT || code == KEY_RIGHTALT ||
									code == KEY_LEFTMETA || code == KEY_RIGHTMETA;
	switch (code) {
	case KEY_LEFTCTRL:
		leftCtrlDown_ = down;
		break;
	case KEY_RIGHTCTRL:
		rightCtrlDown_ = down;
		break;
	case KEY_LEFTSHIFT:
		leftShiftDown_ = down;
		break;
	case KEY_RIGHTSHIFT:
		rightShiftDown_ = down;
		break;
	case KEY_LEFTALT:
		leftAltDown_ = down;
		break;
	case KEY_RIGHTALT:
		rightAltDown_ = down;
		break;
	case KEY_LEFTMETA:
		leftSuperDown_ = down;
		break;
	case KEY_RIGHTMETA:
		rightSuperDown_ = down;
		break;
	default:
		break;
	}

	if (wasModifierTracked) {
		spdlog::trace("capture hotkey processed: fd={} modifier code={} {} held={}", sourceFd, code,
					  KeyEventValueLabel(value), ModifiersHeldForLog());
	} else if (code == binding_.keyCode) {
		const bool modifiersMatch = ModifiersMatch();
		spdlog::trace("capture hotkey processed: fd={} binding key code={} {} held={} modifiers_match={}", sourceFd,
					  code, KeyEventValueLabel(value), ModifiersHeldForLog(), modifiersMatch);
	} else {
		spdlog::trace("capture hotkey processed: fd={} code={} {} held={}", sourceFd, code, KeyEventValueLabel(value),
					  ModifiersHeldForLog());
	}

	if (code == binding_.keyCode && value == 1 && ModifiersMatch()) {
		togglePending_ = true;
		spdlog::trace("capture hotkey: toggle armed (binding key down with matching modifiers)");
	} else if (code == binding_.keyCode && value == 1) {
		spdlog::trace("capture hotkey: binding key down ignored (modifiers required but not held)");
	}
}

void SessionHotkeyListener::PumpEvents()
{
	input_event event{};
	for (const int fd : deviceFds_) {
		while (true) {
			const ssize_t n = read(fd, &event, sizeof(event));
			if (n != static_cast<ssize_t>(sizeof(event))) {
				if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
					spdlog::trace("capture hotkey evdev: fd={} read error: {}", fd, std::strerror(errno));
				}
				break;
			}
			spdlog::trace("capture hotkey evdev: fd={} type={} code={} value={}", fd, event.type, event.code,
						  event.value);
			if (event.type == EV_KEY) {
				OnKeyEvent(fd, event.code, event.value);
			}
		}
	}
}

bool SessionHotkeyListener::ConsumeToggle()
{
	if (!togglePending_) {
		return false;
	}
	togglePending_ = false;
	spdlog::trace("capture hotkey: toggle consumed by capture loop");
	return true;
}
} // namespace pmon::lin::ses
