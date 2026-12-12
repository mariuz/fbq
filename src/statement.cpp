// A statement for the server: prepare, plan, execute, fetch, print.
#include "session.h"

#include <cctype>

#include <cstring>

namespace fbq
{
	namespace
	{
		constexpr const char* COUNTERS = "CurrentMemory, MaxMemory, RealTime, UserTime, Buffers, Reads, Writes, Fetches";

		struct MetadataHolder
		{
			~MetadataHolder()
			{
				if (metadata)
					metadata->release();
			}

			fb::IMessageMetadata* metadata = nullptr;
		};

		bool containsError(const ISC_STATUS* vector, ISC_STATUS code)
		{
			for (const ISC_STATUS* p = vector; *p != isc_arg_end;)
			{
				if (*p == isc_arg_gds && p[1] == code)
					return true;

				p += *p == isc_arg_cstring ? 3 : 2;
			}

			return false;
		}

		const char* sqlTypeName(unsigned type)
		{
			switch (type)
			{
				case SQL_TEXT:
					return "TEXT";
				case SQL_VARYING:
					return "VARYING";
				case SQL_SHORT:
					return "SHORT";
				case SQL_LONG:
					return "LONG";
				case SQL_INT64:
					return "INT64";
				case SQL_FLOAT:
					return "FLOAT";
				case SQL_DOUBLE:
					return "DOUBLE";
				case SQL_DEC16:
					return "DECFLOAT(16)";
				case SQL_DEC34:
					return "DECFLOAT(34)";
				case SQL_INT128:
					return "INT128";
				case SQL_D_FLOAT:
					return "D_FLOAT";
				case SQL_TIMESTAMP:
					return "TIMESTAMP";
				case SQL_TIMESTAMP_TZ:
					return "TIMESTAMP WITH TIME ZONE";
				case SQL_TIMESTAMP_TZ_EX:
					return "EXTENDED TIMESTAMP WITH TIME ZONE";
				case SQL_TYPE_DATE:
					return "SQL DATE";
				case SQL_TYPE_TIME:
					return "TIME";
				case SQL_TIME_TZ:
					return "TIME WITH TIME ZONE";
				case SQL_TIME_TZ_EX:
					return "EXTENDED TIME WITH TIME ZONE";
				case SQL_BLOB:
					return "BLOB";
				case SQL_ARRAY:
					return "ARRAY";
				case SQL_QUAD:
					return "QUAD";
				case SQL_BOOLEAN:
					return "BOOLEAN";
				case SQL_NULL:
					return "NULL";
				default:
					return "*unknown*";
			}
		}

		std::string rtrim(std::string text)
		{
			while (!text.empty() && text.back() == ' ')
				text.pop_back();

			return text;
		}
	}  // namespace

	bool Session::describe(fb::IMessageMetadata* metadata, std::vector<Column>& columns)
	{
		const unsigned count = metadata->getCount(&status);

		if (failed())
			return false;

		columns.resize(count);

		for (unsigned i = 0; i < count; ++i)
		{
			auto& column = columns[i];
			column.field = metadata->getField(&status, i);
			column.relation = metadata->getRelation(&status, i);
			column.owner = metadata->getOwner(&status, i);
			column.alias = metadata->getAlias(&status, i);
			column.subType = metadata->getSubType(&status, i);
			column.scale = metadata->getScale(&status, i);
			column.type = metadata->getType(&status, i);
			column.length = metadata->getLength(&status, i);
			column.charSet = metadata->getCharSet(&status, i) & 0xff;  // without the collation
			column.nullable = metadata->isNullable(&status, i);
			column.nullOffset = metadata->getNullOffset(&status, i);
			column.offset = metadata->getOffset(&status, i);
			column.isDbKey = column.field.compare(0, 6, "DB_KEY") == 0;

			if (failed())
				return false;
		}

		return true;
	}

