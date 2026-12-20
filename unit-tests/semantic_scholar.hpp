/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * unit-tests/semantic_scholar.hpp
 */
#pragma once

#include "common.hpp"

struct semantic_scholar_author {
	std::vector<std::string> ids{};
	std::string name{};
};

struct semantic_scholar_paper {
	std::vector<semantic_scholar_author> authors{};
	std::vector<std::string> fieldsOfStudy{};
	std::vector<std::string> outCitations{};
	std::vector<std::string> inCitations{};
	std::vector<std::string> entities{};
	std::vector<std::string> pdfUrls{};
	std::vector<std::string> sources{};
	std::optional<int64_t> year{};
	std::string journalVolume{};
	std::string paperAbstract{};
	std::string journalPages{};
	std::string journalName{};
	std::string s2PdfUrl{};
	std::string doiUrl{};
	std::string magId{};
	std::string s2Url{};
	std::string title{};
	std::string venue{};
	std::string pmid{};
	std::string doi{};
	std::string id{};
};

using semantic_scholar_message = std::vector<semantic_scholar_paper>;

template<> struct jsonifier::core<semantic_scholar_author> {
	using value_type				 = semantic_scholar_author;
	static constexpr auto parseValue = createValue<&value_type::name, &value_type::ids>();
};

template<> struct jsonifier::core<semantic_scholar_paper> {
	using value_type				 = semantic_scholar_paper;
	static constexpr auto parseValue = createValue<&value_type::entities, &value_type::magId, &value_type::journalVolume, &value_type::journalPages, &value_type::pmid,
		&value_type::fieldsOfStudy, &value_type::year, &value_type::outCitations, &value_type::s2Url, &value_type::s2PdfUrl, &value_type::id, &value_type::authors,
		&value_type::journalName, &value_type::paperAbstract, &value_type::inCitations, &value_type::pdfUrls, &value_type::title, &value_type::doi, &value_type::sources,
		&value_type::doiUrl, &value_type::venue>();
};
