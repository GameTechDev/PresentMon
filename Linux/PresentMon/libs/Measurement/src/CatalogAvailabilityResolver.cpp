// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CatalogAvailabilityResolver.h"

#include "Measurement/LogicalDeviceDescriptor.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pmon::lin::msr {
namespace {
struct ScopeCatalogKey
{
	std::string catalogId;
	std::optional<LogicalDeviceId> scope;

	[[nodiscard]] bool operator==(const ScopeCatalogKey&) const = default;
};

struct ScopeCatalogKeyHash
{
	std::size_t operator()(const ScopeCatalogKey& key) const
	{
		std::size_t h = std::hash<std::string>{}(key.catalogId);
		if (key.scope) {
			h ^= std::hash<std::uint32_t>{}(key.scope->value) + 0x9e3779b9 + (h << 6) + (h >> 2);
		}
		return h;
	}
};

[[nodiscard]] std::optional<LogicalDeviceId> OutputScopeForCandidate(const ResolveCandidate& candidate)
{
	return candidate.logicalDeviceId;
}

[[nodiscard]] std::optional<LogicalDeviceId> InputScopeForOutput(const std::optional<LogicalDeviceId> outputScope,
																 const StreamRegistry& primary,
																 const std::string_view inputCatalogId)
{
	if (!outputScope) {
		return std::nullopt;
	}
	const std::string inputId(inputCatalogId);
	if (primary.HasResolvedCatalog(outputScope, inputId)) {
		return outputScope;
	}
	if (primary.HasResolvedCatalog(std::nullopt, inputId)) {
		return std::nullopt;
	}
	return outputScope;
}

class AvailabilityResolver
{
public:
	AvailabilityResolver(const StreamRegistry& primary, std::span<const ResolveCandidate> derivedProposals)
		: primary_(primary)
	{
		for (const ResolveCandidate& proposal : derivedProposals) {
			const std::optional<LogicalDeviceId> scope = OutputScopeForCandidate(proposal);
			derivedByScopeAndCatalog_[ScopeCatalogKey{.catalogId = proposal.catalogId, .scope = scope}].push_back(
				&proposal);
		}
	}

	[[nodiscard]] bool CandidateDependenciesSatisfied(const ResolveCandidate& candidate,
													  std::unordered_set<std::string>& stack)
	{
		const std::optional<LogicalDeviceId> outputScope = OutputScopeForCandidate(candidate);
		for (const std::string& inputId : candidate.inputCatalogIds) {
			const std::optional<LogicalDeviceId> inputScope = InputScopeForOutput(outputScope, primary_, inputId);
			if (!CanSupply(inputId, inputScope, stack)) {
				return false;
			}
		}
		return true;
	}
private:
	enum class MemoState
	{
		Unknown,
		Available,
		Unavailable,
	};

	[[nodiscard]] bool CanSupply(const std::string_view catalogId, const std::optional<LogicalDeviceId> scope,
								 std::unordered_set<std::string>& stack)
	{
		const ScopeCatalogKey key{.catalogId = std::string(catalogId), .scope = scope};
		if (stack.contains(key.catalogId)) {
			spdlog::error("catalog availability: cyclic dependency involving {}", key.catalogId);
			return false;
		}
		const auto memoIt = memo_.find(key);
		if (memoIt != memo_.end()) {
			return memoIt->second == MemoState::Available;
		}
		if (primary_.HasResolvedCatalog(scope, catalogId)) {
			memo_[key] = MemoState::Available;
			return true;
		}
		if (scope && primary_.HasResolvedCatalog(std::nullopt, catalogId)) {
			memo_[key] = MemoState::Available;
			return true;
		}

		stack.insert(key.catalogId);
		bool supplied = false;
		const auto proposalsIt = derivedByScopeAndCatalog_.find(key);
		if (proposalsIt != derivedByScopeAndCatalog_.end()) {
			for (const ResolveCandidate* proposal : proposalsIt->second) {
				if (ProposalDependenciesSatisfied(*proposal, stack)) {
					supplied = true;
					break;
				}
			}
		}
		stack.erase(key.catalogId);
		memo_[key] = supplied ? MemoState::Available : MemoState::Unavailable;
		return supplied;
	}

	[[nodiscard]] bool ProposalDependenciesSatisfied(const ResolveCandidate& proposal,
													 std::unordered_set<std::string>& stack)
	{
		const std::optional<LogicalDeviceId> outputScope = OutputScopeForCandidate(proposal);
		for (const std::string& inputId : proposal.inputCatalogIds) {
			const std::optional<LogicalDeviceId> inputScope = InputScopeForOutput(outputScope, primary_, inputId);
			if (!CanSupply(inputId, inputScope, stack)) {
				return false;
			}
		}
		return true;
	}

	const StreamRegistry& primary_;
	std::unordered_map<ScopeCatalogKey, std::vector<const ResolveCandidate*>, ScopeCatalogKeyHash>
		derivedByScopeAndCatalog_;
	std::unordered_map<ScopeCatalogKey, MemoState, ScopeCatalogKeyHash> memo_;
};
} // namespace

std::vector<ResolveCandidate> FilterAvailableDerivedCandidates(const StreamRegistry& primaryRegistry,
															   const std::span<const ResolveCandidate> derivedProposals)
{
	AvailabilityResolver resolver(primaryRegistry, derivedProposals);
	std::vector<ResolveCandidate> available;
	available.reserve(derivedProposals.size());
	std::unordered_set<std::string> stack;
	for (const ResolveCandidate& candidate : derivedProposals) {
		stack.clear();
		if (resolver.CandidateDependenciesSatisfied(candidate, stack)) {
			available.push_back(candidate);
		}
	}
	return available;
}
} // namespace pmon::lin::msr