	// The names of the character sets, for SET SQLDA_DISPLAY.
	const std::string& Session::charsetToString(unsigned id)
	{
		static const std::string unknown = "*unknown*";

		const auto find = [&]() -> const std::string* {
			for (const auto& [charsetId, name] : charsetNames)
			{
				if (charsetId == id)
					return &name;
			}

			return nullptr;
		};

		if (const auto* name = find())
			return *name;

		if (charsetNamesLoaded || !db)
			return unknown;

		charsetNamesLoaded = true;

		const char* const sql = majorOds >= 14 ?
			"select cast(rdb$character_set_id as integer), cast(rdb$character_set_name as char(252) character set utf8), "
			"cast(rdb$schema_name as char(252) character set utf8) from system.rdb$character_sets" :
			"select cast(rdb$character_set_id as integer), cast(rdb$character_set_name as char(252) character set utf8), "
			"cast('' as char(252) character set utf8) from rdb$character_sets";

		fb::ITransaction* transaction = db->startTransaction(&status, 0, nullptr);

		if (errmsg())
			return unknown;

		fb::IResultSet* cursor =
			db->openCursor(&status, transaction, 0, sql, 3, nullptr, nullptr, nullptr, nullptr, 0);

		if (!errmsg())
		{
			MetadataHolder holder;
			holder.metadata = cursor->getMetadata(&status);

			if (!errmsg())
			{
				std::vector<unsigned char> row(holder.metadata->getMessageLength(&status));
				const unsigned offsets[] = {holder.metadata->getOffset(&status, 0), holder.metadata->getOffset(&status, 1),
					holder.metadata->getOffset(&status, 2)};
				const unsigned lengths[] = {0, holder.metadata->getLength(&status, 1), holder.metadata->getLength(&status, 2)};

				while (cursor->fetchNext(&status, row.data()) == fb::IStatus::RESULT_OK)
				{
					int charsetId;
					std::memcpy(&charsetId, row.data() + offsets[0], sizeof(charsetId));
					const auto name = rtrim(std::string(reinterpret_cast<const char*>(row.data() + offsets[1]), lengths[1]));
					const auto schema =
						rtrim(std::string(reinterpret_cast<const char*>(row.data() + offsets[2]), lengths[2]));

					auto text = nameToString(schema);

					if (!text.empty() && !name.empty())
						text += ".";

					text += nameToString(name);
					charsetNames.emplace_back(static_cast<unsigned>(charsetId), std::move(text));
				}

				errmsg();
			}

			cursor->close(&status);
		}

		transaction->commit(&status);
		status.init();

		if (const auto* name = find())
			return *name;

		return unknown;
	}

	// SET SQLDA_DISPLAY: the description of a message.
	void Session::printMessage(fb::IMessageMetadata* metadata, const char* direction)
	{
		const unsigned count = metadata->getCount(&status);
		outf("\n%sPUT message field count: %d\n", direction, count);

		for (unsigned i = 0; i < count; ++i)
		{
			const unsigned type = metadata->getType(&status, i);
			const int subType = metadata->getSubType(&status, i);
			const bool nullable = metadata->isNullable(&status, i);
			const int scale = metadata->getScale(&status, i);
			const unsigned length = metadata->getLength(&status, i);

			outf("%02d: sqltype: %d %s %sscale: %d subtype: %d len: %d", i + 1, type, sqlTypeName(type),
				nullable ? "Nullable " : "", scale, subType, length);

			if (type == SQL_TEXT || type == SQL_VARYING || (type == SQL_BLOB && subType == 1))
			{
				const unsigned charSet = metadata->getCharSet(&status, i) & 0xff;
				outf(" charset: %d %s", charSet, charsetToString(charSet).c_str());
			}

			const std::string schema = majorOds >= 14 ? metadata->getSchema(&status, i) : "";
			const std::string field = metadata->getField(&status, i);
			const std::string alias = metadata->getAlias(&status, i);
			const std::string relation = metadata->getRelation(&status, i);
			const std::string owner = metadata->getOwner(&status, i);

			out("\n");
			outf("  :  name: %s  alias: %s\n", field.c_str(), alias.c_str());
			outf("  : table: %s  schema: %s  owner: %s\n", relation.c_str(), schema.c_str(), owner.c_str());
		}
	}

