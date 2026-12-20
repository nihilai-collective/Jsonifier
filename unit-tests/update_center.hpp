/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/update_center.hpp
 */
#pragma once

#include "common.hpp"

struct update_center_core {
	std::string buildDate{};
	std::string version{};
	std::string name{};
	std::string sha1{};
	std::string url{};
};

struct update_center_dependency {
	std::string version{};
	std::string name{};
	bool optional{};
};

struct update_center_developer {
	std::optional<std::string> developerId{};
	std::optional<std::string> email{};
	std::optional<std::string> name{};
};

struct update_center_plugin {
	std::vector<update_center_dependency> dependencies{};
	std::optional<std::string> compatibleSinceVersion{};
	std::vector<update_center_developer> developers{};
	std::optional<std::vector<std::string>> labels{};
	std::optional<std::string> previousTimestamp{};
	std::optional<std::string> previousVersion{};
	std::optional<std::string> wiki{};
	std::string releaseTimestamp{};
	std::string requiredCore{};
	std::string buildDate{};
	std::string excerpt{};
	std::string version{};
	std::string title{};
	std::string name{};
	std::string sha1{};
	std::string gav{};
	std::string scm{};
	std::string url{};
};

struct update_center_signature {
	std::vector<std::string> certificates{};
	std::string correct_signature{};
	std::string correct_digest{};
	std::string signature{};
	std::string digest{};
};

struct update_center_message {
	std::unordered_map<std::string, update_center_plugin> plugins{};
	update_center_signature signature{};
	std::string updateCenterVersion{};
	std::string connectionCheckUrl{};
	update_center_core core{};
	std::string id{};
};

template<> struct jsonifier::core<update_center_core> {
	using value_type				 = update_center_core;
	static constexpr auto parseValue = createValue<&value_type::buildDate, &value_type::name, &value_type::sha1, &value_type::url, &value_type::version>();
};

template<> struct jsonifier::core<update_center_dependency> {
	using value_type				 = update_center_dependency;
	static constexpr auto parseValue = createValue<&value_type::name, &value_type::optional, &value_type::version>();
};

template<> struct jsonifier::core<update_center_developer> {
	using value_type				 = update_center_developer;
	static constexpr auto parseValue = createValue<&value_type::developerId, &value_type::email, &value_type::name>();
};

template<> struct jsonifier::core<update_center_plugin> {
	using value_type				 = update_center_plugin;
	static constexpr auto parseValue = createValue<&value_type::buildDate, &value_type::compatibleSinceVersion, &value_type::dependencies, &value_type::developers,
		&value_type::excerpt, &value_type::gav, &value_type::labels, &value_type::name, &value_type::previousTimestamp, &value_type::previousVersion, &value_type::releaseTimestamp,
		&value_type::requiredCore, &value_type::scm, &value_type::sha1, &value_type::title, &value_type::url, &value_type::version, &value_type::wiki>();
};

template<> struct jsonifier::core<update_center_signature> {
	using value_type = update_center_signature;
	static constexpr auto parseValue =
		createValue<&value_type::certificates, &value_type::correct_digest, &value_type::correct_signature, &value_type::digest, &value_type::signature>();
};

template<> struct jsonifier::core<update_center_message> {
	using value_type = update_center_message;
	static constexpr auto parseValue =
		createValue<&value_type::connectionCheckUrl, &value_type::core, &value_type::id, &value_type::plugins, &value_type::signature, &value_type::updateCenterVersion>();
};
