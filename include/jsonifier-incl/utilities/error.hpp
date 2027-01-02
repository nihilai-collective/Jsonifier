/*
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Nihilai Collective Corp
 * https://github.com/nihilai-collective/jsonifier
 * include/jsonifier-incl/utilities/error.hpp
 */
#pragma once

#include <jsonifier-incl/core/fastio.hpp>
#include <jsonifier-incl/utilities/get_enum_name.hpp>
#include <jsonifier-incl/utilities/i_to_str.hpp>
#include <jsonifier-incl/utilities/simd.hpp>

namespace jsonifier::internal {

	enum class status_classes : uint8_t {
		unset,
		parsing,
		minifying,
		prettifying,
		count,
	};

	enum class parse_statuses : uint8_t {
		success,
		missing_key_start,
		missing_object_start,
		missing_object_end,
		missing_array_start,
		missing_array_end,
		invalid_string_characters,
		missing_colon,
		missing_comma,
		invalid_number_value,
		invalid_null_value,
		invalid_bool_value,
		no_input,
		unfinished_input,
		unexpected_string_end,
		unexpected_end_of_input,
		exceeded_max_depth,
		unexpected_token,
		illegal_control_character,
		incorrect_type,
		no_such_field,
		index_out_of_bounds,
		invalid_json_pointer,
		capacity,
		count,
	};

	enum class minify_statuses : uint8_t {
		success,
		no_input,
		invalid_string_length,
		count,
	};

	enum class prettify_statuses : uint8_t {
		success,
		no_input,
		incorrect_structural_index,
		unclosed_object,
		unclosed_array,
		imbalanced_braces,
		count,
	};

	inline void appendErrorType(status_classes status_class, string& stream, uint64_t value) noexcept {
		switch (static_cast<uint64_t>(status_class)) {
			case static_cast<uint64_t>(status_classes::parsing): {
				stream += getName(static_cast<parse_statuses>(value));
				return;
			}
			case static_cast<uint64_t>(status_classes::minifying): {
				stream += getName(static_cast<minify_statuses>(value));
				return;
			}
			case static_cast<uint64_t>(status_classes::prettifying): {
				stream += getName(static_cast<prettify_statuses>(value));
				return;
			}
			default: {
				return;
			}
		}
	}

	inline void appendUnsigned(string& stream, uint64_t value) noexcept {
		uint8_t buffer[24];
		auto* end{ to_chars<uint64_t>::impl(buffer, value) };
		stream.append(std::bit_cast<const char*>(+buffer), static_cast<uint64_t>(end - buffer));
	}

	inline void appendEscapedByte(string& stream, char b) noexcept {
		switch (b) {
			case '\a': {
				stream += "\\a";
				return;
			}
			case '\b': {
				stream += "\\b";
				return;
			}
			case '\f': {
				stream += "\\f";
				return;
			}
			case '\n': {
				stream += "\\n";
				return;
			}
			case '\r': {
				stream += "\\r";
				return;
			}
			case '\t': {
				stream += "\\t";
				return;
			}
			case '\v': {
				stream += "\\v";
				return;
			}
			case '\\': {
				stream += "\\\\";
				return;
			}
			case '\'': {
				stream += "\\'";
				return;
			}
			case '\"': {
				stream += "\\\"";
				return;
			}
			case '\0': {
				stream += "\\0";
				return;
			}
			default: {
				if (std::isprint(static_cast<uint8_t>(b))) {
					stream += b;
					return;
				} else {
					static constexpr char hexDigits[]{ "0123456789abcdef" };
					stream += "\\x";
					stream += hexDigits[(static_cast<uint8_t>(b) >> 4U) & 0xFU];
					stream += hexDigits[static_cast<uint64_t>(b) & 0xFU];
					return;
				}
			}
		}
	}

	enum class json_structural_types : int8_t {
		error		 = -1,
		unset		 = 0,
		string		 = '"',
		comma		 = ',',
		number		 = '-',
		colon		 = ':',
		array_start	 = '[',
		array_end	 = ']',
		null		 = 'n',
		boolean		 = 't',
		object_start = '{',
		object_end	 = '}',
	};

	consteval array<bool, 256ULL> genBoolTable() noexcept {
		array<bool, 256ULL> returnValues{};
		returnValues[uint_c_v<'t'>] = true;
		returnValues[uint_c_v<'f'>] = true;
		return returnValues;
	}

	alignas(64) inline constexpr auto boolTableRaw{ genBoolTable() };

	inline constexpr const bool* __restrict boolTable{ boolTableRaw.data() };

	struct error {
		inline error() noexcept = default;

