// How values print: column widths, the header, a row, a BLOB.
//
// Everything here mirrors isql's print_item / process_message_display, down
// to the cases where isql's fixed buffers cut a value short.
#include "session.h"

#include <cmath>
#include <cstdarg>
#include <cstring>

namespace fbq
{
	namespace
	{
		constexpr unsigned CS_BINARY = 1;
		constexpr unsigned CS_UNICODE_FSS = 3;
		constexpr unsigned CS_UTF8 = 4;

		constexpr unsigned NULL_DISP_LEN = 6;
		constexpr unsigned SHORT_LEN = 7;
		constexpr unsigned LONG_LEN = 12;
		constexpr unsigned INT64_LEN = 21;
		constexpr unsigned FLOAT_LEN = 14;
		constexpr unsigned DOUBLE_LEN = 23;
		constexpr unsigned DATETIME_LEN = 25;
		constexpr unsigned TIME_ZONE_LEN = 32;
		constexpr unsigned DATETIME_TZ_LEN = DATETIME_LEN - 1 + 1 + TIME_ZONE_LEN;
		constexpr unsigned TIME_ONLY_LEN = 13;
		constexpr unsigned TIME_TZ_ONLY_LEN = TIME_ONLY_LEN + 1 + TIME_ZONE_LEN;
		constexpr unsigned DATE_ONLY_LEN = 11;
		constexpr unsigned BOOLEAN_LEN = 7;
		constexpr unsigned UNKNOWN_LEN = 20;

		constexpr int NO_BLOBS = -1;
		constexpr int ALL_BLOBS = -2;
		constexpr unsigned MAX_BLOBS = 20;

