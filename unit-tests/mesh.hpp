/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/mesh.hpp
 */
#pragma once

#include "common.hpp"

struct mesh_batch {
	std::vector<int64_t> vertexRange{};
	std::vector<int64_t> indexRange{};
	std::vector<int64_t> usedBones{};
};

struct mesh_morph_targets {};

struct mesh_message {
	std::vector<std::vector<double>> influences{};
	std::vector<mesh_batch> batches{};
	std::vector<double> positions{};
	std::vector<int64_t> indices{};
	std::vector<int64_t> colors{};
	std::vector<double> normals{};
	std::vector<double> tex0{};
	mesh_morph_targets morphTargets{};
};

template<> struct jsonifier::core<mesh_batch> {
	using value_type				 = mesh_batch;
	static constexpr auto parseValue = createValue<&value_type::indexRange, &value_type::vertexRange, &value_type::usedBones>();
};

template<> struct jsonifier::core<mesh_morph_targets> {
	using value_type				 = mesh_morph_targets;
	static constexpr auto parseValue = createValue();
};

template<> struct jsonifier::core<mesh_message> {
	using value_type				 = mesh_message;
	static constexpr auto parseValue = createValue<&value_type::batches, &value_type::morphTargets, &value_type::positions, &value_type::tex0, &value_type::colors,
		&value_type::influences, &value_type::normals, &value_type::indices>();
};
