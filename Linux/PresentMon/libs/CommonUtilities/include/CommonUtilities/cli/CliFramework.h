// Copyright (C) 2017-2024 Intel Corporation
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom
// the Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included
// in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
// OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
// THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES
// OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
// ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
// OR OTHER DEALINGS IN THE SOFTWARE.
// SPDX-License-Identifier: MIT

#pragma once

#include <CLI/CLI.hpp>

#include <cassert>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace pmon::lin::util::cli {
/// Participates in CLI validation rules (options, flags, subcommands).
class OptionsElement_
{
public:
	virtual ~OptionsElement_() = default;
	/// True when the underlying CLI11 option was present on the command line.
	virtual operator bool() const = 0;
};

/// Nested CLI11 subcommand handle (see Subcommand class).
class Subcommand;

/// Owns the root CLI11 app, groups, and parse lifecycle for one options type.
class OptionsContainer
{
	template <typename T>
	friend class Option;
	template <class T>
	friend class OptionsBase;
	friend class Flag;
	friend class Subcommand;
	friend struct RuleBase_;
public:
	/// Builds the root CLI11 app with description and command name.
	OptionsContainer(const char* description, const char* name);
	/// Application / subcommand name registered with CLI11.
	std::string GetName() const;
private:
	void AddGroup_(std::string name, std::string desc);
	CLI::App* AddSubcommand_(std::string name, std::string desc);
	// types
	/// UTF-16 argv conversion for Windows entry points.
	class ConvertedNarrowOptions_
	{
	public:
		/// Converts wide argv to owned UTF-8 strings for CLI11 on Windows.
		ConvertedNarrowOptions_(int argc, const wchar_t* const* wargv);
		~ConvertedNarrowOptions_();
		const char* const* GetRawPointerArray() const;

		ConvertedNarrowOptions_(const ConvertedNarrowOptions_&) = delete;
		ConvertedNarrowOptions_& operator=(const ConvertedNarrowOptions_&) = delete;
		ConvertedNarrowOptions_(ConvertedNarrowOptions_&&) = delete;
		ConvertedNarrowOptions_& operator=(ConvertedNarrowOptions_&&) = delete;
	private:
		std::vector<std::string> ownedStrings_;
		std::vector<char*> stringPointerArray;
	};
	/// Parses argv into the CLI11 app; throws CLI::ParseError on failure.
	void Finalize_(int argc, const char* const* argv);
	/// Formats help/usage and returns process exit code for the parse error.
	int Exit_(const CLI::ParseError& e, bool captureDiagnostics);
	std::string GetDiagnostics_() const;
	/// Positional arguments after options (child argv for PresentMon).
	std::vector<std::string> Remaining_() const;
	// data
	std::ostringstream diagnostics_;
	bool finalized_ = false;
	std::string activeGroup_;
	CLI::App app_;
	CLI::App* pCurrentSubcommand_ = &app_;
	std::vector<std::string> subcommandNames_;
	std::vector<std::string> strippedChildArgv_;
	std::vector<std::string> parseArgvStrings_;
};

template <class T>
/// CRTP singleton holder: T defines static name/description and registers options in its ctor.
class OptionsBase : public OptionsContainer
{
public:
	OptionsBase()
		: OptionsContainer{T::description, T::name}
	{}
	/// Parsed options; asserts Init completed successfully.
	static const T& Get()
	{
		auto& opts = Get_();
		assert(opts.finalized_);
		return opts;
	}
	/// Wide-argv entry; converts to UTF-8 then parses.
	static std::optional<int> Init(int argc, const wchar_t* const* wargv, bool captureDiagnostics = false)
	{
		ConvertedNarrowOptions_ narrowArgs{argc, wargv};
		return Init(argc, narrowArgs.GetRawPointerArray(), captureDiagnostics);
	}
	/// Parses narrow argv; returns exit code on CLI errors, nullopt on success, -1 on unexpected failure.
	static std::optional<int> Init(int argc, const char* const* argv, bool captureDiagnostics = false) noexcept
	{
		try {
			auto& opts = Get_();
			try {
				opts.Finalize_(argc, argv);
				return {};
			} catch (const CLI::ParseError& e) {
				return opts.Exit_(e, captureDiagnostics);
			}
		} catch (...) {
			return -1;
		}
	}
	/// True after a successful Init parse.
	static bool IsInitialized() { return Get_().finalized_; }
	/// Help or error text from the last Exit_ call when captureDiagnostics was true.
	static std::string GetDiagnostics() { return Get_().GetDiagnostics_(); }
	/// Positional arguments remaining after option parse (e.g. child argv).
	static std::vector<std::string> Remaining() { return Get_().Remaining_(); }
private:
	/// Process-wide singleton options instance for T.
	static T& Get_()
	{
		static T opts;
		return opts;
	}
};