	// SET PLAN: failing to get the plan is not an error of the statement.
	void Session::processPlan()
	{
		if (!statement)
			return;

		const char* text = statement->getPlan(&status, explainPlan ? FB_TRUE : FB_FALSE);

		if (errmsg())
			return;

		warning();

		if (text)
			diagf("%s\n", text);
	}

	// SET COUNT: the rows an INSERT, UPDATE or DELETE touched; -1 for the rest.
	long long Session::recordCount(unsigned statementType)
	{
		if (!statement)
			return -1;

		if (statementType != isc_info_sql_stmt_update && statementType != isc_info_sql_stmt_delete &&
			statementType != isc_info_sql_stmt_insert)
		{
			return -1;
		}

		const unsigned char items[] = {isc_info_sql_records};
		unsigned char buffer[33] = {};
		statement->getInfo(&status, sizeof(items), items, sizeof(buffer), buffer);

		if (errmsg())
			return -1;

		if (buffer[0] != isc_info_sql_records)
			return -1;

		long long total = 0;
		const unsigned char* p = buffer + 3;

		while (*p != isc_info_end && p < buffer + sizeof(buffer) - 3)
		{
			const unsigned char what = *p++;
			const unsigned length = p[0] | (static_cast<unsigned>(p[1]) << 8);
			p += 2;
			unsigned value = 0;

			for (unsigned i = 0; i < length && i < 4; ++i)
				value |= static_cast<unsigned>(p[i]) << (8 * i);

			p += length;

			if (what != isc_info_req_select_count)
				total += value;
		}

		return total;
	}

	// SET STATS
	bool Session::printPerformance(const ISC_INT64* before)
	{
		ISC_INT64 after[8];
		lib.util->getPerfCounters(&status, db, COUNTERS, after);

		if (errmsg())
			return false;

		const long long realTime = after[2] - before[2];
		const long long cpu = after[3] - before[3];

		diagf("Current memory = %lld\nDelta memory = %lld\nMax memory = %lld\nElapsed time = %lld.%.3lld sec\n"
			  "Cpu = %lld.%.3lld sec\nBuffers = %lld\nReads = %lld\nWrites = %lld\nFetches = %lld",
			static_cast<long long>(after[0]), static_cast<long long>(after[0] - before[0]),
			static_cast<long long>(after[1]), realTime / 1000, realTime % 1000, cpu / 1000, cpu % 1000,
			static_cast<long long>(after[4]), static_cast<long long>(after[5] - before[5]),
			static_cast<long long>(after[6] - before[6]), static_cast<long long>(after[7] - before[7]));
		diagf("\n");
		return true;
	}

	// INSERT, UPDATE, DELETE or MERGE as the first word, and neither RETURNING
	// (rows to print) nor a parameter anywhere: a statement that is certain
	// to return nothing.  The test errs on the side of "no".
	static bool isPlainDml(const std::string& text)
	{
		std::size_t pos = 0;

		while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
			++pos;

		std::size_t end = pos;

		while (end < text.size() && std::isalpha(static_cast<unsigned char>(text[end])))
			++end;

		std::string word = text.substr(pos, end - pos);

		for (auto& c : word)
			c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

		if (word != "INSERT" && word != "UPDATE" && word != "DELETE" && word != "MERGE")
			return false;

		if (end == text.size() || !std::isspace(static_cast<unsigned char>(text[end])))
			return false;

		static const char returning[] = "RETURNING";

		for (std::size_t i = end; i < text.size(); ++i)
		{
			if (text[i] == '?')
				return false;

			if ((text[i] == 'R' || text[i] == 'r') && i + 9 <= text.size())
			{
				std::size_t k = 0;

				while (k < 9 && std::toupper(static_cast<unsigned char>(text[i + k])) == returning[k])
					++k;

				if (k == 9)
					return false;
			}
		}

		return true;
	}

