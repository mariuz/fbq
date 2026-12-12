// SET PER_TABLE_STATS and SET EXEC_PATH_DISPLAY: what isql prints around a
// statement besides SET STATS.  (The wire statistics are in show.cpp, with
// SHOW WIRE_STATISTICS.)
#include "meta.h"

#include <algorithm>
#include <cstdio>

namespace fbq
{
	namespace
	{
		constexpr unsigned ITEM_COUNT = 8;

		const unsigned char ITEMS[ITEM_COUNT + 1] = {isc_info_read_seq_count, isc_info_read_idx_count,
			isc_info_insert_count, isc_info_update_count, isc_info_delete_count, isc_info_backout_count,
			isc_info_purge_count, isc_info_expunge_count, isc_info_end};

		const char* const ITEM_NAMES[ITEM_COUNT] = {
			" Natural", " Index", " Insert", " Update", " Delete", " Backout", " Purge", " Expunge"};

		unsigned long long portable(const unsigned char* p, unsigned length)
		{
			unsigned long long value = 0;

			for (unsigned i = 0; i < length; ++i)
				value |= static_cast<unsigned long long>(p[i]) << (8 * i);

			return value;
		}
	}  // namespace

	// The counters of every table: remembered before the statement, and
	// after it the difference is printed.
	void Session::perTableGet(bool initial)
	{
		if (initial)
			tableStats.clear();
		else if (!tableStatsInitialized)
			return;

		std::vector<unsigned char> buffer(32 * 1024);
		db->getInfo(&status, sizeof(ITEMS), ITEMS, static_cast<unsigned>(buffer.size()), buffer.data());

		if (errmsg())
			return;

		const unsigned char* p = buffer.data();
		const unsigned char* const end = p + buffer.size();

		while (p < end)
		{
			const unsigned char statId = *p++;

			if (statId == isc_info_end)
				break;

			const auto length = portable(p, 2);
			p += 2;
			const unsigned char* const end2 = p + length;

			while (p < end2)
			{
				const std::pair<unsigned, unsigned> key{static_cast<unsigned>(portable(p, 2)), statId};
				p += 2;
				const long long value = static_cast<int>(portable(p, 4));
				p += 4;

				if (initial)
				{
					if (value)
						tableStats[key] = value;
				}
				else if (const auto found = tableStats.find(key); found != tableStats.end())
				{
					found->second = value - found->second;

					if (found->second == 0)
						tableStats.erase(found);
				}
				else if (value)
					tableStats[key] = value;
			}
		}

		if (!initial)
		{
			perTablePrint();
			tableStats.clear();
		}

		tableStatsInitialized = initial;
	}

	// The names of the tables in the statistics not known yet; the longest
	// name of them all, in characters.
	unsigned Session::perTableNames()
	{
		std::string ids;
		std::size_t lookupCount = 0;
		unsigned maxLength = 0;
		unsigned relId = 0xffff;

		for (const auto& item : tableStats)
		{
			if (relId == item.first.first)
				continue;

			relId = item.first.first;

			if (const auto found = tableNames.find(relId); found != tableNames.end())
			{
				maxLength = std::max(maxLength,
					textCharLength(attCharset, static_cast<unsigned>(found->second.length()), found->second.c_str()));
				continue;
			}

			if (!ids.empty())
				ids += ", ";

			ids += std::to_string(relId);
			++lookupCount;
		}

		if (ids.empty() || !frontendTransaction())
			return maxLength;

		const std::size_t initialCount = tableNames.size();

		const auto fetchNames = [&](const std::string& sql) {
			MetaQuery q{*this, sql};

			while (q.fetch())
			{
				if (q.null(0))
					continue;

				const auto name = nameToString(QName{q.text(1), q.text(2)});
				maxLength = std::max(maxLength,
					textCharLength(attCharset, static_cast<unsigned>(name.length()), name.c_str()));
				tableNames[static_cast<unsigned>(q.num(0)) & 0xffff] = name;
			}
		};

		fetchNames("SELECT RDB$RELATION_ID, RDB$RELATION_NAME, RDB$SCHEMA_NAME FROM SYSTEM.RDB$RELATIONS "
				   "WHERE RDB$RELATION_ID IN (" +
				   ids + ")");

		if (tableNames.size() < initialCount + lookupCount)
		{
			fetchNames("SELECT MON$TABLE_ID, MON$TABLE_NAME, MON$SCHEMA_NAME FROM MON$LOCAL_TEMPORARY_TABLES "
					   "WHERE MON$ATTACHMENT_ID = CURRENT_CONNECTION AND MON$TABLE_ID IN (" +
					   ids + ")");
		}

		return maxLength;
	}

