// Reading the system tables: what SHOW and the metadata extract share.
#include "meta.h"

#include <cstdarg>
#include <cstring>

namespace fbq
{
	namespace
	{
		bool (*keywordCheck)(const char*) = nullptr;

		// The blob filter isql asks for: metadata text, from the metadata
		// character set (UTF8) to the connection's.
		const unsigned char METADATA_TEXT_BPB[] = {isc_bpb_version1, isc_bpb_source_type, 1, isc_blob_text,
			isc_bpb_target_type, 1, isc_blob_text, isc_bpb_source_interp, 1, 4, isc_bpb_target_interp, 1, 127};

		struct ColumnType
		{
			int type;
			const char* name;
		};

		const ColumnType COLUMN_TYPES[] = {
			{blr_short, "SMALLINT"},
			{blr_long, "INTEGER"},
			{blr_quad, "QUAD"},
			{blr_float, "FLOAT"},
			{blr_text, "CHAR"},
			{blr_double, "DOUBLE PRECISION"},
			{blr_varying, "VARCHAR"},
			{blr_cstring, "CSTRING"},
			{blr_blob_id, "BLOB_ID"},
			{blr_blob, "BLOB"},
			{blr_sql_time, "TIME"},
			{blr_sql_date, "DATE"},
			{blr_timestamp, "TIMESTAMP"},
			{blr_int64, "BIGINT"},
			{blr_bool, "BOOLEAN"},
			{blr_dec64, "DECFLOAT(16)"},
			{blr_dec128, "DECFLOAT(34)"},
			{blr_int128, "INT128"},
			{blr_sql_time_tz, "TIME WITH TIME ZONE"},
			{blr_timestamp_tz, "TIMESTAMP WITH TIME ZONE"},
			{blr_ex_time_tz, "TIME WITH TIME ZONE"},
			{blr_ex_timestamp_tz, "TIMESTAMP WITH TIME ZONE"},
		};

		const char* const INTEGRAL_SUB_TYPES[] = {"UNKNOWN", "NUMERIC", "DECIMAL"};

		enum
		{
			priv_UNKNOWN = 1,
			priv_SELECT = 2,
			priv_INSERT = 4,
			priv_UPDATE = 8,
			priv_DELETE = 16,
			priv_EXECUTE = 32,
			priv_REFERENCES = 64,
			priv_CREATE = 128,
			priv_ALTER = 256,
			priv_DROP = 512,
			RELATION_PRIV_ALL = priv_SELECT | priv_INSERT | priv_UPDATE | priv_DELETE | priv_REFERENCES
		};

		struct Privilege
		{
			unsigned flag;
			const char* name;
		};

		const Privilege PRIVILEGES[] = {
			{priv_DELETE, "DELETE"},
			{priv_EXECUTE, "EXECUTE"},
			{priv_INSERT, "INSERT"},
			{priv_SELECT, "SELECT"},
			{priv_UPDATE, "UPDATE"},
			{priv_REFERENCES, "REFERENCES"},
			{priv_CREATE, "CREATE"},
			{priv_ALTER, "ALTER"},
			{priv_DROP, "DROP"},
		};

		std::string privilegeString(unsigned flags, bool useAny)
		{
			if (flags == RELATION_PRIV_ALL)
				return "ALL";

			std::string text;

			for (const auto& privilege : PRIVILEGES)
			{
				if (flags & privilege.flag)
				{
					if (!text.empty())
						text += ", ";

					text += privilege.name;

					if (useAny && (privilege.flag == priv_ALTER || privilege.flag == priv_DROP))
						text += " ANY";
				}
			}

			return text;
		}

		unsigned privilegeCode(char privilege)
		{
			switch (privilege)
			{
				case 'S':
					return priv_SELECT;
				case 'I':
					return priv_INSERT;
				case 'U':
					return priv_UPDATE;
				case 'D':
					return priv_DELETE;
				case 'R':
					return priv_REFERENCES;
				case 'X':
				case 'G':
					return 0;
				default:
					return priv_UNKNOWN;
			}
		}

		bool isDdlObject(int type)
		{
			switch (type)
			{
				case obj_relations:
				case obj_views:
				case obj_procedures:
				case obj_functions:
				case obj_packages:
				case obj_generators:
				case obj_domains:
				case obj_exceptions:
				case obj_charsets:
				case obj_collations:
				case obj_database:
				case obj_filters:
				case obj_roles:
				case obj_jobs:
				case obj_tablespaces:
				case obj_schemas:
					return true;
				default:
					return false;
			}
		}

		const char* ddlSecurityName(int type)
		{
			switch (type)
			{
				case obj_database:
					return "SQL$DATABASE";
				case obj_relations:
					return "SQL$TABLES";
				case obj_views:
					return "SQL$VIEWS";
				case obj_procedures:
					return "SQL$PROCEDURES";
				case obj_functions:
					return "SQL$FUNCTIONS";
				case obj_packages:
					return "SQL$PACKAGES";
				case obj_generators:
					return "SQL$GENERATORS";
				case obj_filters:
					return "SQL$FILTERS";
				case obj_domains:
					return "SQL$DOMAINS";
				case obj_exceptions:
					return "SQL$EXCEPTIONS";
				case obj_roles:
					return "SQL$ROLES";
				case obj_charsets:
					return "SQL$CHARSETS";
				case obj_collations:
					return "SQL$COLLATIONS";
				case obj_jobs:
					return "SQL$JOBS";
				case obj_tablespaces:
					return "SQL$TABLESPACES";
				case obj_schemas:
					return "SQL$SCHEMAS";
				default:
					return "";
			}
		}

		const char* ddlObjectName(int type)
		{
			switch (type)
			{
				case obj_database:
					return "DATABASE";
				case obj_relations:
					return "TABLE";
				case obj_packages:
					return "PACKAGE";
				case obj_procedures:
					return "PROCEDURE";
				case obj_functions:
					return "FUNCTION";
				case obj_charsets:
					return "CHARACTER SET";
				case obj_collations:
					return "COLLATION";
				case obj_domains:
					return "DOMAIN";
				case obj_exceptions:
					return "EXCEPTION";
				case obj_generators:
					return "GENERATOR";
				case obj_views:
					return "VIEW";
				case obj_roles:
					return "ROLE";
				case obj_filters:
					return "FILTER";
				case obj_jobs:
					return "JOB";
				case obj_tablespaces:
					return "TABLESPACE";
				case obj_schemas:
					return "SCHEMA";
				default:
					return "<unknown object type>";
			}
		}

		long long portableInteger(const unsigned char* p, unsigned length)
		{
			unsigned long long value = 0;

			for (unsigned i = 0; i < length && i < 8; ++i)
				value |= static_cast<unsigned long long>(p[i]) << (8 * i);

			// sign of the last byte, as isc_portable_integer does
			if (length && length < 8 && (p[length - 1] & 0x80))
				value |= ~0ULL << (8 * length);

			return static_cast<long long>(value);
		}

		const char* const SHORT_MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
			"Nov", "Dec"};

		// isql's ISQL_statement_ends_in_comment
		bool endsInLineComment(const std::string& text)
		{
			const char* statement = text.c_str();
			const char* const statementStart = statement;
			const char* commentStart = nullptr;
			const char* commentEnd = nullptr;
			char altQuoteChar = '\0';

			enum
			{
				normal,
				in_single_line_comment,
				in_block_comment,
				in_single_quoted_string,
				in_double_quoted_string
			} state = normal;

			while (const char c = *statement++)
			{
				const char lastChar = statement - 1 == statementStart ? '\0' : statement[-2];

				switch (c)
				{
					case '\n':
						if (state == in_single_line_comment)
							state = normal;
						break;

					case '-':
						if (state == normal && lastChar == '-')
							state = in_single_line_comment;
						break;

					case '*':
						if (state == normal && lastChar == '/' && (!commentEnd || statement - commentEnd > 3))
						{
							state = in_block_comment;
							commentStart = statement - 2;
						}
						break;

					case '/':
						if (state == in_block_comment && lastChar == '*' && statement - commentStart > 3)
						{
							state = normal;
							commentEnd = statement - 2;
						}
						break;

					case '\'':
						switch (state)
						{
							case normal:
								if (lastChar == 'q' || lastChar == 'Q')
								{
									if (!(altQuoteChar = *statement++))
										return false;

									switch (altQuoteChar)
									{
										case '{':
											altQuoteChar = '}';
											break;
										case '(':
											altQuoteChar = ')';
											break;
										case '[':
											altQuoteChar = ']';
											break;
										case '<':
											altQuoteChar = '>';
											break;
									}
								}
								else
									altQuoteChar = '\0';

								state = in_single_quoted_string;
								break;

							case in_single_quoted_string:
								if (!altQuoteChar || lastChar == altQuoteChar)
									state = normal;
								break;

							default:
								break;
						}
						break;

					case '"':
						switch (state)
						{
							case normal:
								state = in_double_quoted_string;
								break;
							case in_double_quoted_string:
								state = normal;
								break;
							default:
								break;
						}
						break;

					default:
						break;
				}
			}

			return state == in_single_line_comment;
		}