template <typename T>
/// Typed CLI11 option with presence checking and optional extraction.
class Option : public OptionsElement_
{
	friend struct RuleBase_;
public:
	template <class U>
	Option(OptionsContainer* pParent, std::string names, const T& defaultValue, std::string description, U&& customizer)
		: data_{defaultValue}
	{
		// create the option
		pOption_ = pParent->pCurrentSubcommand_->add_option(std::move(names), data_, std::move(description));
		// if customizer is a Validator object, add it to the option
		if constexpr (std::is_base_of_v<CLI::Validator, std::decay_t<U>>) {
			if (customizer.get_modifying()) {
				pOption_->transform(std::forward<U>(customizer));
			} else {
				pOption_->check(std::forward<U>(customizer));
			}
		} else { // if customizer not a Validator, assume it's a function that works on the Option and call it
			customizer(pOption_);
		}
		OptionCommonPostCreate_(pParent);
	}
	Option(OptionsContainer* pParent, std::string names, const T& defaultValue, std::string description)
		: data_{defaultValue}
	{
		// create the option
		pOption_ = pParent->pCurrentSubcommand_->add_option(std::move(names), data_, std::move(description));
		OptionCommonPostCreate_(pParent);
	}
	Option(const Option&) = delete;
	Option& operator=(const Option&) = delete;
	Option(Option&&) = delete;
	Option& operator=(Option&&) = delete;
	~Option() override = default;
	/// Parsed value (default when option omitted).
	const T& operator*() const { return data_; }
	/// True when the user supplied this option.
	operator bool() const final { return (bool)*pOption_; }
	bool operator!() const { return !bool(*this); }
	const T* operator->() const { return &data_; }
	/// Value only when the option was present on the command line.
	std::optional<T> AsOptional() const
	{
		if (*this) {
			return **this;
		}
		return {};
	}
	/// CLI11 long/short name token for this option.
	std::string GetName() const { return pOption_->get_name(); }
private:
	void OptionCommonPostCreate_(OptionsContainer* pParent)
	{
		// add to active group
		if (!pParent->activeGroup_.empty()) {
			pOption_->group(pParent->activeGroup_);
		}
	}
	// data
	T data_;
	CLI::Option* pOption_ = nullptr;
};

/// Boolean CLI11 flag (count-style presence).
class Flag : public OptionsElement_
{
	friend struct RuleBase_;
public:
	/// Registers a boolean CLI11 flag on the current subcommand.
	Flag(OptionsContainer* pParent, std::string names, std::string description);
	/// Flag value after parse (typically true when present).
	bool operator*() const;
	operator bool() const final;
	bool operator!() const;
	std::string GetName() const { return pOption_->get_name(); }
	/// Same as operator bool for flags.
	bool IsPresent() const;
private:
	bool data_ = false;
	CLI::Option* pOption_ = nullptr;
};

/// Shared helpers for CLI11 validation rule types.
struct RuleBase_
{
protected:
	template <class T>
	/// CLI11 option pointer for validation rules.
	CLI::Option* GetOption_(T& el) const
	{
		return el.pOption_;
	}
	CLI::App& GetApp_(OptionsContainer& con) const { return con.app_; }
	/// Registers an option group on the container's current subcommand.
	void AddGroup_(OptionsContainer& con, std::string name, std::string desc = {})
	{
		con.AddGroup_(std::move(name), std::move(desc));
	}
	/// Adds a nested CLI11 subcommand and returns its App pointer.
	const CLI::App* AddSubcommand_(OptionsContainer& con, std::string name, std::string desc = {})
	{
		return con.AddSubcommand_(std::move(name), std::move(desc));
	}
};

