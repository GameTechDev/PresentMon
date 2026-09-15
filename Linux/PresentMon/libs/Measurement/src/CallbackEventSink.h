// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/IEventSink.h>

#include <functional>
#include <utility>

namespace pmon::lin::msr {
/// `IEventSink` adapter that invokes a stored callable for each incoming `StreamEvent`.
class CallbackEventSink final : public IEventSink
{
public:
	/// User callback type; receives ownership of each event by value.
	using Handler = std::function<void(StreamEvent)>;

	/// Stores \p handler; null handlers are ignored in `OnEvent`.
	explicit CallbackEventSink(Handler handler)
		: handler_(std::move(handler))
	{}

	/// Forwards to the stored handler when non-empty.
	void OnEvent(const StreamEvent& event) override
	{
		if (handler_) {
			handler_(event);
		}
	}
private:
	/// Callable invoked for each event; may be empty.
	Handler handler_;
};
} // namespace pmon::lin::msr