		bool isSpace(char c)
		{
			return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
		}
	}  // namespace

	const char* const OBJECT_TYPES[20] = {"Table", "View", "Trigger", "Computed column", "Validation", "Procedure",
		"Expression index", "Exception", "User", "Domain", "Index", "Count [error if used]", "User group", "SQL role",
		"Generator", "User defined function", "Blob filter", "Collation", "Package", "Package body"};

	const char* const BLOB_SUB_TYPES[9] = {"BINARY", "TEXT", "BLR", "ACL", "RANGES", "SUMMARY", "FORMAT",
		"TRANSACTION_DESCRIPTION", "EXTERNAL_FILE_DESCRIPTION"};

	void setKeywordCheck(bool (*check)(const char*))
	{
		keywordCheck = check;
	}

	// How isql writes a metadata name: quoted unless it is a plain upper-case
	// identifier that is no reserved word.
	std::string nameToString(const std::string& name)
	{
		if (name.empty())
			return {};

		bool needQuotes = name[0] < 'A' || name[0] > 'Z';

		for (const char c : name)
		{
			if ((c < 'A' || c > 'Z') && (c < '0' || c > '9') && c != '_' && c != '$')
				needQuotes = true;
		}

		if (!needQuotes && !(keywordCheck && keywordCheck(name.c_str())))
			return name;

		std::string quoted = "\"";

		for (const char c : name)
		{
			if (c == '"')
				quoted += c;

			quoted += c;
		}

		return quoted + "\"";
	}

	std::string nameToString(const QName& name)
	{
		auto text = nameToString(name.schema);

		if (!name.package.empty())
		{
			if (!text.empty())
				text += ".";

			text += nameToString(name.package);
		}

		if (!name.object.empty())
		{
			if (!text.empty())
				text += ".";

			text += nameToString(name.object);
		}

		return text;
	}

	std::string lit(std::string_view text)
	{
		std::string quoted = "'";

		for (const char c : text)
		{
			if (c == '\'')
				quoted += c;

			quoted += c;
		}

		return quoted + "'";
	}

	std::string eqv(std::string_view column, std::string_view value)
	{
		std::string text{column};

		if (value.empty())
			return text + " is null";

		return text + " = " + lit(value);
	}

	bool implicitName(std::string_view name, std::string_view prefix)
	{
		if (name.substr(0, prefix.size()) != prefix)
			return false;

		auto i = prefix.size();

		while (i < name.size() && name[i] >= '0' && name[i] <= '9')
			++i;

		if (i == prefix.size())
			return false;

		while (i < name.size() && name[i] == ' ')
			++i;

		return i == name.size();
	}

	std::string notImplicitDomain(std::string_view column)
	{
		return std::string{column} + " not similar to 'RDB$[0-9]+ *'";
	}

	const char* columnTypeName(int blrType)
	{
		for (const auto& type : COLUMN_TYPES)
		{
			if (type.type == blrType)
				return type.name;
		}

		return nullptr;
	}

	bool MetaQuery::check()
	{
		if (!quiet)
			return session.errmsg();

		const bool failed = session.failed();
		session.status.init();
		return failed;
	}

	MetaQuery::MetaQuery(Session& session, const std::string& sql, bool quiet)
		: session{session},
		  quiet{quiet}
	{
		auto& status = session.status;

		if (!session.frontendTransaction())
		{
			error = true;
			return;
		}

		cursor = session.db->openCursor(&status, session.feTransaction, static_cast<unsigned>(sql.length()),
			sql.c_str(), 3, nullptr, nullptr, nullptr, nullptr, 0);

		if (check())
		{
			cursor = nullptr;
			error = true;
			return;
		}

		fb::IMessageMetadata* const metadata = cursor->getMetadata(&status);

		if (check())
		{
			error = true;
			return;
		}

		const unsigned count = metadata->getCount(&status);
		fields.resize(count);

		for (unsigned i = 0; i < count; ++i)
		{
			fields[i].type = metadata->getType(&status, i);
			fields[i].length = metadata->getLength(&status, i);
			fields[i].offset = metadata->getOffset(&status, i);
			fields[i].nullOffset = metadata->getNullOffset(&status, i);
		}

		row.resize(metadata->getMessageLength(&status));
		metadata->release();
		status.init();
	}

	MetaQuery::~MetaQuery()
	{
		if (cursor)
		{
			cursor->close(&session.status);

			if (session.failed())
				cursor->release();

			session.status.init();
		}
	}

	bool MetaQuery::fetch()
	{
		if (!cursor || error)
			return false;

		const int rc = cursor->fetchNext(&session.status, row.data());

		if (rc == fb::IStatus::RESULT_OK)
			return true;

		if (check())
			error = true;

		return false;
	}

	bool MetaQuery::null(unsigned index) const
	{
		short flag;
		std::memcpy(&flag, row.data() + fields[index].nullOffset, sizeof(flag));
		return flag != 0;
	}

	std::string MetaQuery::padded(unsigned index) const
	{
		if (null(index))
			return {};

		const auto& field = fields[index];
		const unsigned char* const data = row.data() + field.offset;

		switch (field.type)
		{
			case SQL_TEXT:
				return std::string(reinterpret_cast<const char*>(data), field.length);

			case SQL_VARYING:
			{
				unsigned short length;
				std::memcpy(&length, data, sizeof(length));
				return std::string(reinterpret_cast<const char*>(data + 2), length);
			}

			default:
				return std::to_string(num(index));
		}
	}

	std::string MetaQuery::text(unsigned index) const
	{
		auto value = padded(index);

		if (fields[index].type == SQL_TEXT)
		{
			while (!value.empty() && value.back() == ' ')
				value.pop_back();
		}

		// isql holds every text in a C string
		if (const auto zero = value.find('\0'); zero != std::string::npos)
			value.resize(zero);

		return value;
	}

	long long MetaQuery::num(unsigned index) const
	{
		if (null(index))
			return 0;

		const auto& field = fields[index];
		const unsigned char* const data = row.data() + field.offset;

		switch (field.type)
		{
			case SQL_SHORT:
			{
				short v;
				std::memcpy(&v, data, sizeof(v));
				return v;
			}

			case SQL_LONG:
			{
				int v;
				std::memcpy(&v, data, sizeof(v));
				return v;
			}

			case SQL_INT64:
			{
				long long v;
				std::memcpy(&v, data, sizeof(v));
				return v;
			}

			case SQL_BOOLEAN:
				return *data ? 1 : 0;

			default:
				return 0;
		}
	}

	ISC_QUAD MetaQuery::blob(unsigned index) const
	{
		ISC_QUAD id{};

		if (!null(index))
			std::memcpy(&id, row.data() + fields[index].offset, sizeof(id));

		return id;
	}

	void Meta::outf(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		char small[1024];
		va_list copy;
		va_copy(copy, args);
		const int n = std::vsnprintf(small, sizeof(small), format, copy);
		va_end(copy);

		if (n >= 0 && static_cast<std::size_t>(n) < sizeof(small))
			s.out(std::string_view{small, static_cast<std::size_t>(n)});
		else if (n >= 0)
		{
			std::string big(static_cast<std::size_t>(n) + 1, '\0');
			std::vsnprintf(big.data(), big.size(), format, args);
			big.resize(static_cast<std::size_t>(n));
			s.out(big);
		}

		va_end(args);
	}

	// A blob of metadata text, segment by segment as isql reads it: a \r
	// before a \n is dropped, and what follows a zero byte in a segment is
	// not printed.
	void Meta::printBlob(const ISC_QUAD& id, bool escapeQuotes, bool avoidEndInComment)
	{
		if (id.gds_quad_high == 0 && id.gds_quad_low == 0)
			return;

		ISC_QUAD blobId = id;
		fb::IBlob* const blob =
			s.db->openBlob(&s.status, s.feTransaction, &blobId, sizeof(METADATA_TEXT_BPB), METADATA_TEXT_BPB);

		if (s.errmsg())
			return;

		std::string fullText;
		char buffer[512];
		bool endedWithCr = false;

		while (true)
		{
			unsigned length = 0;
			const int cc = blob->getSegment(&s.status, sizeof(buffer) - 1, buffer, &length);

			if (cc == fb::IStatus::RESULT_NO_DATA || cc == fb::IStatus::RESULT_ERROR)
				break;

			const bool prevEndedWithCr = endedWithCr;

			if ((endedWithCr = length != 0 && buffer[length - 1] == '\r'))
				--length;

			buffer[length] = 0;

			for (char* p = buffer; length > 0 && p < buffer + length - 1; ++p)
			{
				if (p[0] == '\r' && p[1] == '\n')
				{
					std::memmove(p, p + 1, length - (p - buffer));
					--length;
				}
			}

			if (prevEndedWithCr && buffer[0] != '\n')
			{
				out("\r");

				if (avoidEndInComment)
					fullText += "\r";
			}

			const std::string_view text{buffer, std::strlen(buffer)};

			if (escapeQuotes)
			{
				for (const char c : text)
				{
					if (c == '\'')
					{
						out("'");

						if (avoidEndInComment)
							fullText += c;
					}

					out(std::string_view{&c, 1});

					if (avoidEndInComment)
						fullText += c;
				}
			}
			else
			{
				out(text);

				if (avoidEndInComment)
					fullText += text;
			}
		}

		if (endedWithCr)
		{
			out("\r");

			if (avoidEndInComment)
				fullText += "\r";
		}

		if (s.failed())
			s.errmsg();

		blob->close(&s.status);

		if (s.failed())
			blob->release();

		s.status.init();

		if (avoidEndInComment && endsInLineComment(fullText))
			out("\n");
	}

	// The source of a CHECK or of a computed column, completed where it was
	// stored without its parentheses.
	void Meta::printValidation(const ISC_QUAD& id, bool isComputedField)
	{
		if (id.gds_quad_high == 0 || !s.db)
			return;

		ISC_QUAD blobId = id;
		fb::IBlob* const blob = s.db->openBlob(&s.status, s.feTransaction, &blobId, 0, nullptr);

		if (s.errmsg())
			return;

		bool isSql = false, firstTime = true;
		char buffer[512];
		std::string fullText;

		while (true)
		{
			unsigned length = 0;
			const int cc = blob->getSegment(&s.status, sizeof(buffer) - 1, buffer, &length);

			if (cc == fb::IStatus::RESULT_NO_DATA || cc == fb::IStatus::RESULT_ERROR)
				break;

			buffer[length] = 0;
			const char* p = buffer;

			while (isSpace(*p))
				++p;

			if (isComputedField)
			{
				if (*p == '(')
					isSql = true;
			}
			else if (strncasecmp(p, "CHECK", 5) == 0)
				isSql = true;

			if (firstTime)
			{
				firstTime = false;

				if (!isSql)
					outf("%s ", isComputedField ? "/* " : "(");
			}

			const std::string_view text{buffer, std::strlen(buffer)};
			out(text);
			fullText += text;
		}

		if (!isSql && !firstTime)
			out(isComputedField ? " */" : ")");

		if (s.failed())
			s.errmsg();

		blob->close(&s.status);

		if (s.failed())
			blob->release();

		s.status.init();

		if (endsInLineComment(fullText))
			out("\n");
	}

	void Meta::arrayDimensions(const QName& field)
	{
		out("[");

		MetaQuery q{s, "select rdb$dimension, rdb$lower_bound, rdb$upper_bound from system.rdb$field_dimensions where " +
							   eqv("rdb$schema_name", field.schema) + " and rdb$field_name = " + lit(field.object) +
							   " order by rdb$dimension"};

		while (q.fetch())
		{
			if (q.num(0) > 0)
				out(", ");

			if (q.num(1) == 1)
				outf("%lld", q.num(2));
			else
				outf("%lld:%lld", q.num(1), q.num(2));
		}

		if (q.failed())
			return;

		out("]");
	}

	bool Meta::printNumericType(const QName& field, int type, int subType, int precision, int scale)
	{
		const char* const typeName = columnTypeName(type);

		if (!typeName)
		{
			outf("Unknown data type %d for field name %s\n", type, nameToString(field).c_str());
			return false;
		}

		switch (type)
		{
			case blr_short:
			case blr_long:
			case blr_int64:
			case blr_double:
			case blr_int128:
				if (precision != 0 && type != blr_double && subType > 0 && subType <= 2)
					outf("%s(%d, %d)", INTEGRAL_SUB_TYPES[subType], precision, -scale);
				else if (scale < 0)
				{
					switch (type)
					{
						case blr_short:
							outf("NUMERIC(4, %d)", -scale);
							break;
						case blr_long:
							outf("NUMERIC(9, %d)", -scale);
							break;
						case blr_int64:
							outf("NUMERIC(18, %d)", -scale);
							break;
						case blr_double:
							outf("NUMERIC(15, %d)", -scale);
							break;
						case blr_int128:
							outf("NUMERIC(38, %d)", -scale);
							break;
					}
				}
				else
					break;

				return true;

			case blr_text:
				if (subType >= 0 && subType <= 1)
				{
					out(subType == 0 ? "CHAR" : "BINARY");
					return true;
				}
				break;

			case blr_varying:
				if (subType >= 0 && subType <= 1)
				{
					out(subType == 0 ? "VARCHAR" : "VARBINARY");
					return true;
				}
				break;
		}

		out(typeName);
		return true;
	}

	long Meta::fieldLength(const QName& field)
	{
		long length = 0;
		MetaQuery q{s, "select rdb$character_length, rdb$field_length from system.rdb$fields where " +
							   eqv("rdb$schema_name", field.schema) + " and rdb$field_name = " + lit(field.object)};

		while (q.fetch())
			length = static_cast<long>(q.null(0) ? q.num(1) : q.num(0));

		// isql's variable is a SSHORT
		return q.failed() ? 0 : static_cast<short>(length);
	}

	// isql builds the list in a buffer of 512 bytes (1024 in the extract)
	// and ends it with ", ..." when it does not fit.
	long Meta::indexSegments(std::string& list, const QName& index)
	{
		return indexSegments(list, index, 512);
	}

	long Meta::indexSegments(std::string& list, const QName& index, std::size_t bufferSize)
	{
		list.clear();
		long n = 0;
		bool countOnly = false;
		const std::size_t end = bufferSize - 1;

		MetaQuery q{s, "select rdb$field_name from system.rdb$index_segments where " +
							   eqv("rdb$schema_name", index.schema) + " and " + eqv("rdb$package_name", index.package) +
							   " and rdb$index_name = " + lit(index.object) + " order by rdb$field_position"};

		while (q.fetch())
		{
			++n;

			if (countOnly)
				continue;

			const auto name = nameToString(q.text(0));

			if (n == 1)
				list = name;
			else if (list.size() + name.size() + 2 >= end)
			{
				list += std::string{", ..."}.substr(0, end - list.size());
				countOnly = true;
			}
			else
				list += ", " + name;
		}

		if (q.failed())
		{
			list.clear();
			return 0;
		}

		return n;
	}

	// Whether the column of a view that a view column is based on may be
	// NULL: followed down to a real column.
	bool Meta::baseColumnNullFlag(const QName& view, int context, const std::string& baseField)
	{
		QName viewName = view;
		std::string field = baseField;
		bool nullFlag = true, done = false, error = false;

		while (!done && !error)
		{
			if (!viewName.package.empty())
				break;

			bool found = false;

			{
				MetaQuery q{s,
					"select first 1 f.rdb$base_field, f.rdb$null_flag, f.rdb$relation_name, f.rdb$schema_name, "
					"f.rdb$package_name, f.rdb$view_context "
					"from system.rdb$view_relations vr join system.rdb$relation_fields f "
					"on f.rdb$schema_name is not distinct from vr.rdb$relation_schema_name "
					"and f.rdb$package_name is not distinct from vr.rdb$package_name "
					"and f.rdb$relation_name = vr.rdb$relation_name where " +
						eqv("vr.rdb$schema_name", viewName.schema) + " and vr.rdb$view_name = " + lit(viewName.object) +
						" and vr.rdb$view_context = " + std::to_string(context) + " and f.rdb$field_name = " +
						lit(field)};

				if (q.fetch())
				{
					found = true;

					if (q.null(0))
					{
						if (!q.null(1) && q.num(1) == 1)
							nullFlag = false;

						done = true;
					}
					else
					{
						viewName = QName{q.text(2), q.text(3), q.text(4)};
						context = static_cast<int>(q.num(5));
						field = q.text(0);
					}
				}

				if (q.failed())
					error = true;
			}

			if (!found)
			{
				MetaQuery q{s,
					"select first 1 p.rdb$null_flag from system.rdb$view_relations vr "
					"join system.rdb$procedure_parameters p "
					"on vr.rdb$relation_schema_name is not distinct from p.rdb$schema_name "
					"and vr.rdb$relation_name = p.rdb$procedure_name "
					"and p.rdb$package_name is not distinct from vr.rdb$package_name where " +
						eqv("vr.rdb$schema_name", viewName.schema) + " and vr.rdb$view_name = " + lit(viewName.object) +
						" and vr.rdb$view_context = " + std::to_string(context) +
						" and vr.rdb$context_type = 2 and p.rdb$parameter_name = " + lit(field) +
						" and p.rdb$parameter_type = 1"};

				if (q.fetch())
				{
					found = true;

					if (!q.null(0) && q.num(0) == 1)
						nullFlag = false;

					done = true;
				}

				if (q.failed())
					error = true;
			}

			if (!found)
				error = true;
		}

		return nullFlag;
	}

	bool Meta::nullFlag(const QName& relation, const std::string& field)
	{
		bool flag = true;

		struct Row
		{
			bool fieldNotNull, isBase, columnNotNull;
			int context;
			std::string baseField;
		};

		std::vector<Row> rows;

		{
			MetaQuery q{s, "select fld.rdb$null_flag, rfr.rdb$base_field, rfr.rdb$null_flag, rfr.rdb$view_context "
						   "from system.rdb$fields fld join system.rdb$relation_fields rfr "
						   "on rfr.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
						   "and rfr.rdb$field_source = fld.rdb$field_name where " +
							   eqv("rfr.rdb$schema_name", relation.schema) + " and " +
							   eqv("rfr.rdb$package_name", relation.package) + " and rfr.rdb$relation_name = " +
							   lit(relation.object) + " and rfr.rdb$field_name = " + lit(field)};

			while (q.fetch())
			{
				rows.push_back({!q.null(0) && q.num(0) == 1, !q.null(1), !q.null(2) && q.num(2) == 1,
					static_cast<int>(q.num(3)), q.text(1)});
			}
		}

		for (const auto& row : rows)
		{
			if (row.fieldNotNull)
				flag = false;
			else if (!row.isBase)
			{
				if (row.columnNotNull)
					flag = false;
			}
			else
				flag = baseColumnNullFlag(relation, row.context, row.baseField);
		}

		return flag;
	}

	bool Meta::characterSets(int charSetId, int collation, int defaultCharSetId, Get what, bool notNull,
		std::string& text)
	{
		const char* const notNullStr = notNull ? " NOT NULL" : "";
		text.clear();

		MetaQuery q{s, "select first 1 cst.rdb$character_set_name, cst.rdb$schema_name, col.rdb$collation_name, "
					   "col.rdb$schema_name, cst.rdb$default_collate_name, cst.rdb$default_collate_schema_name "
					   "from system.rdb$collations col join system.rdb$character_sets cst "
					   "on col.rdb$character_set_id = cst.rdb$character_set_id where col.rdb$collation_id = " +
						   std::to_string(collation) + " and cst.rdb$character_set_id = " + std::to_string(charSetId) +
						   " order by col.rdb$collation_name, cst.rdb$character_set_name"};

		while (q.fetch())
		{
			const QName charSetName{q.text(0), q.text(1)};
			const QName collationName{q.text(2), q.text(3)};
			const QName defaultCollateName{q.text(4), q.text(5)};
			const bool charsetIsDefault = charSetId == defaultCharSetId;
			const bool collationIsDefault = defaultCollateName == collationName;

			switch (what)
			{
				case Get::CHARSET_ONLY:
					if (!charsetIsDefault || !collationIsDefault)
					{
						text = " CHARACTER SET " + nameToString(charSetName) + notNullStr;
						return true;
					}
					break;

				case Get::COLLATE_ONLY:
					if (!collationIsDefault)
					{
						text = std::string{notNullStr} + " COLLATE " + nameToString(collationName);
						return true;
					}
					break;

				case Get::BOTH:
					if (!charsetIsDefault || !collationIsDefault)
					{
						text = " CHARACTER SET " + nameToString(charSetName) + notNullStr;

						if (!collationIsDefault)
							text += " COLLATE " + nameToString(collationName);

						return true;
					}
					break;
			}

			if (notNull)
				text = notNullStr;
		}

		return !text.empty();
	}

	ISC_QUAD Meta::domainDefaultSource(const QName& field)
	{
		ISC_QUAD id{};
		MetaQuery q{s, "select rdb$default_source from system.rdb$fields where " + eqv("rdb$schema_name", field.schema) +
							   " and rdb$field_name = " + lit(field.object)};

		while (q.fetch())
		{
			if (!q.null(0))
				id = q.blob(0);
		}

		return id;
	}

	// The default character set of a schema, else of the database (isql's
	// ISQL_get_default_char_set_id and the lookup EXTRACT_ddl keeps).
	int Meta::defaultCharSetForSchema(const std::string& schema)
	{
		if (!schema.empty())
		{
			for (const auto& [name, id] : schemaCharSets)
			{
				if (name == schema)
					return id;
			}

			MetaQuery q{s, "select chr.rdb$character_set_id from system.rdb$schemas sch "
						   "join system.rdb$character_sets chr "
						   "on chr.rdb$schema_name = sch.rdb$character_set_schema_name "
						   "and chr.rdb$character_set_name = sch.rdb$character_set_name "
						   "where sch.rdb$schema_name = " +
							   lit(schema)};

			if (q.fetch())
			{
				schemaCharSets.emplace_back(schema, static_cast<int>(q.num(0)));
				return schemaCharSets.back().second;
			}
		}

		return defaultCharSetId();
	}

	int Meta::defaultCharSetId()
	{
		if (!defaultCharSetKnown)
		{
			defaultCharSet = 0;
			std::string name;
			bool found = false;

			{
				MetaQuery q{s, "select first 1 rdb$character_set_name from system.rdb$database "
							   "where rdb$character_set_name is not null"};

				if (q.fetch())
				{
					found = true;
					name = q.text(0);
				}
			}

			if (found)
			{
				defaultCharSet = -1;
				MetaQuery q{s, "select first 1 rdb$character_set_id from system.rdb$character_sets "
							   "where rdb$character_set_name = " +
								   lit(name)};

				if (q.fetch())
					defaultCharSet = static_cast<int>(q.num(0));
			}

			defaultCharSetKnown = true;
		}

		return defaultCharSet;
	}

	void Meta::riActionPrint(const std::string& action, const char* prefix, bool allCaps)
	{
		struct Action
		{
			const char* name;
			const char* caps;
			const char* mixed;
		};

		static const Action actions[] = {
			{"CASCADE", "CASCADE", "Cascade"},
			{"SET NULL", "SET NULL", "Set Null"},
			{"SET DEFAULT", "SET DEFAULT", "Set Default"},
			{"NO ACTION", "NO ACTION", "No Action"},
			{"RESTRICT", "", ""},
			{"", "", ""},
		};

		for (const auto& item : actions)
		{
			if (action == item.name)
			{
				if (*item.caps)
				{
					if (allCaps)
						outf("%s %s", prefix, item.caps);
					else if (*item.mixed)
						outf("%s %s", prefix, item.mixed);
				}

				return;
			}
		}
	}

	std::string Meta::grantedBy(const std::string& grantor, bool nullGrantor)
	{
		if (s.reReadDbOwner)
		{
			s.dbOwner = "SYSDBA";
			MetaQuery q{s, "select rdb$owner_name from system.rdb$relations "
						   "where rdb$schema_name = 'SYSTEM' and rdb$relation_name = 'RDB$DATABASE'"};

			while (q.fetch())
			{
				if (!q.null(0))
					s.dbOwner = q.text(0);
			}

			if (q.failed())
				return {};

			s.reReadDbOwner = false;
		}

		if (grantor == s.dbOwner || nullGrantor)
			return {};

		return " GRANTED BY " + nameToString(grantor);
	}

	std::string Meta::grantee(int userType, const QName& name)
	{
		const char* prefix = "";

		switch (userType)
		{
			case obj_view:
				prefix = "VIEW ";
				break;
			case obj_trigger:
				prefix = "TRIGGER ";
				break;
			case obj_procedure:
				prefix = "PROCEDURE ";
				break;
			case obj_udf:
				prefix = "FUNCTION ";
				break;
			case obj_user:
				if (!(name.schema.empty() && name.object == "PUBLIC"))
					prefix = "USER ";
				break;
			case obj_user_group:
				prefix = "GROUP ";
				break;
			case obj_sql_role:
				prefix = "ROLE ";
				break;
			case obj_package_header:
				prefix = "PACKAGE ";
				break;
			case obj_privilege:
			{
				MetaQuery q{s, "select rdb$type_name from system.rdb$types "
							   "where rdb$field_name = 'RDB$SYSTEM_PRIVILEGES' and rdb$type = " +
								   std::to_string(std::atoi(name.object.c_str()))};

				if (q.fetch())
					return "SYSTEM PRIVILEGE " + q.text(0);

				return "<unknown privilege " + nameToString(name) + ">";
			}
			default:
				break;
		}

		return prefix + nameToString(name);
	}

	Meta::State Meta::showDdlGrants(const QName* name, const char* terminator, int objType, const char* message)
	{
		bool first = true;

		if (!name || name->schema.empty())
		{
			for (const bool schemaBound : {false, true})
			{
				// The grants on the kinds of object of the whole database,
				// then those of a schema that its owner did not get.
				MetaQuery q{s,
					schemaBound ?
						"select prv.rdb$relation_schema_name, prv.rdb$object_type, prv.rdb$privilege, "
						"prv.rdb$user_type, prv.rdb$user, prv.rdb$user_schema_name, prv.rdb$grant_option, "
						"prv.rdb$grantor from system.rdb$user_privileges prv join system.rdb$schemas sch "
						"on sch.rdb$schema_name = prv.rdb$relation_schema_name "
						"where prv.rdb$grantor is not null and prv.rdb$object_type >= 21 "
						"and sch.rdb$owner_name <> prv.rdb$user "
						"order by prv.rdb$relation_schema_name, prv.rdb$user, prv.rdb$grant_option" :
						"select prv.rdb$relation_schema_name, prv.rdb$object_type, prv.rdb$privilege, "
						"prv.rdb$user_type, prv.rdb$user, prv.rdb$user_schema_name, prv.rdb$grant_option, "
						"prv.rdb$grantor from system.rdb$user_privileges prv "
						"where prv.rdb$grantor is not null and prv.rdb$object_type >= 21 "
						"order by prv.rdb$relation_schema_name, prv.rdb$user, prv.rdb$grant_option"};

				struct Row
				{
					std::string schema, privilege, user, userSchema, grantor;
					int type, userType;
					bool grantOption, nullGrantor;
				};

				std::vector<Row> rows;

				while (q.fetch())
				{
					if (!schemaBound && !q.null(0))
						continue;

					rows.push_back({q.text(0), q.text(2), q.text(4), q.text(5), q.text(7), static_cast<int>(q.num(1)),
						static_cast<int>(q.num(3)), q.num(6) != 0, q.null(7)});
				}

				if (q.failed())
					return Session::ERR;

				for (const auto& row : rows)
				{
					if (!isDdlObject(row.type) || (objType != obj_any && row.type != objType) ||
						(name && name->object != ddlSecurityName(row.type)))
					{
						continue;
					}

					if (first && message)
						out(message);

					first = false;
					unsigned flags = 0;

					switch (row.privilege.empty() ? '\0' : row.privilege[0])
					{
						case 'C':
							flags |= priv_CREATE;
							break;
						case 'L':
							flags |= priv_ALTER;
							break;
						case 'O':
							flags |= priv_DROP;
							break;
						default:
							flags |= priv_UNKNOWN;
							break;
					}

					const auto user = grantee(row.userType, QName{row.user, row.userSchema});

					outf("GRANT %s %s%s TO %s%s%s%s\n", privilegeString(flags, row.type != obj_database).c_str(),
						ddlObjectName(row.type),
						row.schema.empty() ? "" : (" ON SCHEMA " + nameToString(row.schema)).c_str(), user.c_str(),
						row.grantOption ? " WITH GRANT OPTION" : "", grantedBy(row.grantor, row.nullGrantor).c_str(),
						terminator);
				}
			}
		}

		if (objType == obj_database || objType == obj_any)
		{
			MetaQuery q{s, "select sec$user_type, sec$user from system.sec$db_creators order by sec$user_type, sec$user"};

			struct Row
			{
				int type;
				std::string user;
			};

			std::vector<Row> rows;

			while (q.fetch())
				rows.push_back({static_cast<int>(q.num(0)), q.text(1)});

			if (q.failed())
				return Session::ERR;

			for (const auto& row : rows)
			{
				if (first && message)
					out(message);

				first = false;
				outf("GRANT CREATE DATABASE TO %s%s\n", grantee(row.type, QName{row.user}).c_str(), terminator);
			}
		}

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Meta::State Meta::showGrants(const QName* name, const char* terminator, int objType, const char* message)
	{
		if (!name || name->object.empty())
			return Session::ERR;

		bool first = true;

		// The first object of that name, by schema.  isql looks at this one
		// only, and not at all when another schema was asked for.
		const auto find = [&](const char* table, const char* column, const char* more, QName& found) {
			MetaQuery q{s, std::string{"select first 1 rdb$schema_name, "} + column + " from system." + table +
							   " where " + column + " = " + lit(name->object) + more + " order by rdb$schema_name"};

			if (!q.fetch())
				return q.failed() ? -1 : 0;

			if (!name->schema.empty() && name->schema != q.text(0))
				return 0;

			found = QName{q.text(1), q.text(0)};
			return 1;
		};

		struct Row
		{
			std::string user, userSchema, grantor, field, privilege;
			int userType;
			long long grantOption;
			bool nullGrantor, nullField;
		};

		const auto fetchRows = [&](const std::string& sql, std::vector<Row>& rows) {
			MetaQuery q{s, sql};

			while (q.fetch())
			{
				rows.push_back({q.text(1), q.text(2), q.text(4), q.text(5), q.text(6), static_cast<int>(q.num(0)),
					q.num(3), q.null(4), q.null(5)});
			}

			return !q.failed();
		};

		const char* const columns =
			"select prv.rdb$user_type, prv.rdb$user, prv.rdb$user_schema_name, prv.rdb$grant_option, "
			"prv.rdb$grantor, prv.rdb$field_name, prv.rdb$privilege from system.rdb$user_privileges prv ";

		if (objType == obj_relation || objType == obj_any)
		{
			QName relation;
			const int found = find("rdb$relations", "rdb$relation_name", " and rdb$package_name is null", relation);

			if (found < 0)
				return Session::ERR;

			if (found)
			{
				std::vector<Row> rows;

				if (!fetchRows(std::string{columns} +
								   "join system.rdb$relations rel "
								   "on rel.rdb$schema_name is not distinct from prv.rdb$relation_schema_name "
								   "and rel.rdb$relation_name = prv.rdb$relation_name "
								   "where prv.rdb$grantor is not null and " +
								   eqv("prv.rdb$relation_schema_name", relation.schema) +
								   " and prv.rdb$relation_name = " + lit(relation.object) +
								   " and rel.rdb$package_name is null and prv.rdb$privilege <> 'M' "
								   "and rel.rdb$owner_name <> prv.rdb$user "
								   "order by prv.rdb$user_schema_name, prv.rdb$user, prv.rdb$grant_option, "
								   "prv.rdb$field_name",
						rows))
				{
					return Session::ERR;
				}

				QName prevUser;
				long long prevGrantOption = -1;
				std::string prevGrantor, userString;
				unsigned flags = 0;
				std::string updateFields, referencesFields;

				const auto print = [&]() {
					if (first && message)
						out(message);

					first = false;

					std::string privileges;

					if (flags)
						privileges = privilegeString(flags, false);

					for (const auto& [privilege, fields] :
						{std::pair{"UPDATE", &updateFields}, std::pair{"REFERENCES", &referencesFields}})
					{
						if (fields->empty())
							continue;

						if (!privileges.empty())
							privileges += ", ";

						privileges += std::string{privilege} + " (" + *fields + ")";
					}

					outf("GRANT %s ON %s TO %s%s%s%s\n", privileges.c_str(), nameToString(relation).c_str(),
						userString.c_str(), prevGrantOption ? " WITH GRANT OPTION" : "",
						grantedBy(prevGrantor, false).c_str(), terminator);

					flags = 0;
					updateFields.clear();
					referencesFields.clear();
				};

				for (const auto& row : rows)
				{
					const QName user{row.user, row.userSchema};

					// A new statement for each user, option or grantor.
					if (prevGrantOption != -1 &&
						(prevUser != user || prevGrantOption != row.grantOption || prevGrantor != row.grantor))
					{
						print();
					}

					prevUser = user;
					prevGrantOption = row.grantOption;
					prevGrantor = row.grantor;
					userString = grantee(row.userType, user);

					const char c = row.privilege.empty() ? '\0' : row.privilege[0];

					if (row.nullField)
						flags |= privilegeCode(c);
					else if (c == 'U' || c == 'R')
					{
						auto& fields = c == 'U' ? updateFields : referencesFields;

						if (!fields.empty())
							fields += ", ";

						fields += nameToString(row.field);
					}
				}

				if (prevGrantOption != -1)
					print();
			}

			if (!first)
				return Session::SKIP;
		}

		// The kinds of object with one privilege: EXECUTE or USAGE.
		struct Kind
		{
			int type;
			const char* table;
			const char* column;
			const char* more;      // for the search of the object
			const char* joinMore;  // for the join with the privileges
			char privilege;
			const char* text;
		};

		static const Kind kinds[] = {
			{obj_procedure, "rdb$procedures", "rdb$procedure_name", " and rdb$package_name is null",
				" and o.rdb$package_name is null", 'X', "EXECUTE ON PROCEDURE"},
			{obj_sql_role, nullptr, nullptr, nullptr, nullptr, 'M', nullptr},
			{obj_package_header, "rdb$packages", "rdb$package_name", "", "", 'X', "EXECUTE ON PACKAGE"},
			{obj_udf, "rdb$functions", "rdb$function_name", " and rdb$package_name is null",
				" and o.rdb$package_name is null", 'X', "EXECUTE ON FUNCTION"},
			{obj_generator, "rdb$generators", "rdb$generator_name", "", "", 'G', "USAGE ON SEQUENCE"},
			{obj_exception, "rdb$exceptions", "rdb$exception_name", "", "", 'G', "USAGE ON EXCEPTION"},
		};

		for (const auto& kind : kinds)
		{
			if (objType != kind.type && objType != obj_any)
				continue;

			if (kind.type == obj_sql_role)
			{
				if (!name->schema.empty())
					continue;

				bool exists;

				{
					MetaQuery q{s, "select first 1 rdb$role_name from system.rdb$roles where rdb$role_name = " +
									   lit(name->object)};
					exists = q.fetch();

					if (q.failed())
						return Session::ERR;
				}

				if (exists)
				{
					std::vector<Row> rows;

					if (!fetchRows(std::string{columns} +
									   "where prv.rdb$grantor is not null and prv.rdb$object_type = 13 "
									   "and (prv.rdb$user_type = 8 or prv.rdb$user_type = 13) "
									   "and prv.rdb$relation_name = " +
									   lit(name->object) +
									   " and prv.rdb$privilege = 'M' "
									   "order by prv.rdb$user_schema_name, prv.rdb$user",
							rows))
					{
						return Session::ERR;
					}

					for (const auto& row : rows)
					{
						const auto line = std::string{"GRANT"} +
							(!row.nullField && !row.field.empty() && row.field[0] == 'D' ? " DEFAULT" : "") + " " +
							nameToString(name->object) + " TO " + nameToString(row.user) +
							(row.grantOption ? " WITH ADMIN OPTION" : "") + grantedBy(row.grantor, row.nullGrantor) +
							terminator + "\n";

						if (first && message)
							out(message);

						first = false;
						out(line);
					}
				}

				if (!first)
					return Session::SKIP;

				continue;
			}

			QName object;
			const int found = find(kind.table, kind.column, kind.more, object);

			if (found < 0)
				return Session::ERR;

			if (found)
			{
				std::vector<Row> rows;

				if (!fetchRows(std::string{columns} + "join system." + kind.table +
								   " o on o.rdb$schema_name is not distinct from prv.rdb$relation_schema_name and o." +
								   kind.column +
								   " = prv.rdb$relation_name where prv.rdb$grantor is not null "
								   "and prv.rdb$object_type = " +
								   std::to_string(kind.type) + " and " +
								   eqv("prv.rdb$relation_schema_name", object.schema) +
								   " and prv.rdb$relation_name = " + lit(object.object) + " and prv.rdb$privilege = '" +
								   kind.privilege + "' and o.rdb$owner_name <> prv.rdb$user" + kind.joinMore +
								   " order by prv.rdb$user_schema_name, prv.rdb$user, prv.rdb$field_name, "
								   "prv.rdb$grant_option",
						rows))
				{
					return Session::ERR;
				}

				for (const auto& row : rows)
				{
					if (first && message)
						out(message);

					first = false;

					outf("GRANT %s %s TO %s%s%s%s\n", kind.text, nameToString(object).c_str(),
						grantee(row.userType, QName{row.user, row.userSchema}).c_str(),
						row.grantOption ? " WITH GRANT OPTION" : "", grantedBy(row.grantor, row.nullGrantor).c_str(),
						terminator);
				}
			}

			if (!first)
				return Session::SKIP;
		}

		if ((objType == obj_schema || objType == obj_any) && name->schema.empty())
		{
			std::vector<Row> rows;

			if (!fetchRows(std::string{columns} +
							   "join system.rdb$schemas sch on sch.rdb$schema_name = prv.rdb$relation_name "
							   "where prv.rdb$grantor is not null and prv.rdb$object_type = 38 "
							   "and prv.rdb$relation_name = " +
							   lit(name->object) +
							   " and prv.rdb$privilege = 'G' and sch.rdb$owner_name <> prv.rdb$user "
							   "order by sch.rdb$schema_name, prv.rdb$user_schema_name, prv.rdb$user, "
							   "prv.rdb$field_name, prv.rdb$grant_option",
					rows))
			{
				return Session::ERR;
			}

			for (const auto& row : rows)
			{
				if (first && message)
					out(message);

				first = false;

				outf("GRANT USAGE ON SCHEMA %s TO %s%s%s%s\n", nameToString(*name).c_str(),
					grantee(row.userType, QName{row.user, row.userSchema}).c_str(),
					row.grantOption ? " WITH GRANT OPTION" : "", grantedBy(row.grantor, row.nullGrantor).c_str(),
					terminator);
			}

			if (!first)
				return Session::SKIP;
		}

		if (isDdlObject(objType) || objType == obj_any)
			return showDdlGrants(name, terminator, objType, message);

		return Session::OBJECT_NOT_FOUND;
	}

	void Meta::showGrantRoles(const char* terminator, bool* first, const char* message)
	{
		struct Row
		{
			std::string role, user, grantor, field;
			bool grantOption, nullField;
		};

		std::vector<Row> rows;

		{
			MetaQuery q{s, "select rdb$relation_name, rdb$user, rdb$grant_option, rdb$field_name, rdb$grantor "
						   "from system.rdb$user_privileges where rdb$grantor is not null and rdb$object_type = 13 "
						   "and (rdb$user_type = 8 or rdb$user_type = 13) and rdb$privilege = 'M' "
						   "order by rdb$relation_name, rdb$user"};

			while (q.fetch())
				rows.push_back({q.text(0), q.text(1), q.text(4), q.text(3), q.num(2) != 0, q.null(3)});
		}

		for (const auto& row : rows)
		{
			if (first)
			{
				if (*first && message)
					out(message);

				*first = false;
			}

			outf("GRANT%s %s TO %s%s%s%s\n", !row.nullField && !row.field.empty() && row.field[0] == 'D' ? " DEFAULT" : "",
				nameToString(row.role).c_str(), nameToString(row.user).c_str(),
				row.grantOption ? " WITH ADMIN OPTION" : "", grantedBy(row.grantor, false).c_str(), terminator);
		}
	}

	bool Meta::showSystemPrivileges(const std::string& role, const char* prefix, bool lineFeed)
	{
		bool first = true;
		std::vector<std::string> sets;

		{
			MetaQuery q{s, "select rdb$system_privileges from system.rdb$roles where rdb$role_name = " + lit(role)};

			while (q.fetch())
			{
				if (!q.null(0))
					sets.push_back(q.padded(0));
			}

			if (q.failed())
				return false;
		}

		for (const auto& set : sets)
		{
			for (std::size_t byte = 0; byte < set.size(); ++byte)
			{
				for (int bit = 0; bit < 8; ++bit)
				{
					if (!(set[byte] & (1 << bit)))
						continue;

					MetaQuery q{s, "select rdb$type_name from system.rdb$types "
								   "where rdb$field_name = 'RDB$SYSTEM_PRIVILEGES' and rdb$type = " +
									   std::to_string(byte * 8 + bit)};

					while (q.fetch())
					{
						if (first)
						{
							if (lineFeed)
								out("\n");

							out(prefix);
						}
						else
							out(",");

						first = false;
						outf(" %s", q.text(0).c_str());
					}
				}
			}
		}

		return !first;
	}

	// SHOW GRANTS without a name, and the grants of the extract.
	Meta::State Meta::listGrants(bool extract, const char* terminator)
	{
		bool firstRole = true;

		if (extract)
		{
			struct Role
			{
				std::string name, owner;
			};

			std::vector<Role> roles;

			{
				MetaQuery q{s, "select rdb$role_name, rdb$owner_name, rdb$system_flag from system.rdb$roles "
							   "order by rdb$role_name"};

				while (q.fetch())
				{
					if (!(!q.null(2) && q.num(2) > 0))
						roles.push_back({q.text(0), q.text(1)});
				}

				if (q.failed())
					return Session::OBJECT_NOT_FOUND;
			}

			std::string prevOwner;

			for (const auto& role : roles)
			{
				if (firstRole)
				{
					out("\n/* Grant roles for this database */\n");
					firstRole = false;
				}

				if (role.owner != prevOwner)
				{
					outf("\n/* Role: %s, Owner: %s */\n", nameToString(role.name).c_str(),
						nameToString(role.owner).c_str());
					prevOwner = role.owner;
				}

				outf("CREATE ROLE %s", nameToString(role.name).c_str());
				showSystemPrivileges(role.name, " SET SYSTEM PRIVILEGES TO", false);
				out(";\n");
			}
		}

		const char* const banner = "\n/* Grant permissions for this database */\n";
		bool first = true;

		const auto each = [&](const std::string& sql, int type) {
			std::vector<QName> names;

			{
				MetaQuery q{s, sql};

				while (q.fetch())
					names.push_back(QName{q.text(0), q.text(1)});

				if (q.failed())
					return false;
			}

			for (const auto& name : names)
			{
				if (showGrants(&name, terminator, type, first ? banner : nullptr) == Session::SKIP)
					first = false;
			}

			return true;
		};

		if (!each("select rdb$relation_name, rdb$schema_name from system.rdb$relations "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) and rdb$security_class starting with 'SQL$' "
				  "order by rdb$schema_name, rdb$relation_name",
				obj_relation))
		{
			return Session::OBJECT_NOT_FOUND;
		}

		if (first)
			showGrantRoles(terminator, &first, banner);
		else
			showGrantRoles(terminator, nullptr, nullptr);

		if (!each("select rdb$procedure_name, rdb$schema_name from system.rdb$procedures "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) and rdb$package_name is null "
				  "order by rdb$schema_name, rdb$procedure_name",
				obj_procedure) ||
			!each("select rdb$package_name, rdb$schema_name from system.rdb$packages "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) "
				  "order by rdb$schema_name, rdb$package_name",
				obj_package_header) ||
			!each("select rdb$function_name, rdb$schema_name from system.rdb$functions "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) and rdb$package_name is null "
				  "order by rdb$schema_name, rdb$function_name",
				obj_udf) ||
			!each("select rdb$generator_name, rdb$schema_name from system.rdb$generators "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) "
				  "order by rdb$schema_name, rdb$generator_name",
				obj_generator) ||
			!each("select rdb$exception_name, rdb$schema_name from system.rdb$exceptions "
				  "where (rdb$system_flag <> 1 or rdb$system_flag is null) "
				  "order by rdb$schema_name, rdb$exception_name",
				obj_exception) ||
			!each("select rdb$schema_name, cast(null as char(1)) from system.rdb$schemas "
				  "where rdb$system_flag <> 1 or rdb$system_flag is null order by rdb$schema_name",
				obj_schema))
		{
			return Session::OBJECT_NOT_FOUND;
		}

		if (showDdlGrants(nullptr, terminator, obj_any, first ? banner : nullptr) == Session::SKIP)
			first = false;

		return firstRole && first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Meta::State Meta::showMaps(bool extract, const std::string* name)
	{
		bool first = true;

		const auto printMap = [&](bool global, MetaQuery& q) {
			if (extract)
			{
				out("CREATE ");

				if (global)
					out("OR ALTER GLOBAL ");
			}

			outf("MAPPING %s ", nameToString(q.text(0)).c_str());
			out("USING ");

			const auto usng = q.text(1);
			const auto plugin = q.text(2);

			switch (usng.empty() ? '\0' : usng[0])
			{
				case 'P':
					if (plugin.empty())
						out("ANY PLUGIN ");
					else
						outf("PLUGIN %s ", nameToString(plugin).c_str());
					break;
				case 'S':
					out("ANY PLUGIN SERVERWIDE ");
					break;
				case '*':
					out("* ");
					break;
				case 'M':
					out("MAPPING ");
					break;
				default:
					outf("/*unknown = %c*/ ", usng.empty() ? '\0' : usng[0]);
			}

			if (const auto db = q.text(3); !db.empty())
				outf("IN %s ", nameToString(db).c_str());

			const auto from = q.text(5);
			const bool anyObject = from == "*";
			outf("FROM %s", anyObject ? "ANY " : "");
			outf("%s ", nameToString(q.text(4)).c_str());

			if (!anyObject)
				outf("'%s' ", nameToString(from).c_str());

			outf("TO %s ", q.num(6) ? "ROLE" : "USER");

			if (const auto to = q.text(7); !to.empty())
				out(nameToString(to));

			outf("%s\n", extract ? ";" : "");
		};

		{
			MetaQuery q{s, "select rdb$map_name, rdb$map_using, rdb$map_plugin, rdb$map_db, rdb$map_from_type, "
						   "rdb$map_from, rdb$map_to_type, rdb$map_to from system.rdb$auth_mapping "
						   "where rdb$system_flag <> 1 or rdb$system_flag is null order by rdb$map_name"};

			while (q.fetch())
			{
				if (name && q.text(0) != *name)
					continue;

				if (first && extract)
					out("\n/* Mapping security objects for this database */\n");

				first = false;
				printMap(false, q);
			}

			if (q.failed())
				return Session::ERR;
		}

		bool firstGlobal = true;

		// isql reports a failure here only for SHOW, and goes on.
		{
			MetaQuery q{s, "select sec$map_name, sec$map_using, sec$map_plugin, sec$map_db, sec$map_from_type, "
						   "sec$map_from, sec$map_to_type, sec$map_to from system.sec$global_auth_mapping "
						   "order by sec$map_name", extract};

			while (q.fetch())
			{
				if (name && q.text(0) != *name)
					continue;

				if (firstGlobal)
				{
					const char* const sep = extract ? "/" : "**";
					outf("%s%s* Global mapping *%s\n", first && !extract ? "" : "\n", sep, sep);
					firstGlobal = false;
				}

				first = false;
				printMap(true, q);
			}
		}

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	void Meta::showComment(const char* type, const QName& name, const std::string& name2, const ISC_QUAD& blob,
		bool extract, const char* banner)
	{
		if (extract && banner)
			out(banner);

		const char* const quote = extract ? "'" : "";

		outf("COMMENT ON %-12s", type);

		if (!name.object.empty() || !name2.empty())
			out(" ");

		if (!name.object.empty())
			out(nameToString(name));

		if (!name2.empty())
			outf(".%s", nameToString(name2).c_str());

		outf(" IS %s", quote);
		printBlob(blob, extract);
		outf("%s%s\n", quote, s.term.c_str());
	}

	Meta::State Meta::showComments(bool extract, const char* banner)
	{
		bool first = true;
		bool failed = false;

		struct Item
		{
			QName name;
			ISC_QUAD blob;
			bool hasBlob;
		};

		// One kind of object: its comment, then those of its parts.
		const auto list = [&](const char* type, const std::string& sql, const char* partType = nullptr,
								const std::function<std::string(const QName&)>& partSql = {}) {
			if (failed)
				return;

			std::vector<Item> items;

			{
				MetaQuery q{s, sql};

				while (q.fetch())
				{
					const auto blob = q.blob(0);
					items.push_back({QName{q.text(1), q.text(2), q.text(3)}, blob,
						!q.null(0) && (blob.gds_quad_high != 0 || blob.gds_quad_low != 0)});
				}

				if (q.failed())
				{
					failed = true;
					return;
				}
			}

			for (const auto& item : items)
			{
				if (item.hasBlob)
				{
					showComment(type, item.name, {}, item.blob, extract, first ? banner : nullptr);
					first = false;
				}
				else if (!partType || std::strcmp(type, "FUNCTION") == 0)
					continue;

				if (!partType)
					continue;

				std::vector<std::pair<std::string, ISC_QUAD>> parts;

				{
					MetaQuery q{s, partSql(item.name)};

					while (q.fetch())
						parts.emplace_back(q.text(1), q.blob(0));

					if (q.failed())
					{
						failed = true;
						return;
					}
				}

				for (const auto& [partName, blob] : parts)
				{
					showComment(partType, item.name, partName, blob, extract, first ? banner : nullptr);
					first = false;
				}
			}
		};

		const std::string user = "(rdb$system_flag = 0 or rdb$system_flag is null)";
		const std::string none = "cast(null as char(1))";

		// DATABASE: an empty name, and a comment that isql prints even when
		// its blob is empty
		{
			ISC_QUAD blob{};
			bool found = false;

			{
				MetaQuery q{s, "select first 1 rdb$description from system.rdb$database "
							   "where rdb$description is not null"};

				if (q.fetch())
				{
					blob = q.blob(0);
					found = true;
				}

				if (q.failed())
					return Session::ERR;
			}

			if (found)
			{
				showComment("DATABASE", {}, {}, blob, extract, first ? banner : nullptr);
				first = false;
			}
		}

		// The kinds whose comment is asked for with NOT MISSING print an
		// empty blob too; tables, views, procedures and functions do not.
		const auto listAll = [&](const char* type, const std::string& sql) {
			if (failed)
				return;

			std::vector<Item> items;

			{
				MetaQuery q{s, sql};

				while (q.fetch())
					items.push_back({QName{q.text(1), q.text(2), q.text(3)}, q.blob(0), true});

				if (q.failed())
				{
					failed = true;
					return;
				}
			}

			for (const auto& item : items)
			{
				showComment(type, item.name, {}, item.blob, extract, first ? banner : nullptr);
				first = false;
			}
		};

		listAll("DOMAIN", "select rdb$description, rdb$field_name, rdb$schema_name, " + none +
							  " from system.rdb$fields where " + notImplicitDomain("rdb$field_name") + " and " + user +
							  " and rdb$description is not null order by rdb$schema_name, rdb$field_name");

		list(
			"TABLE",
			"select rdb$description, rdb$relation_name, rdb$schema_name, rdb$package_name from system.rdb$relations "
			"where rdb$view_blr is null and " +
				user + " order by rdb$schema_name, rdb$package_name, rdb$relation_name",
			"   COLUMN", [](const QName& name) {
				return "select rdb$description, rdb$field_name from system.rdb$relation_fields where " +
					eqv("rdb$schema_name", name.schema) + " and " + eqv("rdb$package_name", name.package) +
					" and rdb$relation_name = " + lit(name.object) +
					" and rdb$description is not null order by rdb$field_position";
			});

		list(
			"VIEW",
			"select rdb$description, rdb$relation_name, rdb$schema_name, " + none +
				" from system.rdb$relations where rdb$view_blr is not null and " + user +
				" order by rdb$schema_name, rdb$relation_name",
			"   COLUMN", [](const QName& name) {
				return "select rdb$description, rdb$field_name from system.rdb$relation_fields where " +
					eqv("rdb$schema_name", name.schema) + " and rdb$relation_name = " + lit(name.object) +
					" and rdb$description is not null order by rdb$field_position";
			});

		list(
			"PROCEDURE",
			"select rdb$description, rdb$procedure_name, rdb$schema_name, rdb$package_name "
			"from system.rdb$procedures where " +
				user + " order by rdb$schema_name, rdb$package_name, rdb$procedure_name",
			"   PROCEDURE PARAMETER", [](const QName& name) {
				return "select rdb$description, rdb$parameter_name from system.rdb$procedure_parameters where " +
					eqv("rdb$schema_name", name.schema) + " and rdb$procedure_name = " + lit(name.object) + " and " +
					eqv("rdb$package_name", name.package) +
					" and rdb$description is not null order by rdb$parameter_type, rdb$parameter_number";
			});

		listAll("TRIGGER", "select rdb$description, rdb$trigger_name, rdb$schema_name, " + none +
							   " from system.rdb$triggers where rdb$description is not null and " + user +
							   " order by rdb$schema_name, rdb$trigger_name");

		// a function without a comment does not get its parameters' either
		list(
			"FUNCTION",
			"select rdb$description, rdb$function_name, rdb$schema_name, rdb$package_name "
			"from system.rdb$functions where rdb$description is not null and " +
				user + " order by rdb$schema_name, rdb$package_name, rdb$function_name",
			"   FUNCTION PARAMETER", [](const QName& name) {
				return "select rdb$description, rdb$argument_name from system.rdb$function_arguments where " +
					eqv("rdb$schema_name", name.schema) + " and rdb$function_name = " + lit(name.object) + " and " +
					eqv("rdb$package_name", name.package) +
					" and rdb$description is not null order by rdb$argument_position";
			});

		listAll("FILTER", "select rdb$description, rdb$function_name, " + none + ", " + none +
							  " from system.rdb$filters where rdb$description is not null and " + user +
							  " order by rdb$function_name");

		listAll("EXCEPTION", "select rdb$description, rdb$exception_name, rdb$schema_name, " + none +
								 " from system.rdb$exceptions where rdb$description is not null and " + user +
								 " order by rdb$schema_name, rdb$exception_name");

		listAll("GENERATOR", "select rdb$description, rdb$generator_name, rdb$schema_name, " + none +
								 " from system.rdb$generators where rdb$description is not null and " + user +
								 " order by rdb$schema_name, rdb$generator_name");

		listAll("INDEX", "select rdb$description, rdb$index_name, rdb$schema_name, rdb$package_name "
						 "from system.rdb$indices where rdb$description is not null and " +
							 user + " order by rdb$schema_name, rdb$package_name, rdb$index_name");

		listAll("ROLE", "select rdb$description, rdb$role_name, " + none + ", " + none +
							" from system.rdb$roles where rdb$description is not null and " + user +
							" order by rdb$role_name");

		listAll("PACKAGE", "select rdb$description, rdb$package_name, rdb$schema_name, " + none +
							   " from system.rdb$packages where rdb$description is not null and " + user +
							   " order by rdb$schema_name, rdb$package_name");

		listAll("CHARACTER SET", "select rdb$description, rdb$character_set_name, rdb$schema_name, " + none +
									 " from system.rdb$character_sets where rdb$description is not null and " + user +
									 " order by rdb$schema_name, rdb$character_set_name");

		listAll("COLLATION", "select rdb$description, rdb$collation_name, rdb$schema_name, " + none +
								 " from system.rdb$collations where rdb$description is not null and " + user +
								 " order by rdb$schema_name, rdb$collation_name");

		listAll("MAPPING", "select rdb$description, rdb$map_name, " + none + ", " + none +
							   " from system.rdb$auth_mapping where rdb$description is not null and " + user +
							   " order by rdb$map_name");

		listAll("GLOBAL MAPPING", "select sec$description, sec$map_name, " + none + ", " + none +
									  " from system.sec$global_auth_mapping where sec$description is not null "
									  "order by sec$map_name");

		listAll("SCHEMA", "select rdb$description, rdb$schema_name, " + none + ", " + none +
							  " from system.rdb$schemas where rdb$description is not null and " + user +
							  " order by rdb$schema_name");

		if (failed)
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	void Meta::showDbParameters(const unsigned char* items, unsigned length, bool translate, const char* separator)
	{
		(void) translate;  // the English messages read the same
		unsigned char buffer[400] = {};
		s.db->getInfo(&s.status, length, items, sizeof(buffer), buffer);

		if (s.errmsg())
			return;

		bool creationDatePrinted = false;

		for (const unsigned char* p = buffer; p < buffer + sizeof(buffer) - 3;)
		{
			const unsigned char item = *p++;

			if (item == isc_info_end || item == isc_info_truncated)
				return;

			const unsigned size = static_cast<unsigned>(portableInteger(p, 2)) & 0xffff;
			const unsigned char* const data = p + 2;
			p = data + size;

			if (p > buffer + sizeof(buffer))
				return;

			const long long value = portableInteger(data, size);

			switch (item)
			{
				case isc_info_page_size:
					outf("PAGE_SIZE %lld%s", value, separator);
					break;

				case isc_info_db_size_in_pages:
					outf("Number of DB pages allocated = %lld%s", value, separator);
					break;

				case fb_info_pages_used:
					outf("Number of DB pages used = %lld%s", value, separator);
					break;

				case fb_info_pages_free:
					outf("Number of DB pages free = %lld%s", value, separator);
					break;

				case fb_info_crypt_state:
					outf("%s%s%s", value & fb_info_crypt_encrypted ? "Database encrypted" : "Database not encrypted",
						value & fb_info_crypt_process ? ", crypt thread not complete" : "", separator);
					break;

				case isc_info_sweep_interval:
					outf("Sweep interval = %lld%s", value, separator);
					break;

				case isc_info_forced_writes:
					outf("Forced Writes are %s%s", value == 1 ? "ON" : "OFF", separator);
					break;

				case isc_info_oldest_transaction:
					outf("Transaction - oldest = %llu%s", static_cast<unsigned long long>(value), separator);
					break;

				case isc_info_oldest_active:
					outf("Transaction - oldest active = %llu%s", static_cast<unsigned long long>(value), separator);
					break;

				case isc_info_oldest_snapshot:
					outf("Transaction - oldest snapshot = %llu%s", static_cast<unsigned long long>(value), separator);
					break;

				case isc_info_next_transaction:
					outf("Transaction - Next = %llu%s", static_cast<unsigned long long>(value), separator);
					break;

				case isc_info_base_level:
					outf("Base level = %lld%s", value, separator);
					break;

				case isc_info_limbo:
					outf("Transaction in limbo = %lld%s", value, separator);
					break;

				case isc_info_ods_version:
					s.majorOds = static_cast<unsigned>(value);
					break;

				case isc_info_ods_minor_version:
					outf("ODS = %d.%lld%s", static_cast<int>(s.majorOds), value, separator);
					break;

				case fb_info_wire_crypt:
					if (size)
						outf("Wire crypt plugin: %.*s%s", static_cast<int>(size), reinterpret_cast<const char*>(data),
							separator);
					break;

				case fb_info_protocol_version:
					if (value)
						outf("Protocol version = %lld%s", value, separator);
					else
						outf("Embedded connection%s", separator);
					break;

				case isc_info_creation_date:
					if (size == sizeof(ISC_TIMESTAMP) && !creationDatePrinted)
					{
						ISC_TIMESTAMP ts;
						ts.timestamp_date = static_cast<ISC_DATE>(portableInteger(data, 4));
						ts.timestamp_time = static_cast<ISC_TIME>(portableInteger(data + 4, 4));
						unsigned year, month, day, hours, minutes, seconds, fractions;
						s.lib.util->decodeDate(ts.timestamp_date, &year, &month, &day);
						s.lib.util->decodeTime(ts.timestamp_time, &hours, &minutes, &seconds, &fractions);
						outf("Creation date: %s %d, %d %d:%02d:%02d%s", SHORT_MONTHS[month - 1], day, year, hours,
							minutes, seconds, separator);
					}
					break;

				case fb_info_creation_timestamp_tz:
					if (size == sizeof(ISC_TIMESTAMP))
					{
						ISC_TIMESTAMP_TZ tsz;
						tsz.utc_timestamp.timestamp_date = static_cast<ISC_DATE>(portableInteger(data, 4));
						tsz.utc_timestamp.timestamp_time = static_cast<ISC_TIME>(portableInteger(data + 4, 4));
						tsz.time_zone = static_cast<ISC_USHORT>(portableInteger(data + 8, 4));
						unsigned year, month, day, hours, minutes, seconds, fractions;
						char timeZone[64] = "";
						s.lib.util->decodeTimeStampTz(&s.status, &tsz, &year, &month, &day, &hours, &minutes,
							&seconds, &fractions, sizeof(timeZone), timeZone);

						if (s.errmsg())
							break;

						outf("Creation date: %s %d, %d %d:%02d:%02d %s%s", SHORT_MONTHS[month - 1], day, year, hours,
							minutes, seconds, timeZone, separator);
						creationDatePrinted = true;
					}
					break;

				case fb_info_replica_mode:
					outf("Replica mode: %s%s",
						value == fb_info_replica_none ? "NONE" :
						value == fb_info_replica_read_only ? "READ_ONLY" :
						value == fb_info_replica_read_write ? "READ_WRITE" : "unknown",
						separator);
					break;
			}
		}
	}

	std::string Meta::triggerAction(long long type)
	{
		static const char* const prefixes[] = {"BEFORE", "AFTER"};
		static const char* const suffixes[] = {"", "INSERT", "UPDATE", "DELETE"};
		static const char* const dbTypes[] = {"CONNECT", "DISCONNECT", "TRANSACTION START", "TRANSACTION COMMIT",
			"TRANSACTION ROLLBACK"};
		static const char* const ddlActions[][2] = {{nullptr, nullptr}, {"CREATE", "TABLE"}, {"ALTER", "TABLE"},
			{"DROP", "TABLE"}, {"CREATE", "PROCEDURE"}, {"ALTER", "PROCEDURE"}, {"DROP", "PROCEDURE"},
			{"CREATE", "FUNCTION"}, {"ALTER", "FUNCTION"}, {"DROP", "FUNCTION"}, {"CREATE", "TRIGGER"},
			{"ALTER", "TRIGGER"}, {"DROP", "TRIGGER"}, {"", ""}, {"", ""}, {"", ""}, {"CREATE", "EXCEPTION"},
			{"ALTER", "EXCEPTION"}, {"DROP", "EXCEPTION"}, {"CREATE", "VIEW"}, {"ALTER", "VIEW"}, {"DROP", "VIEW"},
			{"CREATE", "DOMAIN"}, {"ALTER", "DOMAIN"}, {"DROP", "DOMAIN"}, {"CREATE", "ROLE"}, {"ALTER", "ROLE"},
			{"DROP", "ROLE"}, {"CREATE", "INDEX"}, {"ALTER", "INDEX"}, {"DROP", "INDEX"}, {"CREATE", "SEQUENCE"},
			{"ALTER", "SEQUENCE"}, {"DROP", "SEQUENCE"}, {"CREATE", "USER"}, {"ALTER", "USER"}, {"DROP", "USER"},
			{"CREATE", "COLLATION"}, {"DROP", "COLLATION"}, {"ALTER", "CHARACTER SET"}, {"CREATE", "PACKAGE"},
			{"ALTER", "PACKAGE"}, {"DROP", "PACKAGE"}, {"CREATE", "PACKAGE BODY"}, {"DROP", "PACKAGE BODY"},
			{"CREATE", "MAPPING"}, {"ALTER", "MAPPING"}, {"DROP", "MAPPING"}, {"CREATE", "SCHEMA"},
			{"ALTER", "SCHEMA"}, {"DROP", "SCHEMA"}};

		constexpr long long TYPE_MASK = 3LL << 13;
		constexpr long long TYPE_DB = 1LL << 13;
		constexpr long long TYPE_DDL = 2LL << 13;
		constexpr long long DDL_ANY = 0x7FFFFFFFFFFFFFFFLL & ~TYPE_MASK & ~1LL;

		const auto suffix = [&](int slot) { return static_cast<int>(((type + 1) >> (slot * 2 - 1)) & 3); };

		switch (type & TYPE_MASK)
		{
			case 0:
			{
				std::string text = prefixes[(type + 1) & 1];
				text += " ";
				text += suffixes[suffix(1)];

				for (const int slot : {2, 3})
				{
					if (const int value = suffix(slot))
					{
						text += " OR ";
						text += suffixes[value];
					}
				}

				return text;
			}

			case TYPE_DB:
			{
				const auto index = static_cast<std::size_t>(type & ~TYPE_DB);
				return std::string{"ON "} + (index < std::size(dbTypes) ? dbTypes[index] : "");
			}

			case TYPE_DDL:
			{
				std::string text = prefixes[type & 1];

				if ((type & DDL_ANY) == DDL_ANY)
					return text + " ANY DDL STATEMENT";

				bool first = true;

				for (int pos = 1; pos < 64; ++pos)
				{
					if (((1LL << pos) & TYPE_MASK) || (type & (1LL << pos)) == 0)
						continue;

					if (first)
						first = false;
					else
						text += " OR";

					text += " ";

					if (static_cast<std::size_t>(pos) < std::size(ddlActions))
						text += std::string{ddlActions[pos][0]} + " " + ddlActions[pos][1];
					else
						text += "<unknown>";
				}

				return text;
			}

			default:
				return {};
		}
	}
}  // namespace fbq