/// Marks listed options mutually exclusive in CLI11.
class MutualExclusion : RuleBase_
{
public:
	template <class... T>
	MutualExclusion(T&... elements)
	{
		Exclude(elements...);
	}
private:
	template <class T, class... Rest>
	/// Applies CLI11 excludes() between all listed options.
	void Exclude(T& pivot, const Rest&... rest) const
	{
		if constexpr (sizeof...(rest) > 0) {
			GetOption_(pivot)->excludes(GetOption_(rest)...);
			Exclude(rest...);
		}
	}
};

/// Marks an option required when parsing succeeds.
class Mandatory : RuleBase_
{
public:
	template <class T>
	Mandatory(T& element)
	{
		GetOption_(element)->required(true);
	}
};

/// Chains CLI11 needs() dependencies between options.
class Dependency : RuleBase_
{
public:
	template <class... T>
	Dependency(T&... elements)
	{
		Depend_(elements...);
	}
private:
	template <class T, class... Rest>
	/// Applies CLI11 needs() from pivot to the rest.
	void Depend_(T& pivot, const Rest&... rest) const
	{
		GetOption_(pivot)->needs(GetOption_(rest)...);
	}
};

/// Allows positional extras on the root app (child command argv).
class AllowExtras : RuleBase_
{
public:
	AllowExtras(OptionsContainer* pCon) { GetApp_(*pCon).allow_extras(true); }
};

/// Starts a named CLI11 option group for subsequent Option/Flag registrations.
class Group : RuleBase_
{
public:
	/// Opens a named option group for subsequent Option/Flag registrations.
	Group(OptionsContainer* pCon, std::string name, std::string desc = {})
	{
		AddGroup_(*pCon, std::move(name), std::move(desc));
	}
};

/// Registers a nested CLI11 subcommand and tracks whether it was invoked.
class Subcommand : RuleBase_
{
public:
	/// Registers name/desc as a nested CLI11 subcommand on pCon.
	Subcommand(OptionsContainer* pCon, std::string name, std::string desc = {})
		: pParent_{pCon}
	{
		pSubcommand_ = AddSubcommand_(*pCon, std::move(name), std::move(desc));
	}
	/// True when this subcommand appeared on the command line.
	bool Active() const
	{
		if (pSubcommand_) {
			return pSubcommand_->parsed();
		}
		return false;
	}
	/// Permits child argv after this subcommand's options.
	void AllowExtras() const
	{
		if (pSubcommand_) {
			const_cast<CLI::App*>(pSubcommand_)->allow_extras(true);
		}
	}
	/// Hides short -h; only --help is advertised for this subcommand.
	void UseLongHelpOnly() const
	{
		if (pSubcommand_) {
			const_cast<CLI::App*>(pSubcommand_)->set_help_flag("--help");
		}
	}
	/// Positional args for the active subcommand (or stripped child argv when set).
	[[nodiscard]] std::vector<std::string> Remaining() const
	{
		if (!pSubcommand_ || !pSubcommand_->parsed()) {
			return {};
		}
		if (pParent_ && !pParent_->strippedChildArgv_.empty()) {
			return pParent_->strippedChildArgv_;
		}
		return pSubcommand_->remaining();
	}
private:
	OptionsContainer* pParent_ = nullptr;
	const CLI::App* pSubcommand_ = nullptr;
};

/// Enables extras and long-only help on a run-style subcommand.
class AllowSubcommandExtras : RuleBase_
{
public:
	explicit AllowSubcommandExtras(Subcommand& subcommand)
	{
		subcommand.AllowExtras();
		subcommand.UseLongHelpOnly();
	}
};

/// Creates an unnamed option group (options hidden from grouped help listing).
class SilentGroup : RuleBase_
{
public:
	SilentGroup(OptionsContainer* pCon) { AddGroup_(*pCon, {}); }
};

/// CLI11 validator that strips comma digit separators before numeric parse.
inline auto RemoveCommas = CLI::Validator(
	[](std::string& input) {
		std::erase(input, ',');
		return "";
	},
	"Removes all commas from the input string, meant to aid parsing numbers with commas as digit group separators",
	"Remove Digit Group Commas");
} // namespace pmon::lin::util::cli
