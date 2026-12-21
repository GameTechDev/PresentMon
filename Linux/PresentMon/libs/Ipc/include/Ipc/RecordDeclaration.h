// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/RawEvent.h>
#include <Ipc/RecorderReactor.h>

#include <functional>

namespace pmon::lin::ipc {
/// Declares one record type on a channel's dispatcher (see RawEventDispatcher::Declare).
using RecordDeclarationFn = std::function<void(RawEventDispatcher&)>;

/// Adds `declare` to the declarations of `channel`. Static initialization only; use RegisterRecordDeclaration.
void AddRecordDeclaration(ChannelKind channel, RecordDeclarationFn declare);

/// Declares the payload type `T` for its channel (RawEventTraits<T>::channel) in every channel handler constructed
/// afterwards. Put `const bool kDeclared = ipc::RegisterRecordDeclaration<T>();` at namespace scope next to the
/// recorder-side consumer of `T`. Records of `T` then never close the connection, even before the consumer binds.
template <class T>
bool RegisterRecordDeclaration()
{
	AddRecordDeclaration(RawEventTraits<T>::channel, [](RawEventDispatcher& dispatcher) { dispatcher.Declare<T>(); });
	return true;
}

/// Declares every record type registered for `channel` on `dispatcher`. A channel handler calls this once when it
/// is constructed.
void DeclareRecords(ChannelKind channel, RawEventDispatcher& dispatcher);
} // namespace pmon::lin::ipc