		const char* const MONTHS[] = {
			"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

		const char* const BLOB_RULE =
			"==============================================================================";

		bool isUnicode(unsigned charSet)
		{
			return charSet == CS_UNICODE_FSS || charSet == CS_UTF8;
		}

		// One UTF-8 character forward, trusting the lead byte (as ICU's
		// U8_NEXT_UNSAFE does).
		void nextUtf8(const char* text, unsigned& i)
		{
			const auto c = static_cast<unsigned char>(text[i++]);

			if (c >= 0x80)
			{
				if (c < 0xe0)
					i += 1;
				else if (c < 0xf0)
					i += 2;
				else
					i += 3;
			}
		}

		unsigned charLength(unsigned charSet, unsigned length, const char* text)
		{
			if (!isUnicode(charSet))
				return length;

			unsigned chars = 0;

			for (unsigned i = 0; i < length; ++chars)
				nextUtf8(text, i);

			return chars;
		}

		// The text padded (or cut) to `width` characters.
		void pad(std::string& out, unsigned charSet, unsigned length, const char* text, unsigned width, bool right)
		{
			if (!isUnicode(charSet))
			{
				if (length > width)
					length = width;

				if (right)
					out.append(width - length, ' ');

				out.append(text, length);

				if (!right)
					out.append(width - length, ' ');

				return;
			}

			unsigned i = 0;

			while (i < length && width > 0)
			{
				nextUtf8(text, i);
				--width;
			}

			if (i > length)
				i = length;

			if (right)
				out.append(width, ' ');

			out.append(text, i);

			if (!right)
				out.append(width, ' ');
		}

		// snprintf into a buffer of isql's size, appended: a value too long
		// for its column is cut exactly where isql cuts it.
		void put(std::string& line, std::size_t bufferSize, const char* format, ...) __attribute__((format(printf, 3, 4)));

		void put(std::string& line, std::size_t bufferSize, const char* format, ...)
		{
			char small[256];
			std::string big;
			char* buffer = small;

			if (bufferSize > sizeof(small))
			{
				big.resize(bufferSize);
				buffer = big.data();
			}

			va_list args;
			va_start(args, format);
			std::vsnprintf(buffer, bufferSize, format, args);
			va_end(args);
			line.append(buffer);
		}

		std::string hex(const unsigned char* data, unsigned length)
		{
			static const char digits[] = "0123456789ABCDEF";
			std::string text;
			text.reserve(2 * static_cast<std::size_t>(length));

			for (unsigned i = 0; i < length; ++i)
			{
				text += digits[data[i] >> 4];
				text += digits[data[i] & 15];
			}

			return text;
		}

		bool isDigit(char c)
		{
			return c >= '0' && c <= '9';
		}

		// A scaled integer, right aligned in `length` characters.
		std::string numeric(long long value, int length, int scale)
		{
			std::string text(static_cast<std::size_t>(length) + 2, '\0');
			char* const buf = text.data();
			const std::size_t bufferSize = static_cast<std::size_t>(length) + 1;

			if (scale >= 0)
			{
				if (scale > 0)
					value *= static_cast<long long>(std::pow(10.0, static_cast<double>(scale)));

				std::snprintf(buf, bufferSize, "%*lld", length, value);
				text.resize(std::strlen(buf));
				return text;
			}

			const bool negative = value < 0;

			// one place less, to leave room for the point
			length--;
			std::snprintf(buf, bufferSize, "%*lld", length, value);

			int from = length - 1;
			int to = length;
			buf[to + 1] = '\0';

			for (; from >= 0 && isDigit(buf[from]) && scale; from--, to--, ++scale)
				buf[to] = buf[from];

			const bool allDigitsUsed = from < 0 || !isDigit(buf[from]);

			// more decimals than digits: 12345 with scale -7 is .0012345
			if (from > 0 && scale)
			{
				do
				{
					buf[to--] = '0';
				} while (++scale != 0);
			}

			buf[to--] = '.';

			if (allDigitsUsed && to >= 0)
			{
				buf[to--] = '0';

				if (negative && to >= 0)
					buf[to--] = '-';
			}

			text.resize(std::strlen(buf));
			return text;
		}

		// The fast paths below produce what the snprintf calls do, for the
		// values that fit their column - which is every value unless the
		// column is narrower than its type.

		// A scaled integer as text: digits, with the point `-scale` digits
		// from the right.  Returns the length; the text ends at buffer + 48.
		unsigned scaledDigits(long long value, int scale, char* buffer, const char*& start)
		{
			char* const end = buffer + 48;
			char* p = end;
			const bool negative = value < 0;
			auto magnitude = negative ? 0ULL - static_cast<unsigned long long>(value) : static_cast<unsigned long long>(value);
			int decimals = -scale;

			do
			{
				*--p = static_cast<char>('0' + magnitude % 10);
				magnitude /= 10;

				if (--decimals == 0)
				{
					*--p = '.';

					if (!magnitude)
						*--p = '0';
				}
			} while (magnitude);

			if (decimals > 0)
			{
				while (decimals-- > 0)
					*--p = '0';

				*--p = '.';
				*--p = '0';
			}

			if (negative)
				*--p = '-';

			start = p;
			return static_cast<unsigned>(end - p);
		}

		void twoDigits(char* p, unsigned value)
		{
			p[0] = static_cast<char>('0' + value / 10 % 10);
			p[1] = static_cast<char>('0' + value % 10);
		}

		void fourDigits(char* p, unsigned value)
		{
			twoDigits(p, value / 100);
			twoDigits(p + 2, value % 100);
		}

		// Firebird's date: days since 1858-11-17.
		bool decodeDate(int date, unsigned& year, unsigned& month, unsigned& day)
		{
			// outside 0001-01-01 .. 9999-12-31 the library decides
			if (date < -678575 || date > 2973483)
				return false;

			long nday = static_cast<long>(date) + 678882;
			const long century = (4 * nday - 1) / 146097;
			nday = 4 * nday - 1 - 146097 * century;
			long d = nday / 4;
			nday = (4 * d + 3) / 1461;
			d = 4 * d + 3 - 1461 * nday;
			d = (d + 4) / 4;
			long m = (5 * d - 3) / 153;
			d = 5 * d - 3 - 153 * m;
			d = (d + 5) / 5;
			long y = 100 * century + nday;

			if (m < 10)
				m += 3;
			else
			{
				m -= 9;
				y += 1;
			}

			year = static_cast<unsigned>(y);
			month = static_cast<unsigned>(m);
			day = static_cast<unsigned>(d);
			return true;
		}

		// yyyy-mm-dd, 10 characters
		void writeDate(char* p, unsigned year, unsigned month, unsigned day)
		{
			fourDigits(p, year);
			p[4] = '-';
			twoDigits(p + 5, month);
			p[7] = '-';
			twoDigits(p + 8, day);
		}

		// hh:mm:ss.ffff, 13 characters; false for a value that is no time of day
		bool writeTime(char* p, unsigned time)
		{
			if (time >= 24u * 3600u * 10000u)
				return false;

			const unsigned fractions = time % 10000;
			const unsigned seconds = time / 10000;
			twoDigits(p, seconds / 3600);
			p[2] = ':';
			twoDigits(p + 3, seconds / 60 % 60);
			p[5] = ':';
			twoDigits(p + 6, seconds % 60);
			p[8] = '.';
			fourDigits(p + 9, fractions);
			return true;
		}

		// text of `size` characters in a column `width` wide, with the
		// separator; in list mode the text alone is the line
		void aligned(std::string& line, const char* text, unsigned size, unsigned width, bool right)
		{
			if (right)
				line.append(width - size, ' ');

			line.append(text, size);

			if (!right)
				line.append(width - size, ' ');

			line += ' ';
		}

		const char* special(double value)
		{
			if (std::isnan(value))
				return "NaN";

			if (std::isinf(value))
				return value < 0 ? "-Infinity" : "Infinity";

			return nullptr;
		}
	}  // namespace