		template<typename error_class> inline error(const std::source_location& sourceLocation, status_classes errorClassNew, read_buffer_ptr rootIter, read_buffer_ptr errorPos,
			read_buffer_ptr endIter, error_class typeNew) noexcept
			: errorReport{ formatReport(sourceLocation, errorClassNew, static_cast<uint64_t>(typeNew), rootIter, errorPos, endIter) }, errorType{ static_cast<uint64_t>(typeNew) },
			  errorClass{ errorClassNew } {
		}

		template<status_classes errorClassNew, typename error_class> inline static error constructError(error_class typeNew, read_buffer_ptr rootIter, read_buffer_ptr errorPos,
			read_buffer_ptr endIter, const std::source_location& sourceLocation = std::source_location::current()) noexcept {
			return { sourceLocation, errorClassNew, rootIter, errorPos, endIter, typeNew };
		}

		template<status_classes errorClassNew, auto typeNew> inline static error constructError(read_buffer_ptr rootIter, read_buffer_ptr errorPos, read_buffer_ptr endIter,
			const std::source_location& sourceLocation = std::source_location::current()) noexcept {
			return { sourceLocation, errorClassNew, rootIter, errorPos, endIter, typeNew };
		}

		inline bool operator==(const error& rhs) const noexcept {
			return errorClass == rhs.errorClass && errorType == rhs.errorType && getInputReport() == rhs.getInputReport();
		}

		inline string_view getInputReport() const noexcept {
			const string_view report{ errorReport.data(), errorReport.size() };
			return report.substr(0, report.find("\nIn file: "));
		}

		inline static string formatReport(const std::source_location& sourceLocation, status_classes errorClass, uint64_t errorType, read_buffer_ptr rootIter,
			read_buffer_ptr errorPos, read_buffer_ptr endIter) noexcept {
			uint64_t line		= 0;
			uint64_t localIndex = 0;
			uint64_t errorIndex = 0;
			string context{};
			if (errorPos && endIter && rootIter && errorPos >= rootIter && errorPos <= endIter) {
				errorIndex = static_cast<uint64_t>(errorPos - rootIter);

				line = static_cast<uint64_t>(std::count(rootIter, errorPos, '\n') + 1);

				read_buffer_ptr scan{ errorPos };
				uint64_t distanceFromLineStart{ 0 };
				while (scan > rootIter && *(scan - 1) != '\n') {
					--scan;
					++distanceFromLineStart;
				}
				localIndex = distanceFromLineStart;

				if (errorPos < endIter) {
					uint64_t errorLength{ std::min(static_cast<uint64_t>(16ULL), static_cast<uint64_t>(endIter - errorPos)) };
					string_view view{ std::bit_cast<const char*>(errorPos), errorLength };
					context = string{ std::begin(view), view.size() };
					for (auto& c: context) {
						if (c == '\t') {
							c = ' ';
						}
					}
				}
			}
			string stream{};
			stream += "Error of Class: ";
			stream += getName(errorClass);
			stream += ", of Type: ";
			appendErrorType(errorClass, stream, errorType);
			stream += ", at global index: ";
			appendUnsigned(stream, errorIndex);
			stream += ", on line: ";
			appendUnsigned(stream, line);
			stream += ", at local index: ";
			appendUnsigned(stream, localIndex);
			if (!context.empty()) {
				stream += "\nHere's some of the string's values: ";
				collectValues(stream, context);
			}
			stream += "\nIn file: ";
			stream += sourceLocation.file_name();
			stream += ", at line/column: ";
			appendUnsigned(stream, sourceLocation.line());
			stream += ":";
			appendUnsigned(stream, sourceLocation.column());
			stream += "\n";
			return stream;
		}

		inline static void collectValues(string& stream, const string& inputValues) noexcept {
			for (uint64_t i{ 0 }; i < 32 && i < inputValues.size(); ++i) {
				stream += "'";
				appendEscapedByte(stream, inputValues[i]);
				stream += "' ";
			}
			return;
		}

		template<typename error_class> inline operator error_class() const noexcept {
			return static_cast<error_class>(errorType);
		}

		inline string reportError() const noexcept {
			return errorReport;
		}

		inline operator bool() const noexcept {
			return errorClass != status_classes::unset;
		}

		JSONIFIER_INLINE void clear() noexcept {
			errorClass = status_classes::unset;
			errorReport.clear();
		}

		string errorReport{};
		uint64_t errorType{};
		status_classes errorClass{};
	};

	template<internal::ostream_types ostream_type> inline ostream_type& operator<<(ostream_type& os, const error& errorNew) noexcept {
		string value{ errorNew.reportError() };
		os.write(value.data(), static_cast<int64_t>(value.size()));
		return os;
	}

}