	Session::State Session::processStatement(const std::string& text)
	{
		State ret = CONT;

		// After a commit or a rollback there is no transaction.
		if (!startUserTransaction())
			return ERR;

		if (autoDdl && !startDdlTransaction())
			return ERR;

		ISC_INT64 before[8] = {};

		if (stats)
		{
			lib.util->getPerfCounters(&status, db, COUNTERS, before);

			if (errmsg())
				return ERR;
		}

		if (perTableStats)
			perTableGet(true);

		WireStats wire;

		if (wireStats)
			getWireStats(wire, true);

		// What isql prints after the statement: SET STATS, PER_TABLE_STATS
		// and WIRE_STATS.
		const auto finishStats = [&](bool withWire = true) {
			if (stats && !printPerformance(before))
				ret = ERR;

			if (perTableStats)
				perTableGet(false);

			if (wireStats && withWire)
				printWireStats(wire, false);
		};

		// Prepared in the DDL transaction, which sees the newest metadata.
		fb::ITransaction* const prepareTransaction = autoDdl ? ddlTransaction : userTransaction;

		if (statement)
		{
			statement->free(&status);

			if (errmsg())
				return SKIP;

			statement = nullptr;
		}

		// A plain INSERT, UPDATE, DELETE or MERGE has nothing to show but its
		// errors: one round trip (execute immediate) instead of two (prepare,
		// execute), as long as no option asks for something of the prepared
		// statement.
		if (fastDml && isPlainDml(text) && !plan && !planOnly && !count && !sqldaDisplay && !stats &&
			!perTableStats && !wireStats && !execPathDisplay && !statementTimeout && !autoTerm && sqlDialect == 3)
		{
			db->execute(&status, userTransaction, 0, text.c_str(), sqlDialect, nullptr, nullptr, nullptr, nullptr);

			if (errmsg())
				ret = ERR;

			warning();
			return ret;
		}

		unsigned flags = fb::IStatement::PREPARE_PREFETCH_METADATA;

		if (plan)
		{
			flags |= explainPlan ? fb::IStatement::PREPARE_PREFETCH_DETAILED_PLAN :
								   fb::IStatement::PREPARE_PREFETCH_LEGACY_PLAN;
		}

		if (autoTerm)
			flags |= fb::IStatement::PREPARE_REQUIRE_SEMICOLON;

		statement = db->prepare(&status, prepareTransaction, 0, text.c_str(), sqlDialect, flags);

		if (failed())
		{
			statement = nullptr;

			if (autoTerm && containsError(status.getErrors(), isc_command_end_err2))
				return TRUNCATED;

			if (sqlDialect == 2 && inputFile)
				outf("\n**** Error preparing statement:\n\n%s\n", text.c_str());

			errmsg();
			return ERR;
		}

		warning();

		if (statementTimeout)
		{
			statement->setTimeout(&status, statementTimeout);

			if (failed())
			{
				if (status.getErrors()[1] == isc_interface_version_too_old)
				{
					statementTimeout = 0;
					out("Timeouts are not supported by server\n");
				}
				else
				{
					errmsg();
					return ERR;
				}
			}
		}

		const unsigned statementType = statement->getType(&status);

		if (failed())
		{
			errmsg();
			return ERR;
		}

		if (!statementType)
		{
			out("Statement type is not recognized\n");
			return ERR;
		}

		warning();

		if (sqldaDisplay)
		{
			const bool canHaveParameters =
				statementType == isc_info_sql_stmt_select || statementType == isc_info_sql_stmt_insert ||
				statementType == isc_info_sql_stmt_update || statementType == isc_info_sql_stmt_delete ||
				statementType == isc_info_sql_stmt_exec_procedure ||
				statementType == isc_info_sql_stmt_select_for_upd || statementType == isc_info_sql_stmt_get_segment;

			if (canHaveParameters)
			{
				MetadataHolder input;
				input.metadata = statement->getInputMetadata(&status);

				if (errmsg())
					return ERR;

				warning();
				printMessage(input.metadata, "IN");
			}
		}

		const bool isSelectable =
			statementType == isc_info_sql_stmt_select || statementType == isc_info_sql_stmt_select_for_upd ||
			statementType == isc_info_sql_stmt_exec_procedure || statementType == isc_info_sql_stmt_get_segment;

		// The plan of everything but DDL, now.
		if (plan && statementType != isc_info_sql_stmt_ddl && statementType != isc_info_sql_stmt_set_generator)
		{
			processPlan();

			if (explainCommand)
				finishStats(false);

			if (planOnly && (!isSelectable || explainCommand))
				return ret;
		}

		if (execPathDisplay)
			processExecPath();

		// Not a select: execute it and be done.
		if (!isSelectable && !planOnly)
		{
			// Under SET AUTODDL, DDL has its own transaction, committed at once.
			if (autoDdl && (statementType == isc_info_sql_stmt_ddl || statementType == isc_info_sql_stmt_set_generator))
			{
				statement->execute(&status, ddlTransaction, nullptr, nullptr, nullptr, nullptr);
				statementTimeout = 0;

				if (errmsg())
					ret = ERR;
				else
					warning();

				// DDL that is no syntax error fails only at commit time.
				if (!commit(ddlTransaction))
					ret = ERR;

				warning();
				finishStats();
				return ret;
			}

			if (statementType == isc_info_sql_stmt_start_trans)
			{
				if (newTransaction(text) == FAIL)
					return ERR;

				finishStats();
				return ret;
			}

			userTransaction = statement->execute(&status, userTransaction, nullptr, nullptr, nullptr, nullptr);
			statementTimeout = 0;

			if (errmsg())
				ret = ERR;

			warning();

			// A commit or a rollback ends the DDL transaction too.
			if (statementType == isc_info_sql_stmt_commit || statementType == isc_info_sql_stmt_rollback)
			{
				if (ddlTransaction && !commit(ddlTransaction))
					ret = ERR;
			}

			if (count)
			{
				const long long records = recordCount(statementType);

				if (records >= 0)
					outf("Records affected: %lld\n", records);
			}

			finishStats();
			return ret;
		}

		MetadataHolder message;
		message.metadata = statement->getOutputMetadata(&status);

		if (errmsg())
			return ERR;

		warning();

		std::vector<Column> columns;

		if (!describe(message.metadata, columns))
		{
			errmsg();
			return ERR;
		}

		if (sqldaDisplay)
			printMessage(message.metadata, "OUT");

		if (planOnly)
			return ret;

		const unsigned bufferLength = message.metadata->getMessageLength(&status);

		if (errmsg())
			return ERR;

		if (rowBuffer.size() < bufferLength)
			rowBuffer.resize(bufferLength);

		unsigned char* const buffer = rowBuffer.data();

		computeWidths(columns);

		std::string line, header, underline;

		if (heading)
			makeHeader(columns, header, underline);

		const bool printHead = !list && heading;

		// EXECUTE PROCEDURE and friends: one row, straight from the execute.
		if (statementType == isc_info_sql_stmt_exec_procedure)
		{
			statement->execute(&status, userTransaction, nullptr, nullptr, message.metadata, buffer);
			statementTimeout = 0;

			if (errmsg())
				ret = ERR;
			else if (!columns.empty())
			{
				out("\n");

				if (printHead)
				{
					out(header);
					out("\n");
					out(underline);
					out("\n");
				}

				printLine(columns, buffer, line);
				out("\n");
			}
		}
		else
		{
			fb::IResultSet* cursor =
				statement->openCursor(&status, userTransaction, nullptr, nullptr, message.metadata, 0);
			statementTimeout = 0;

			if (errmsg())
				return ERR;

			warning();

			unsigned long lines;

			for (lines = 0; !interruptFlag && !abortFlag; ++lines)
			{
				if (maxRows != 0 && lines >= maxRows)
					break;

				if (cursor->fetchNext(&status, buffer) == fb::IStatus::RESULT_NO_DATA)
					break;

				// The header again every page.
				if (printHead && ((pageLength && lines % pageLength == 0) || (!pageLength && !lines)))
				{
					out("\n");
					out(header);
					out("\n");
					out(underline);
					out("\n");
				}

				if (!lines && !printHead)
					out("\n");

				if (errmsg())
				{
					ret = ERR;
					break;
				}

				ret = printLine(columns, buffer, line);
			}

			if (lines)
				out("\n");

			if (count)
				outf("Records affected: %lu\n", lines);

			cursor->close(&status);

			if (errmsg())
				return ERR;
		}

		finishStats();
		return ret;
	}
}  // namespace fbq