	unsigned textCharLength(unsigned charSet, unsigned length, const char* text)
	{
		return charLength(charSet, length, text);
	}

	void textPad(std::string& out, unsigned charSet, unsigned length, const char* text, unsigned width, bool right)
	{
		pad(out, charSet, length, text, width, right);
	}

	// The print width of every column.
	void Session::computeWidths(std::vector<Column>& columns)
	{
		for (auto& column : columns)
		{
			unsigned width = column.length;
			unsigned nameLength =
				charLength(attCharset, static_cast<unsigned>(column.alias.length()), column.alias.c_str());

			// never narrower than <null>
			if (nameLength < NULL_DISP_LEN)
				nameLength = NULL_DISP_LEN;

			switch (column.type)
			{
				case SQL_BLOB:
				case SQL_ARRAY:
					width = 17;
					break;
				case SQL_TIMESTAMP:
					width = (timeDisplay || sqlDialect > 1) ? DATETIME_LEN : DATE_ONLY_LEN;
					break;
				case SQL_TIMESTAMP_TZ:
				case SQL_TIMESTAMP_TZ_EX:
					width = DATETIME_TZ_LEN;
					break;
				case SQL_TYPE_TIME:
					width = TIME_ONLY_LEN;
					break;
				case SQL_TIME_TZ:
				case SQL_TIME_TZ_EX:
					width = TIME_TZ_ONLY_LEN;
					break;
				case SQL_TYPE_DATE:
					width = DATE_ONLY_LEN;
					break;
				case SQL_FLOAT:
					width = FLOAT_LEN;
					break;
				case SQL_DOUBLE:
					width = DOUBLE_LEN;
					break;
				case SQL_DEC16:
					width = fb::IDecFloat16::STRING_SIZE - 1;
					break;
				case SQL_INT128:
					width = fb::IInt128::STRING_SIZE - 1;
					break;
				case SQL_DEC34:
					width = fb::IDecFloat34::STRING_SIZE - 1;
					break;
				case SQL_TEXT:
				case SQL_VARYING:
					// OCTETS prints in hex
					if (column.charSet == CS_BINARY)
						width = 2 * column.length;
					else if (column.charSet == CS_UNICODE_FSS)
						width /= 3;
					else if (column.charSet == CS_UTF8)
						width /= 4;
					break;
				case SQL_SHORT:
					width = SHORT_LEN;
					break;
				case SQL_LONG:
					width = LONG_LEN;
					break;
				case SQL_INT64:
					width = INT64_LEN;
					break;
				case SQL_BOOLEAN:
					width = BOOLEAN_LEN;
					break;
				default:
					width = UNKNOWN_LEN;
					break;
			}

			// a db_key arrives as text and prints in hex
			if (column.isDbKey)
				width = 2 * column.length;

			if (width < nameLength)
				width = nameLength;

			column.width = width;

			// SET WIDTH applies to text only
			if (column.type == SQL_TEXT || column.type == SQL_VARYING)
			{
				for (const auto& [name, size] : widths)
				{
					if (name == column.alias)
					{
						column.width = size;
						break;
					}
				}
			}
		}
	}

