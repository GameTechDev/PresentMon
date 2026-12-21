// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

namespace pmon::lin::ifr {
// Environment contract between `presentmon` (which writes it once into the target's environment) and every injected
// framework.

/// Comma-separated injected framework module tokens to compose, in any order (the injected framework's module table
/// fixes hook order). Unset composes kDefaultModules; an unknown token is reported as an unimplemented-module warning
/// in framework.describe.
inline constexpr const char* kFrameworkModulesEnv = "PMON_MODULES";
/// Present measurement module (Frame channel events).
inline constexpr const char* kPresentModule = "present";
/// Overlay module (UI rendered into the presented image).
inline constexpr const char* kOverlayModule = "overlay";
/// Surface inspection module; membership plus a recorder socket enables present-correlated snapshots and pixels.
inline constexpr const char* kInspectionModule = "inspection";
/// Composed-only surface inspection: the presented image alone (snapshot without agent mode). Starts at the composed
/// stage with no target copy or offscreen target. Ignored when kInspectionModule is also requested, which covers it.
inline constexpr const char* kInspectionComposedModule = "inspection-composed";
/// Modules composed when kFrameworkModulesEnv is unset.
inline constexpr const char* kDefaultModules = "present";

/// injected framework log destination env (stderr, file path, or off); read by the in-process injected framework
/// logger.
inline constexpr const char* kPmonFrameworkLogEnv = "PMON_FRAMEWORK_LOG";
/// injected framework minimum log level env (trace, debug, info, warn, error).
inline constexpr const char* kPmonFrameworkLogLevelEnv = "PMON_FRAMEWORK_LOG_LEVEL";
/// injected framework log format env (`text` or `jsonl`).
inline constexpr const char* kPmonFrameworkLogFormatEnv = "PMON_FRAMEWORK_LOG_FORMAT";
} // namespace pmon::lin::ifr