	void Session::perTablePrint()
	{
		if (tableStats.empty())
			return;

		const unsigned maxTableLength = perTableNames();

		diagf("Per table statistics:\n");

		const unsigned lenTable = maxTableLength < 32 ? 32 : (maxTableLength + 3) / 4 * 4;
		constexpr unsigned lenValue = 9;

		std::string h(lenTable, '-');
		h += '+';

		for (unsigned i = 0; i < ITEM_COUNT; ++i)
		{
			h.append(lenValue, '-');
			h += '+';
		}

		diagf("%s\n", h.c_str());

		char cell[512];
		std::snprintf(cell, sizeof(cell), "%-*s|", static_cast<int>(lenTable), " Table name");
		std::string line = cell;

		for (unsigned i = 0; i < ITEM_COUNT; ++i)
		{
			std::snprintf(cell, sizeof(cell), "%-*s|", static_cast<int>(lenValue), ITEM_NAMES[i]);
			line += cell;
		}

		diagf("%s\n", line.c_str());

		line = h;
		unsigned relId = 0xffff;
		std::size_t lenName = 0;

		for (const auto& [key, value] : tableStats)
		{
			if (relId != key.first)
			{
				diagf("%s\n", line.c_str());
				relId = key.first;

				if (const auto found = tableNames.find(relId); found != tableNames.end())
				{
					line.clear();
					textPad(line, attCharset, static_cast<unsigned>(found->second.length()), found->second.c_str(),
						lenTable, false);
					lenName = line.length();
					line += '|';
				}
				else
				{
					// isql keeps the name's length of the row before here
					std::snprintf(cell, sizeof(cell), "%-*d|", static_cast<int>(lenTable), static_cast<int>(relId));
					line = cell;
				}

				for (unsigned i = 0; i < ITEM_COUNT; ++i)
				{
					line.append(lenValue, ' ');
					line += '|';
				}
			}

			for (unsigned i = 0; i < ITEM_COUNT; ++i)
			{
				if (ITEMS[i] == key.second)
				{
					std::snprintf(cell, sizeof(cell), "%*llu", static_cast<int>(lenValue),
						static_cast<unsigned long long>(value));
					const std::string v = cell;
					std::size_t pos = lenName + 1 + (lenValue + 1) * i;
					pos += lenValue - v.length();

					if (pos <= line.length())
						line.replace(pos, v.length(), v);
				}
			}
		}

		// isql's test: the last table is not printed when its id is 0
		if (relId)
		{
			diagf("%s\n", line.c_str());
			diagf("%s\n", h.c_str());
		}
	}

	// SET EXEC_PATH_DISPLAY needs the server to keep the BLR of a statement.
	Session::State Session::execSetDebugCommand()
	{
		if (!db)
			return SKIP;

		const char* const sql =
			execPathDisplay ? "set debug option dsql_keep_blr = true" : "set debug option dsql_keep_blr = false";

		db->execute(&status, nullptr, 0, sql, sqlDialect, nullptr, nullptr, nullptr, nullptr);
		const bool error = failed();
		status.init();

		if (execPathDisplay && error)
		{
			errLine("SET EXEC_PATH_DISPLAY is not supported in this connection.");
			return FAIL;
		}

		return SKIP;
	}

	Session::State Session::setExecPathDisplay(const Command& command)
	{
		if (!command.hasArg || command.arg.empty())
			return ERR;

		if (command.arg == "OFF")
			execPathDisplay = false;
		else if (command.arg == "BLR")
			execPathDisplay = true;
		else
			return ERR;

		return execSetDebugCommand();
	}

	// The execution path of the prepared statement, as BLR text.
	void Session::processExecPath()
	{
		if (!statement)
			return;

		static const unsigned char code[] = {isc_info_sql_exec_path_blr_text};
		std::vector<unsigned char> buffer(65535);
		statement->getInfo(&status, 1, code, static_cast<unsigned>(buffer.size()), buffer.data());

		if (errmsg())
			return;

		std::string path;

		for (const unsigned char* p = buffer.data(); p < buffer.data() + buffer.size();)
		{
			const unsigned char tag = *p++;

			if (tag == code[0])
			{
				const auto length = portable(p, 2);
				p += 2;
				path.assign(reinterpret_cast<const char*>(p), length);
				p += length;
			}
			else if (tag == isc_info_end)
				break;
			else if (tag == isc_info_truncated)
			{
				path = "* error: overflow *\n";
				break;
			}
			else
				path = "* unknown error *\n";
		}

		if (!path.empty())
		{
			diagf("\nExecution path (BLR):\n\n");
			diagChannel->write(path);
		}
	}
}  // namespace fbq