	void Session::makeHeader(const std::vector<Column>& columns, std::string& header, std::string& underline)
	{
		header.clear();
		underline.clear();

		for (const auto& column : columns)
		{
			const auto aliasLength = static_cast<unsigned>(column.alias.length());

			// names of text columns to the left, of the others to the right
			pad(header, attCharset, aliasLength, column.alias.c_str(), column.width,
				column.type != SQL_TEXT && column.type != SQL_VARYING);
			header += ' ';

			const unsigned limit = std::max(charLength(attCharset, aliasLength, column.alias.c_str()), column.width);
			underline.append(limit, '=');
			underline += ' ';
		}
	}

	Session::State Session::printLine(const std::vector<Column>& columns, const unsigned char* buffer, std::string& line)
	{
		const Column* blobs[MAX_BLOBS];
		unsigned blobCount = 0;

		line.clear();

		for (const auto& column : columns)
		{
			// the blobs are printed after the line
			if (printItem(line, column, buffer) == SQL_BLOB && blobCount < MAX_BLOBS)
				blobs[blobCount++] = &column;
		}

		if (list)
		{
			out("\n");
			return CONT;
		}

		line += '\n';
		out(line);

		if (blobDisplay == NO_BLOBS)
			blobCount = 0;
		else if (blobCount >= MAX_BLOBS)
			outf("Printing only the first %u blobs.\n", MAX_BLOBS);

		for (unsigned i = 0; i < blobCount; ++i)
		{
			const auto& column = *blobs[i];
			short nullFlag;
			std::memcpy(&nullFlag, buffer + column.nullOffset, sizeof(nullFlag));

			if (!column.nullable || nullFlag == 0)
			{
				outf("%s\n%s:  \n", BLOB_RULE, column.alias.c_str());

				if (printBlob(column, reinterpret_cast<const ISC_QUAD*>(buffer + column.offset), blobDisplay) != CONT)
					return ERR;

				outf("\n%s\n", BLOB_RULE);
			}
		}

		return CONT;
	}

	// One value: appended to the line, or printed at once in list mode.
	unsigned Session::printItem(std::string& line, const Column& column, const unsigned char* buffer)
	{
		const unsigned length = column.width;
		const std::size_t bufferSize = static_cast<std::size_t>(length) + 2;
		const int width = static_cast<int>(length);
		const unsigned char* const data = buffer + column.offset;
		unsigned type = column.type;
		char d[128];

		if (list)
			outf("%-31s ", column.alias.c_str());

		short nullFlag;
		std::memcpy(&nullFlag, buffer + column.nullOffset, sizeof(nullFlag));

		if (column.nullable && nullFlag < 0)
		{
			if (list)
				out("<null>\n");

			if (list)
				return type;

			const bool left = type == SQL_TEXT || type == SQL_VARYING || type == SQL_BOOLEAN;

			if (length >= 6)
				aligned(line, "<null>", 6, length, !left);
			else if (left)
				put(line, bufferSize, "%-*.*s ", width, width, "<null>");
			else
				put(line, bufferSize, "%*.*s ", width, width, "<null>");

			return type;
		}

		if (column.isDbKey)
		{
			const auto text = hex(data, column.length);

			if (list)
			{
				out(text);
				out("\n");
			}
			else
			{
				line += text;
				line += ' ';
			}

			return type;
		}

		switch (type)
		{
			case SQL_ARRAY:
			case SQL_BLOB:
			{
				ISC_QUAD id;
				std::memcpy(&id, data, sizeof(id));
				char blobId[30];
				std::snprintf(blobId, sizeof(blobId), "%x:%x", static_cast<unsigned>(id.gds_quad_high),
					static_cast<unsigned>(id.gds_quad_low));
				put(line, bufferSize, "%*s ", std::max(17, width), blobId);

				if (list && type == SQL_BLOB)
				{
					outf("%s\n", blobId);
					type = static_cast<unsigned>(printBlob(column, reinterpret_cast<const ISC_QUAD*>(data), blobDisplay));
					out("\n");
				}
				break;
			}

			case SQL_SHORT:
			case SQL_LONG:
			case SQL_INT64:
			{
				long long value;

				if (type == SQL_SHORT)
				{
					short v;
					std::memcpy(&v, data, sizeof(v));
					value = v;
				}
				else if (type == SQL_LONG)
				{
					int v;
					std::memcpy(&v, data, sizeof(v));
					value = v;
				}
				else
					std::memcpy(&value, data, sizeof(value));

				if (column.scale <= 0 && column.scale >= -18)
				{
					char digits[48];
					const char* start;
					const unsigned size = scaledDigits(value, column.scale, digits, start);

					if (size <= length)
					{
						if (list)
						{
							out(std::string_view{start, size});
							out("\n");
						}
						else
							aligned(line, start, size, length, true);

						break;
					}
				}

				const auto text = numeric(value, width, column.scale);

				if (list)
				{
					const auto first = text.find_first_not_of(" \t\r\n");
					out(first == std::string::npos ? std::string_view{} : std::string_view{text}.substr(first));
					out("\n");
				}

				put(line, bufferSize, "%s ", text.c_str());
				break;
			}

			case SQL_FLOAT:
			{
				float f;
				std::memcpy(&f, data, sizeof(f));
				const double value = f;

				if (const char* text = special(value))
				{
					if (list)
						outf("%s\n", text);

					put(line, bufferSize, "%*.*s ", width, width, text);
					break;
				}

				put(line, bufferSize, "% #*.*g ", width, std::min(8, width - 6), value);

				if (list)
					outf("%.*g\n", static_cast<int>(FLOAT_LEN) - 6, value);
				break;
			}

			case SQL_DOUBLE:
			{
				double value;
				std::memcpy(&value, data, sizeof(value));

				if (const char* text = special(value))
				{
					if (list)
						outf("%s\n", text);

					put(line, bufferSize, "%*.*s ", width, width, text);
					break;
				}

				// A numeric/decimal double must not overflow its width;
				// no log of 0.
				unsigned rounded = 0;

				if (column.scale &&
					(!value ||
						(rounded = static_cast<unsigned>(std::ceil(std::fabs(std::log10(std::fabs(value)))))) <
							length - 10))
				{
					unsigned precision = 0;

					if (value > 1)
						precision = length - rounded - 1;
					else if (value >= 0)
						precision = length - 2;
					else if (value >= -1)
						precision = length - 3;
					else
						precision = length - rounded - 2;

					if (column.scale < 0 && precision > static_cast<unsigned>(-column.scale))
						precision = static_cast<unsigned>(-column.scale);

					put(line, bufferSize, "%*.*f ", width, static_cast<int>(precision), value);

					if (list)
						outf("%.*f\n", static_cast<int>(precision), value);
				}
				else
				{
					put(line, bufferSize, "% #*.*g ", width, std::min(16, width - 7), value);

					if (list)
						outf("%#.*g\n", static_cast<int>(DOUBLE_LEN) - 7, value);
				}
				break;
			}

			case SQL_DEC16:
			{
				char text[fb::IDecFloat16::STRING_SIZE];
				FB_DEC16 value;
				std::memcpy(&value, data, sizeof(value));
				lib.decFloat16->toString(&status, &value, sizeof(text), text);

				if (errmsg())
					std::strcpy(text, "Conversion error");

				const int size = sizeof(text) - 1;

				if (list)
					outf("%*.*s\n", size, size, text);
				else
					put(line, bufferSize, "%*.*s ", size, size, text);
				break;
			}

			case SQL_DEC34:
			{
				char text[fb::IDecFloat34::STRING_SIZE];
				FB_DEC34 value;
				std::memcpy(&value, data, sizeof(value));
				lib.decFloat34->toString(&status, &value, sizeof(text), text);

				if (errmsg())
					std::strcpy(text, "Conversion error");

				const int size = sizeof(text) - 1;

				if (list)
					outf("%*.*s\n", size, size, text);
				else
					put(line, bufferSize, "%*.*s ", size, size, text);
				break;
			}

			case SQL_INT128:
			{
				char text[fb::IInt128::STRING_SIZE];
				FB_I128 value;
				std::memcpy(&value, data, sizeof(value));
				lib.int128->toString(&status, &value, column.scale, sizeof(text), text);

				if (errmsg())
					std::strcpy(text, "Conversion error");

				const int size = sizeof(text) - 1;

				if (list)
					outf("%*.*s\n", size, size, text);
				else
					put(line, bufferSize, "%*.*s ", size, size, text);
				break;
			}

			case SQL_TEXT:
			case SQL_VARYING:
			{
				const char* text = reinterpret_cast<const char*>(data);
				unsigned textLength = column.length;

				if (type == SQL_VARYING)
				{
					unsigned short varyLength;
					std::memcpy(&varyLength, data, sizeof(varyLength));
					textLength = varyLength;
					text += sizeof(varyLength);
				}

				if (column.charSet == CS_BINARY)
				{
					const auto hexText = hex(reinterpret_cast<const unsigned char*>(text), textLength);

					if (list)
					{
						if (type == SQL_TEXT)
							outf("%-*s\n", static_cast<int>(column.length), hexText.c_str());
						else
							outf("%s\n", hexText.c_str());
					}
					else if (type == SQL_TEXT)
						put(line, bufferSize, "%-*s ", width, hexText.c_str());
					else
					{
						put(line, bufferSize, "%-*.*s ", width,
							static_cast<int>(std::min<std::size_t>(length, hexText.length())), hexText.c_str());
					}
				}
				else if (list)
				{
					// printf("%-*.*s"): up to the first NUL, padded to the length
					const auto printed = static_cast<unsigned>(::strnlen(text, textLength));
					out(std::string_view{text, printed});

					if (printed < textLength)
						out(std::string(textLength - printed, ' '));

					out("\n");
				}
				else
				{
					if (type == SQL_TEXT)
						textLength = static_cast<unsigned>(::strnlen(text, textLength));

					const auto start = line.size();
					pad(line, column.charSet, textLength, text, length, false);

					// a NUL inside the value ends the line's text there
					const auto nul = line.find('\0', start);

					if (nul != std::string::npos)
						line.resize(nul);

					line += ' ';
				}
				break;
			}

			case SQL_TIMESTAMP:
			{
				ISC_TIMESTAMP value;
				std::memcpy(&value, data, sizeof(value));
				unsigned year, month, day, hours, minutes, seconds, fractions;

				if (sqlDialect > 1 && length >= 24 && decodeDate(value.timestamp_date, year, month, day) &&
					writeTime(d + 11, value.timestamp_time))
				{
					writeDate(d, year, month, day);
					d[10] = ' ';

					if (list)
					{
						out(std::string_view{d, 24});
						out("\n");
					}
					else
						aligned(line, d, 24, length, false);

					break;
				}

				lib.util->decodeDate(value.timestamp_date, &year, &month, &day);
				lib.util->decodeTime(value.timestamp_time, &hours, &minutes, &seconds, &fractions);

				if (sqlDialect > 1)
				{
					std::snprintf(d, sizeof(d), "%4.4d-%2.2d-%2.2d %2.2d:%2.2d:%2.2d.%4.4u", year, month, day, hours,
						minutes, seconds, fractions);
				}
				else if (timeDisplay)
				{
					std::snprintf(d, sizeof(d), "%2.2d-%s-%4.4d %2.2d:%2.2d:%2.2d.%4.4u", day,
						MONTHS[(month - 1) % 12], year, hours, minutes, seconds, fractions);
				}
				else
					std::snprintf(d, sizeof(d), "%2.2d-%s-%4.4d", day, MONTHS[(month - 1) % 12], year);

				put(line, bufferSize, "%-*.*s ", width, width, d);

				if (list)
					outf("%s\n", d);
				break;
			}

			case SQL_TIMESTAMP_TZ:
			case SQL_TIMESTAMP_TZ_EX:
			{
				unsigned year, month, day, hours, minutes, seconds, fractions;
				char zone[TIME_ZONE_LEN + 1];

				if (type == SQL_TIMESTAMP_TZ)
				{
					ISC_TIMESTAMP_TZ value;
					std::memcpy(&value, data, sizeof(value));
					lib.util->decodeTimeStampTz(&status, &value, &year, &month, &day, &hours, &minutes, &seconds,
						&fractions, sizeof(zone), zone);
				}
				else
				{
					ISC_TIMESTAMP_TZ_EX value;
					std::memcpy(&value, data, sizeof(value));
					lib.util->decodeTimeStampTzEx(&status, &value, &year, &month, &day, &hours, &minutes, &seconds,
						&fractions, sizeof(zone), zone);
				}

				if (errmsg())
					return ERR;

				std::snprintf(d, sizeof(d), "%4.4d-%2.2d-%2.2d %2.2d:%2.2d:%2.2d.%4.4d %s", year, month, day, hours,
					minutes, seconds, fractions, zone);
				put(line, bufferSize, "%-*.*s ", width, width, d);

				if (list)
					outf("%s\n", d);
				break;
			}

			case SQL_TYPE_TIME:
			{
				ISC_TIME value;
				std::memcpy(&value, data, sizeof(value));
				unsigned hours, minutes, seconds, fractions;

				if (length >= 13 && writeTime(d, value))
				{
					if (list)
					{
						out(std::string_view{d, 13});
						out("\n");
					}
					else
						aligned(line, d, 13, length, false);

					break;
				}

				lib.util->decodeTime(value, &hours, &minutes, &seconds, &fractions);
				std::snprintf(d, sizeof(d), "%2.2d:%2.2d:%2.2d.%4.4u", hours, minutes, seconds, fractions);
				put(line, bufferSize, "%-*.*s ", width, width, d);

				if (list)
					outf("%s\n", d);
				break;
			}

			case SQL_TIME_TZ:
			case SQL_TIME_TZ_EX:
			{
				unsigned hours, minutes, seconds, fractions;
				char zone[TIME_ZONE_LEN + 1];

				if (type == SQL_TIME_TZ)
				{
					ISC_TIME_TZ value;
					std::memcpy(&value, data, sizeof(value));
					lib.util->decodeTimeTz(
						&status, &value, &hours, &minutes, &seconds, &fractions, sizeof(zone), zone);
				}
				else
				{
					ISC_TIME_TZ_EX value;
					std::memcpy(&value, data, sizeof(value));
					lib.util->decodeTimeTzEx(
						&status, &value, &hours, &minutes, &seconds, &fractions, sizeof(zone), zone);
				}

				if (errmsg())
					return ERR;

				std::snprintf(d, sizeof(d), "%2.2d:%2.2d:%2.2d.%4.4d %s", hours, minutes, seconds, fractions, zone);
				put(line, bufferSize, "%-*.*s ", width, width, d);

				if (list)
					outf("%s\n", d);
				break;
			}

			case SQL_TYPE_DATE:
			{
				ISC_DATE value;
				std::memcpy(&value, data, sizeof(value));
				unsigned year, month, day;

				if (length >= 10 && decodeDate(value, year, month, day))
				{
					writeDate(d, year, month, day);

					if (list)
					{
						out(std::string_view{d, 10});
						out("\n");
					}
					else
						aligned(line, d, 10, length, false);

					break;
				}

				lib.util->decodeDate(value, &year, &month, &day);
				std::snprintf(d, sizeof(d), "%4.4d-%2.2d-%2.2d", year, month, day);
				put(line, bufferSize, "%-*.*s ", width, width, d);

				if (list)
					outf("%s\n", d);
				break;
			}

			case SQL_BOOLEAN:
				std::strcpy(d, *data ? "<true>" : "<false>");

				if (list)
					outf("%s\n", d);
				else if (length >= 7)
					aligned(line, d, static_cast<unsigned>(std::strlen(d)), length, false);
				else
					put(line, bufferSize, "%-*.*s ", width, width, d);
				break;

			default:
				std::snprintf(d, sizeof(d), "Unknown type: %d", type);
				put(line, bufferSize, "%-*s ", width, d);

				if (list)
					outf("%s\n", d);
				break;
		}

		return type;
	}

	// The contents of a BLOB, when SET BLOBDISPLAY selects its subtype.
	Session::State Session::printBlob(const Column& column, const ISC_QUAD* blobId, int subType,
		fb::ITransaction* transaction)
	{
		ISC_QUAD id;
		std::memcpy(&id, blobId, sizeof(id));

		if (id.gds_quad_high == 0 && id.gds_quad_low == 0)
			return CONT;

		if (column.subType != subType && subType != ALL_BLOBS)
		{
			outf("BLOB display set to subtype %d. This BLOB: subtype = %d", subType, column.subType);
			return CONT;
		}

		// BLR, ACL and the other system subtypes come as text from a filter.
		unsigned char bpb[] = {isc_bpb_version1, isc_bpb_source_type, 1, 0, isc_bpb_target_type, 1, isc_blob_text};
		const bool filtered = column.subType > isc_blob_text && column.subType < isc_blob_max_predefined_subtype;
		bpb[3] = static_cast<unsigned char>(column.subType);

		fb::IBlob* blob =
			db->openBlob(&status, transaction ? transaction : userTransaction, &id, filtered ? sizeof(bpb) : 0,
				filtered ? bpb : nullptr);

		if (errmsg())
			return ERR;

		char segment[512];

		while (true)
		{
			unsigned length = 0;
			const int rc = blob->getSegment(&status, sizeof(segment) - 1, segment, &length);

			if (rc == fb::IStatus::RESULT_NO_DATA || rc == fb::IStatus::RESULT_ERROR)
				break;

			segment[length] = 0;

			if (filtered)
			{
				for (char* b = segment + length - 1; b >= segment;)
				{
					if (*b == '\n' || *b == '\t' || *b == ' ')
						*b-- = 0;
					else
						break;
				}

				outf("        \t%s\n", segment);
			}
			else
				out(std::string_view{segment, std::strlen(segment)});
		}

		if (failed())
		{
			errmsg();
			blob->close(&status);
			return ERR;
		}

		blob->close(&status);
		return CONT;
	}
}  // namespace fbq
