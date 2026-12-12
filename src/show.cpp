// SHOW: what isql's show.epp prints, read with SQL instead of GDML.
#include "show.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace fbq
{
	namespace
	{
		constexpr const char* USER_OR_NULL = "(rdb$system_flag <> 1 or rdb$system_flag is null)";

		// isql reads past the end of its table of 20 names for the newer
		// types.  What the installed binary finds there was observed for 37
		// (the condition of a partial index: a null pointer, printed "(null)")
		// and 40 (a package constant: "DECIMAL", the table of numeric sub
		// types follows in memory); 38 and 39 are inferred from that layout.
		const char* objectTypeName(long long type)
		{
			static const char* const beyond[] = {"UNKNOWN", "NUMERIC", "DECIMAL"};

			if (type >= 0 && type < 20)
				return OBJECT_TYPES[type];

			return type >= 38 && type <= 40 ? beyond[type - 38] : "(null)";
		}

		bool schemaMatches(const QName& asked, const std::string& schema)
		{
			return asked.schema.empty() || asked.schema == schema;
		}

		// isql holds a CHAR column in a C buffer of the column's size, and
		// prints some of them as they are, padded to 63 characters.
		std::string rawName(const std::string& text)
		{
			std::string padded = text;

			if (padded.size() < 63)
				padded.resize(63, ' ');

			return padded;
		}
	}  // namespace

	Session::State Session::showCommand(const Command& command)
	{
		if (db && !frontendTransaction())
			return FAIL;

		Show show{*this};
		const State ret = show.run(command);

		if (feTransaction)
			commit(feTransaction);

		return ret;
	}

	Show::State Show::run(const Command& command)
	{
		if (command.show != Command::SHOW_SQL_DIALECT && command.show != Command::SHOW_VERSION)
		{
			if (!s.dbCheck())
				return Session::ERR;
		}

		const QName name{command.object, command.schema, command.package};
		const QName* const optName = command.hasName ? &name : nullptr;
		const char* key = nullptr;
		QName notFoundName;
		State ret = Session::SKIP;

		const auto notFound = [&](const char* withName, const char* without) {
			if (ret == Session::OBJECT_NOT_FOUND)
			{
				if (optName)
				{
					key = withName;
					notFoundName = name;
				}
				else
					key = without;
			}
		};

		// Is there an object of that name (in that schema, if one is given)?
		const auto exists = [&](const char* table, const char* column, const char* more = "") {
			MetaQuery q{s, std::string{"select rdb$schema_name from system."} + table + " where " + column + " = " +
							   lit(name.object) + more, true};

			while (q.fetch())
			{
				if (schemaMatches(name, q.text(0)))
					return true;
			}

			return false;
		};

		switch (command.show)
		{
			case Command::SHOW_OPTIONS:
				out("Valid options are:\n");
				showOptions();
				return Session::ERR;

			case Command::SHOW_CHECKS:
				ret = showCheck(optName);

				if (ret == Session::OBJECT_NOT_FOUND)
				{
					if (optName)
					{
						if (exists("rdb$relations", "rdb$relation_name"))
							key = "There are no check constraints on table %s in this database";

						notFoundName = name;
					}

					if (!key)
						key = "There is no table %s in this database";
				}
				break;

			case Command::SHOW_COLLATIONS:
				ret = showCollations(optName, 0, nullptr, false);
				notFound("There is no collation %s in this database",
					"There are no user-defined collations in this database");
				break;

			case Command::SHOW_COMMENTS:
				ret = showComments(false, nullptr);

				if (ret == Session::OBJECT_NOT_FOUND)
					key = "There are no comments for objects in this database";
				break;

			case Command::SHOW_CONSTANTS:
				ret = showConstants(optName, nullptr);
				notFound("There are no constant %s in this database", "There are no constants in this database");
				break;

			case Command::SHOW_DATABASE:
				showDb();
				break;

			case Command::SHOW_DEPENDENCIES:
				ret = showDependencies(optName);

				if (ret == Session::OBJECT_NOT_FOUND)
				{
					key = "No dependencies for %s were found";
					notFoundName = name;
				}
				break;

			case Command::SHOW_DOMAINS:
				ret = showDomains(optName);
				notFound("There is no domain %s in this database", "There are no domains in this database");
				break;

			case Command::SHOW_EXCEPTIONS:
				ret = showExceptions(optName);
				notFound("There is no exception %s in this database", "There are no exceptions in this database");
				break;

			case Command::SHOW_FILTERS:
				ret = showFilters(optName);
				notFound("There is no filter %s in this database", "There are no filters in this database");
				break;

			case Command::SHOW_FUNCTIONS:
				ret = showFunctions(optName, false, nullptr);
				notFound("There is no user-defined function %s in this database",
					"There are no user-defined functions in this database");
				break;

			case Command::SHOW_GENERATORS:
				ret = showGenerators(optName);
				notFound("There is no generator %s in this database", "There are no generators in this database");
				break;

			case Command::SHOW_GRANTS:
				if (optName)
					ret = showGrants(optName, "", obj_any, nullptr);
				else
					ret = listGrants(false, "");

				if (ret == Session::OBJECT_NOT_FOUND)
				{
					if (optName)
					{
						if (exists("rdb$relations", "rdb$relation_name"))
							key = "There is no privilege granted on table %s in this database";
						else if (exists("rdb$procedures", "rdb$procedure_name", " and rdb$package_name is null"))
							key = "There is no privilege granted on stored procedure %s in this database";
						else
						{
							if (name.schema.empty())
							{
								MetaQuery q{s, "select first 1 rdb$role_name from system.rdb$roles "
											   "where rdb$role_name = " + lit(name.object), true};

								if (q.fetch())
									key = "There is no membership privilege granted on %s in this database";
							}

							if (key)
								;
							else if (exists("rdb$functions", "rdb$function_name", " and rdb$package_name is null"))
								key = "There is no privilege granted on function %s in this database";
							else if (exists("rdb$generators", "rdb$generator_name"))
								key = "There is no privilege granted on generator %s in this database";
							else if (exists("rdb$exceptions", "rdb$exception_name"))
								key = "There is no privilege granted on exception %s in this database";
							else if (exists("rdb$fields", "rdb$field_name"))
								key = "There is no privilege granted on domain %s in this database";
							else if (exists("rdb$character_sets", "rdb$character_set_name"))
								key = "There is no privilege granted on character set %s in this database";
							else if (exists("rdb$collations", "rdb$collation_name"))
								key = "There is no privilege granted on collation %s in this database";
							else if (exists("rdb$packages", "rdb$package_name"))
								key = "There is no privilege granted on package %s in this database";
							else
								key = "There is no metadata object %s in this database";
						}

						notFoundName = name;
					}
					else
						key = "There is no privilege granted in this database";
				}
				break;

			case Command::SHOW_INDEXES:
				ret = showIndices(optName);

				if (ret == Session::OBJECT_NOT_FOUND)
				{
					if (optName)
					{
						if (exists("rdb$relations", "rdb$relation_name"))
							key = "There are no indices on table %s in this database";
						else
							key = "There is no table or index %s in this database";

						notFoundName = name;
					}
					else
						key = "There are no indices in this database";
				}
				break;

			case Command::SHOW_MAPPINGS:
				ret = showMaps(false, optName ? &name.object : nullptr);
				notFound("There is no mapping %s in this database", "There are no mappings in this database");
				break;

			case Command::SHOW_PACKAGES:
				ret = showPackages(optName, false, nullptr);
				notFound("There is no package %s in this database", "There are no packages in this database");
				break;

			case Command::SHOW_PROCEDURES:
				ret = showProc(optName, false, nullptr);
				notFound("There is no stored procedure %s in this database",
					"There are no stored procedures in this database");
				break;

			case Command::SHOW_PUBLICATIONS:
				ret = showPublications(optName, false, nullptr);
				notFound("There is no publication %s in this database", "There is no publications in this database");
				break;

			case Command::SHOW_ROLES:
				ret = showRole(optName, false, nullptr);
				notFound("There is no role %s in this database", "There are no roles in this database");
				break;

			case Command::SHOW_SCHEMAS:
				ret = showSchemas(optName, false, nullptr);
				notFound("There is no schema %s in this database", "There are no schemas in this database");
				break;

			case Command::SHOW_SECCLASSES:
				ret = showSecClass(optName, command.detail);
				notFound("There are no security classes for %s", "There is no database-wide security class");
				break;

			case Command::SHOW_SQL_DIALECT:
				ret = showDialect();
				break;

			case Command::SHOW_SYSTEM:
				switch (command.objectType)
				{
					case obj_schema:
						showSchemas(nullptr, true, nullptr);
						break;
					case obj_collation:
						showCollations(nullptr, 1, nullptr, false);
						break;
					case obj_udf:
						showFunctions(nullptr, true, nullptr);
						break;
					case obj_relation:
						showAllTables(1);
						break;
					case obj_sql_role:
						showRole(nullptr, true, nullptr);
						break;
					case obj_procedure:
						showProc(nullptr, true, nullptr);
						break;
					case obj_package_header:
						showPackages(nullptr, true, nullptr);
						break;
					case obj_publication:
						showPublications(nullptr, true, nullptr);
						break;
					default:
						showSchemas(nullptr, true, "Schemas:");
						out("Tables:\n");
						showAllTables(1);
						showFunctions(nullptr, true, "Functions:");
						showProc(nullptr, true, "Procedures:");
						showPackages(nullptr, true, "Packages:");
						showCollations(nullptr, 1, "Collations:", true);
						showRole(nullptr, true, "Roles:");
						showPublications(nullptr, true, "Publications:");
						break;
				}
				break;

			case Command::SHOW_TABLES:
				if (optName)
				{
					ret = showTable(name, false);

					if (ret == Session::OBJECT_NOT_FOUND)
					{
						key = "There is no table %s in this database";
						notFoundName = name;
					}
				}
				else
				{
					ret = showAllTables(0);

					if (ret == Session::OBJECT_NOT_FOUND)
						key = "There are no tables in this database";
				}
				break;

			case Command::SHOW_TRIGGERS:
				ret = showTrigger(optName, true, true);
				notFound("There is no trigger %s in this database", "There are no triggers in this database");
				break;

			case Command::SHOW_USERS:
				ret = showUsers();

				if (ret == Session::OBJECT_NOT_FOUND)
					key = "There are no connected users";
				break;

			case Command::SHOW_VERSION:
				ret = s.showVersion();
				break;

			case Command::SHOW_VIEWS:
				if (optName)
				{
					ret = showTable(name, true);

					if (ret == Session::OBJECT_NOT_FOUND)
					{
						key = "There is no view %s in this database";
						notFoundName = name;
					}
				}
				else
				{
					ret = showAllTables(-1);

					if (ret == Session::OBJECT_NOT_FOUND)
						key = "There are no views in this database";
				}
				break;

			case Command::SHOW_WIRE_STATS:
				ret = showWireStats();
				break;
		}

		if (ret == Session::OBJECT_NOT_FOUND && key)
		{
			char text[1024];
			std::snprintf(text, sizeof(text), key, nameToString(notFoundName).c_str());
			s.errLine(text);
		}

		return ret;
	}

	// isql's OptionsBase::showCommands: by first letter, three to a line,
	// the part that may be left out in lower case.
	void Show::showOptions()
	{
		struct Option
		{
			const char* text;
			unsigned abbreviation;
		};

		static const Option options[] = {
			{"ROLES", 4}, {"TABLES", 5}, {"VIEWS", 4}, {"SYSTEM", 3}, {"INDEXES", 3}, {"INDICES", 0},
			{"DOMAINS", 6}, {"EXCEPTIONS", 5}, {"FILTERS", 6}, {"FUNCTIONS", 4}, {"GENERATORS", 3},
			{"SEQUENCES", 3}, {"GRANTS", 5}, {"PROCEDURES", 4}, {"TRIGGERS", 4}, {"CHECKS", 5}, {"DB", 0},
			{"DATABASE", 0}, {"COMMENTS", 7}, {"DEPENDENCY", 5}, {"DEPENDENCIES", 5}, {"COLLATES", 7},
			{"COLLATIONS", 9}, {"SECCLASSES", 6}, {"USERS", 0}, {"PACKAGES", 4}, {"SCHEMAS", 4},
			{"MAPPINGS", 3}, {"PUBLICATIONS", 3}, {"WIRE_STATISTICS", 9}, {"WIRE_STATS", 10},
		};

		int newline = 0;

		for (char cap = 'A'; cap <= 'Z'; ++cap)
		{
			for (const auto& option : options)
			{
				if (option.text[0] != cap)
					continue;

				std::string text = option.text;

				if (option.abbreviation)
				{
					for (std::size_t i = option.abbreviation; i < text.size(); ++i)
					{
						if (text[i] >= 'A' && text[i] <= 'Z')
							text[i] = static_cast<char>(text[i] - 'A' + 'a');
					}
				}

				if (text.size() < 25)
					text.resize(25, ' ');

				s.pendingOut += text;

				if (newline == 2)
				{
					s.pendingOut += "\n";
					newline = 0;
				}
				else
					++newline;
			}
		}

		if (newline)
			s.pendingOut += "\n";
	}

	Show::State Show::showAllTables(int sysFlag)
	{
		bool first = true;

		MetaQuery q{s, sysFlag == -1 ?
						   std::string{"select rdb$relation_name, rdb$schema_name, cast(null as char(1)) "
									   "from system.rdb$relations where rdb$view_blr is not null "
									   "order by rdb$schema_name, rdb$relation_name"} :
						   "select rdb$relation_name, rdb$schema_name, rdb$package_name from system.rdb$relations "
						   "where rdb$system_flag = " + std::to_string(sysFlag) +
							   " and rdb$view_blr is null order by rdb$schema_name, rdb$package_name, rdb$relation_name"};

		while (q.fetch())
		{
			first = false;
			outf("%s\n", nameToString(QName{q.text(0), q.text(1), q.text(2)}).c_str());
		}

		if (q.failed())
			return Session::ERR;

		if (!first)
		{
			out("\n");
			return Session::SKIP;
		}

		return Session::OBJECT_NOT_FOUND;
	}

	void Show::showCharsets(int charSetId, int collation)
	{
		MetaQuery q{s, "select cst.rdb$character_set_name, cst.rdb$schema_name, col.rdb$collation_name, "
					   "col.rdb$schema_name, cst.rdb$default_collate_name, cst.rdb$default_collate_schema_name "
					   "from system.rdb$collations col join system.rdb$character_sets cst "
					   "on col.rdb$character_set_id = cst.rdb$character_set_id where col.rdb$collation_id = " +
						   std::to_string(collation) + " and cst.rdb$character_set_id = " + std::to_string(charSetId)};

		while (q.fetch())
		{
			const QName charSetName{q.text(0), q.text(1)};
			const QName collationName{q.text(2), q.text(3)};
			const QName defaultCollation{q.text(4), q.text(5)};

			if (defaultCollation == collationName && charSetName == collationName)
				outf(" CHARACTER SET %s", nameToString(charSetName).c_str());
			else
			{
				outf(" CHARACTER SET %s COLLATE %s", nameToString(charSetName).c_str(),
					nameToString(collationName).c_str());
			}
		}
	}

	Show::State Show::showCheck(const QName* name)
	{
		if (!name)
			return Session::ERR;

		bool first = true;

		MetaQuery q{s, "select chk.rdb$constraint_name, chk.rdb$schema_name, trg.rdb$trigger_source "
					   "from system.rdb$triggers trg join system.rdb$check_constraints chk "
					   "on trg.rdb$schema_name is not distinct from chk.rdb$schema_name "
					   "and trg.rdb$trigger_name = chk.rdb$trigger_name "
					   "where trg.rdb$trigger_type = 1 and trg.rdb$system_flag = 3 and trg.rdb$relation_name = " +
						   lit(name->object) + " order by chk.rdb$schema_name, chk.rdb$constraint_name"};

		while (q.fetch())
		{
			if (!schemaMatches(*name, q.text(1)))
				continue;

			first = false;
			outf("CONSTRAINT %s:\n  ", nameToString(q.text(0)).c_str());

			if (!q.null(2))
				printBlob(q.blob(2));

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showCollations(const QName* name, int sysFlag, const char* msg, bool compact)
	{
		bool found = false;

		MetaQuery q{s, "select cl.rdb$collation_name, cl.rdb$schema_name, cl.rdb$system_flag, "
					   "cs.rdb$character_set_name, cs.rdb$schema_name, cl.rdb$base_collation_name, "
					   "cl.rdb$collation_attributes, cl.rdb$specific_attributes "
					   "from system.rdb$collations cl join system.rdb$character_sets cs "
					   "on cs.rdb$character_set_id = cl.rdb$character_set_id "
					   "order by cl.rdb$schema_name, cl.rdb$collation_name"};

		while (q.fetch())
		{
			const QName collationName{q.text(0), q.text(1)};
			const bool system = !q.null(2) && q.num(2) != 0;

			if (!(name ? collationName == *name || (name->schema.empty() && name->object == collationName.object) :
						 (system && sysFlag != 0) || (!system && sysFlag != 1)))
			{
				continue;
			}

			if (!found)
			{
				found = true;

				if (msg)
					outf("%s\n", msg);
			}

			if (compact)
			{
				outf("%s\n", nameToString(collationName).c_str());
				continue;
			}

			out(nameToString(collationName));
			outf(", CHARACTER SET %s", nameToString(QName{q.text(3), q.text(4)}).c_str());

			if (!q.null(5))
				outf(", FROM EXTERNAL ('%s')", q.text(5).c_str());

			if (!q.null(6))
			{
				if (q.num(6) & 1)
					out(", PAD SPACE");

				if (q.num(6) & 2)
					out(", CASE INSENSITIVE");

				if (q.num(6) & 4)
					out(", ACCENT INSENSITIVE");
			}

			if (!q.null(7))
			{
				out(", '");
				printBlob(q.blob(7));
				out("'");
			}

			if (system)
				out(", SYSTEM");

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		if (!found)
			return Session::OBJECT_NOT_FOUND;

		out("\n");
		return Session::SKIP;
	}

	void Show::showDb()
	{
		static const unsigned char dbItems[] = {isc_info_page_size, isc_info_db_size_in_pages, fb_info_pages_used,
			fb_info_pages_free, isc_info_sweep_interval, isc_info_limbo, isc_info_forced_writes,
			isc_info_oldest_transaction, isc_info_oldest_active, isc_info_oldest_snapshot, isc_info_next_transaction,
			isc_info_ods_version, isc_info_ods_minor_version, fb_info_crypt_state, fb_info_protocol_version,
			fb_info_wire_crypt, fb_info_creation_timestamp_tz, isc_info_creation_date, fb_info_replica_mode,
			isc_info_end};

		outf("Database: %s\n", s.dbName.c_str());

		{
			MetaQuery q{s, "select rdb$owner_name from system.rdb$relations "
						   "where rdb$schema_name = 'SYSTEM' and rdb$relation_name = 'RDB$DATABASE' "
						   "and rdb$owner_name is not null"};

			while (q.fetch())
				outf("%sOwner: %s\n", TAB_AS_SPACES, rawName(q.text(0)).c_str());

			if (q.failed())
				return;
		}

		{
			MetaQuery q{s, "select rdb$file_flags, rdb$file_length, rdb$file_sequence, rdb$file_start, "
						   "rdb$file_name, rdb$shadow_number from system.rdb$files "
						   "order by rdb$shadow_number, rdb$file_sequence"};

			while (q.fetch())
			{
				const long long flags = q.num(0);
				const long length = static_cast<long>(q.num(1));
				const long start = static_cast<long>(q.num(3));
				const int sequence = static_cast<int>(q.num(2));
				const auto file = q.text(4);

				if (flags == 0)
					outf(" File %d: \"%s\", length %ld, start %ld\n", sequence, file.c_str(), length, start);
				else if (flags & 1)
				{
					if (sequence)
						outf("%sfile %s ", TAB_AS_SPACES, file.c_str());
					else
					{
						outf(" Shadow %d: \"%s\" ", static_cast<int>(q.num(5)), file.c_str());

						if (flags & 2)
							out("inactive ");

						out(flags & 4 ? "manual " : "auto ");

						if (flags & 16)
							out("conditional ");
					}

					if (length)
						outf("length %ld ", length);

					if (start)
						outf("starting %ld", start);

					out("\n");
				}
				else if ((flags & 32) && !q.null(4))
					outf("Explicit physical backup difference file: \"%s\"\n", file.c_str());
			}

			if (q.failed())
				return;
		}

		showDbParameters(dbItems, sizeof(dbItems), true, "\n");

		{
			MetaQuery q{s, "select cs.rdb$character_set_name, cs.rdb$schema_name, cs.rdb$default_collate_name, "
						   "cs.rdb$default_collate_schema_name from system.rdb$database dbb "
						   "join system.rdb$character_sets cs "
						   "on cs.rdb$schema_name is not distinct from dbb.rdb$character_set_schema_name "
						   "and cs.rdb$character_set_name = dbb.rdb$character_set_name"};

			while (q.fetch())
			{
				const QName charSetName{q.text(0), q.text(1)};
				const QName collationName{q.text(2), q.text(3)};
				outf("Default Character set: %s", nameToString(charSetName).c_str());

				if (!q.null(2) && charSetName != collationName)
					outf(" (with Default Collation %s)", nameToString(collationName).c_str());

				out("\n");
			}

			if (q.failed())
				return;
		}

		{
			int pass = 0;
			MetaQuery q{s, "select rdb$linger, rdb$sql_security from system.rdb$database"};

			while (q.fetch())
			{
				if (!q.null(0) && q.num(0) > 0)
					outf("Linger: %d seconds\n", static_cast<int>(q.num(0)));

				if (!q.null(1) && q.num(1))
					out("SQL SECURITY DEFINER\n");

				if (++pass > 1)
					out("RDB$DATABASE has more than one record\n");
			}

			if (q.failed())
				return;
		}

		bool published = false;

		{
			MetaQuery q{s, "select first 1 1 from system.rdb$publications where rdb$active_flag > 0"};

			if (q.fetch())
				published = true;

			if (q.failed())
				return;
		}

		outf("Publication: %s\n", published ? "Enabled" : "Disabled");
	}

	Show::State Show::showDependencies(const QName* name)
	{
		if (!name)
			return Session::ERR;

		bool missing = true;

		for (int type = 0; type < 20; ++type)
		{
			if (showDependencies(*name, type) == Session::SKIP)
			{
				missing = false;
				out("+++\n");
			}
		}

		return missing ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	// What depends on the object, what it depends on, and for the columns
	// of a table or view what their expressions depend on.
	Show::State Show::showDependencies(const QName& name, int objType)
	{
		std::vector<QName> dependsOn;

		{
			MetaQuery q{s, "select rdb$depended_on_name, rdb$depended_on_schema_name, rdb$dependent_name, "
						   "rdb$dependent_schema_name, rdb$dependent_type, rdb$field_name "
						   "from system.rdb$dependencies where rdb$depended_on_name = " +
							   lit(name.object) + " and rdb$depended_on_type = " + std::to_string(objType) +
							   " order by rdb$depended_on_schema_name"};

			while (q.fetch())
			{
				const QName dependedOnName{q.text(0), q.text(1)};

				if (!schemaMatches(name, dependedOnName.schema))
					continue;

				if (!dependsOn.empty())
					out(", ");

				if (std::find(dependsOn.begin(), dependsOn.end(), dependedOnName) == dependsOn.end())
					dependsOn.push_back(dependedOnName);

				const auto dependent = nameToString(QName{q.text(2), q.text(3)});

				if (q.null(5))
					outf("%s:%s", dependent.c_str(), objectTypeName(q.num(4)));
				else
				{
					outf("%s:%s->%s", dependent.c_str(), objectTypeName(q.num(4)),
						nameToString(q.text(5)).c_str());
				}
			}

			if (q.failed())
				return Session::ERR;
		}

		std::sort(dependsOn.begin(), dependsOn.end(),
			[](const QName& a, const QName& b) { return a.schema < b.schema; });

		bool targetDone = false;

		for (const auto& item : dependsOn)
		{
			outf("\n%s[%s:%s]", TAB_AS_SPACES, nameToString(item).c_str(), objectTypeName(objType));
			targetDone = true;
		}

		bool missing2 = true;

		{
			MetaQuery q{s, "select rdb$dependent_name, rdb$dependent_schema_name, rdb$depended_on_name, "
						   "rdb$depended_on_schema_name, rdb$depended_on_type, rdb$field_name "
						   "from system.rdb$dependencies where rdb$dependent_name = " +
							   lit(name.object) + " and rdb$dependent_type = " + std::to_string(objType) +
							   " order by rdb$dependent_schema_name"};

			while (q.fetch())
			{
				const QName dependentName{q.text(0), q.text(1)};

				if (!schemaMatches(name, dependentName.schema))
					continue;

				if (missing2)
				{
					if (!targetDone)
					{
						outf("%s[%s:%s]", TAB_AS_SPACES, nameToString(dependentName).c_str(),
							objectTypeName(objType));
						targetDone = true;
					}

					out("\n");
					missing2 = false;
				}
				else
					out(", ");

				const auto dependedOn = nameToString(QName{q.text(2), q.text(3)});

				if (q.null(5))
					outf("%s:%s", dependedOn.c_str(), objectTypeName(q.num(4)));
				else
				{
					outf("%s:%s<-%s", dependedOn.c_str(), objectTypeName(q.num(4)),
						nameToString(q.text(5)).c_str());
				}
			}

			if (q.failed())
				return Session::ERR;
		}

		bool missing3 = true;

		if (objType == obj_relation || objType == obj_view)
		{
			MetaQuery q{s, "select rfr.rdb$relation_name, rfr.rdb$schema_name, rel.rdb$view_blr, "
						   "rel.rdb$dbkey_length, fld.rdb$computed_blr, dep3.rdb$depended_on_name, "
						   "dep3.rdb$depended_on_schema_name, dep3.rdb$depended_on_type, rfr.rdb$field_name, "
						   "fld.rdb$field_name "
						   "from system.rdb$relation_fields rfr join system.rdb$relations rel "
						   "on rel.rdb$schema_name is not distinct from rfr.rdb$schema_name "
						   "and rel.rdb$relation_name = rfr.rdb$relation_name "
						   "join system.rdb$fields fld "
						   "on rfr.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
						   "and rfr.rdb$field_source = fld.rdb$field_name "
						   "join system.rdb$dependencies dep3 "
						   "on dep3.rdb$dependent_schema_name is not distinct from rfr.rdb$field_source_schema_name "
						   "and dep3.rdb$dependent_name = rfr.rdb$field_source "
						   "where rfr.rdb$relation_name = " +
							   lit(name.object) + " and dep3.rdb$dependent_type = 3 order by rfr.rdb$field_position"};

			while (q.fetch())
			{
				const QName relationName{q.text(0), q.text(1)};

				if (!schemaMatches(name, relationName.schema))
					continue;

				const bool isTable = q.null(2) && (q.null(3) || q.num(3) == 8);

				if ((objType == obj_relation && !isTable) || (objType == obj_view && isTable) || q.null(4))
					continue;

				if (missing3)
				{
					if (!targetDone)
					{
						outf("%s[%s:%s]", TAB_AS_SPACES, nameToString(relationName).c_str(),
							objectTypeName(objType));
						targetDone = true;
					}

					out("\n");
					missing3 = false;
				}
				else
					out(", ");

				outf("Field-%s(%s):%s->%s:%s", nameToString(q.text(8)).c_str(), nameToString(q.text(9)).c_str(),
					OBJECT_TYPES[obj_computed], nameToString(QName{q.text(5), q.text(6)}).c_str(),
					objectTypeName(q.num(7)));
			}

			if (q.failed())
				return Session::ERR;
		}
		else if (objType == obj_procedure)
		{
			MetaQuery q{s, "select par.rdb$procedure_name, par.rdb$schema_name, fld.rdb$computed_blr, "
						   "dep3.rdb$depended_on_name, dep3.rdb$depended_on_schema_name, dep3.rdb$depended_on_type, "
						   "par.rdb$parameter_type, par.rdb$parameter_name, fld.rdb$field_name "
						   "from system.rdb$procedure_parameters par join system.rdb$fields fld "
						   "on par.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
						   "and par.rdb$field_source = fld.rdb$field_name "
						   "join system.rdb$dependencies dep3 "
						   "on dep3.rdb$dependent_schema_name is not distinct from par.rdb$field_source_schema_name "
						   "and dep3.rdb$dependent_name = par.rdb$field_source "
						   "where par.rdb$procedure_name = " +
							   lit(name.object) +
							   " and dep3.rdb$dependent_type = 3 "
							   "order by par.rdb$parameter_type, par.rdb$parameter_number"};

			while (q.fetch())
			{
				const QName procedureName{q.text(0), q.text(1)};

				if (!schemaMatches(name, procedureName.schema) || q.null(2))
					continue;

				if (missing3)
				{
					if (!targetDone)
					{
						outf("%s[%s:%s]", TAB_AS_SPACES, nameToString(procedureName).c_str(),
							objectTypeName(objType));
						targetDone = true;
					}

					out("\n");
					missing3 = false;
				}
				else
					out(", ");

				outf("%s-%s(%s):%s->%s:%s", q.num(6) ? "Output" : "Input", nameToString(q.text(7)).c_str(),
					nameToString(q.text(8)).c_str(), OBJECT_TYPES[obj_computed],
					nameToString(QName{q.text(3), q.text(4)}).c_str(), objectTypeName(q.num(5)));
			}

			if (q.failed())
				return Session::ERR;
		}

		if (!targetDone)
			return Session::OBJECT_NOT_FOUND;

		out("\n");
		return Session::SKIP;
	}

	Show::State Show::showDialect()
	{
		if (s.dbDialect > 0)
		{
			outf("%38s%d%s%d", "Client SQL dialect is set to: ", static_cast<int>(s.sqlDialect),
				" and database SQL dialect is: ", static_cast<int>(s.dbDialect));
		}
		else if (s.sqlDialect == 0)
			outf("%38s%s", "Client SQL dialect has not been set", " and no database has been connected yet.");
		else
		{
			outf("%38s%d%s", "Client SQL dialect is set to: ", static_cast<int>(s.sqlDialect),
				". No database has been connected.");
		}

		out("\n");
		return Session::SKIP;
	}

	Show::State Show::showDomains(const QName* name)
	{
		bool first = true;

		if (!name)
		{
			MetaQuery q{s, "select rdb$field_name, rdb$schema_name from system.rdb$fields where " +
							   notImplicitDomain("rdb$field_name") +
							   " and rdb$system_flag <> 1 order by rdb$schema_name, rdb$field_name"};

			while (q.fetch())
			{
				first = false;
				outf("%s\n", nameToString(QName{q.text(0), q.text(1)}).c_str());
			}

			if (q.failed())
				return Session::ERR;

			if (!first)
				out("\n");
		}
		else
		{
			MetaQuery q{s, "select rdb$field_name, rdb$schema_name, rdb$dimensions, rdb$field_type, "
						   "rdb$field_sub_type, rdb$field_precision, rdb$field_scale, rdb$segment_length, "
						   "rdb$character_set_id, rdb$collation_id, rdb$null_flag, rdb$validation_source "
						   "from system.rdb$fields where rdb$field_name = " +
							   lit(name->object) + " order by rdb$schema_name"};

			while (q.fetch())
			{
				const QName fieldName{q.text(0), q.text(1)};

				if (!schemaMatches(*name, fieldName.schema))
					continue;

				first = false;
				outf("%-31s ", nameToString(fieldName).c_str());

				if (!q.null(2))
				{
					out("ARRAY OF ");
					arrayDimensions(fieldName);
					out("\n                                ");
				}

				const int type = static_cast<int>(q.num(3));
				const int subType = static_cast<int>(q.num(4));

				if (!printNumericType(fieldName, type, subType, static_cast<int>(q.num(5)),
						static_cast<int>(q.num(6))))
				{
					return Session::ERR;
				}

				if (type == blr_text || type == blr_varying)
					outf("(%d)", static_cast<int>(fieldLength(fieldName)));

				if (type == blr_blob)
				{
					outf(" segment %u, subtype ", static_cast<unsigned>(q.num(7)) & 0xffff);

					if (subType >= 0 && subType <= MAX_BLOBSUBTYPES)
						out(BLOB_SUB_TYPES[subType]);
					else
						outf("%d", subType);
				}

				if (((type == blr_text || type == blr_varying) && subType != 1) || (type == blr_blob && subType == 1))
					showCharsets(static_cast<int>(q.num(8)), static_cast<int>(q.num(9)));

				out(q.num(10) != 1 ? " Nullable" : " Not Null");
				out("\n");

				if (const auto defaultSource = domainDefaultSource(fieldName); defaultSource.gds_quad_high)
				{
					out("                                ");
					printBlob(defaultSource);
					out("\n");
				}

				if (!q.null(11))
				{
					out("                                ");
					printBlob(q.blob(11));
					out("\n");
				}
			}

			if (q.failed())
				return Session::ERR;
		}

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showExceptions(const QName* name)
	{
		bool first = true;

		MetaQuery q{s, "select rdb$exception_name, rdb$schema_name, rdb$message from system.rdb$exceptions "
					   "order by rdb$schema_name, rdb$exception_name"};

		while (q.fetch())
		{
			const QName exceptionName{q.text(0), q.text(1)};

			if (name && !(*name == exceptionName || (name->schema.empty() && name->object == exceptionName.object)))
				continue;

			first = false;
			out(nameToString(exceptionName));

			if (const auto message = q.text(2); !q.null(2) && !message.empty())
				outf("; Msg: %s", message.c_str());

			bool firstDep = true;
			MetaQuery dep{s, "select rdb$dependent_name, rdb$dependent_schema_name, rdb$dependent_type "
							 "from system.rdb$dependencies where rdb$depended_on_type = 7 and " +
								 eqv("rdb$depended_on_schema_name", exceptionName.schema) +
								 " and rdb$depended_on_name = " + lit(exceptionName.object) +
								 " order by rdb$dependent_type, rdb$dependent_name"};

			while (dep.fetch())
			{
				out(firstDep ? "; Used by: " : ", ");
				firstDep = false;

				const char* type = "Unknown";

				if (dep.num(2) == obj_trigger)
					type = "Trigger";
				else if (dep.num(2) == obj_procedure)
					type = "Stored procedure";

				outf("%s (%s)", nameToString(QName{dep.text(0), dep.text(1)}).c_str(), type);
			}

			if (dep.failed())
				return Session::ERR;

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showFilters(const QName* name)
	{
		bool first = true;

		if (!name)
		{
			MetaQuery q{s, "select rdb$function_name from system.rdb$filters order by rdb$function_name"};

			while (q.fetch())
			{
				first = false;
				outf("%s\n", nameToString(q.text(0)).c_str());
			}

			if (q.failed())
				return Session::ERR;

			if (!first)
			{
				out("\n");
				return Session::SKIP;
			}

			return Session::OBJECT_NOT_FOUND;
		}

		MetaQuery q{s, "select rdb$function_name, rdb$input_sub_type, rdb$output_sub_type, rdb$module_name, "
					   "rdb$entrypoint from system.rdb$filters where rdb$function_name = " +
						   lit(name->object)};

		while (q.fetch())
		{
			first = false;
			outf("BLOB Filter: %s \n%sInput subtype: %d Output subtype: %d\n", nameToString(q.text(0)).c_str(),
				TAB_AS_SPACES, static_cast<int>(q.num(1)), static_cast<int>(q.num(2)));
			outf("%sFilter library is %s\n%sEntry point is %s\n\n", TAB_AS_SPACES, q.text(3).c_str(), TAB_AS_SPACES,
				q.text(4).c_str());
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showFunctions(const QName* name, bool system, const char* msg)
	{
		if (!name)
		{
			bool first = true;
			MetaQuery q{s, "select rdb$function_name, rdb$schema_name, rdb$package_name, rdb$valid_blr "
						   "from system.rdb$functions where rdb$system_flag = " +
							   std::string{system ? "1" : "0"} +
							   " order by rdb$schema_name, rdb$package_name, rdb$function_name"};

			while (q.fetch())
			{
				if (first)
				{
					first = false;

					if (msg)
						outf("%s\n", msg);
				}

				const QName functionName{q.text(0), q.text(1), q.text(2)};
				out(nameToString(functionName));

				if (!(q.null(3) || q.num(3)))
					out("; Invalid");

				if (q.null(2))
				{
					bool firstDep = true;
					MetaQuery dep{s, "select distinct rdb$depended_on_schema_name, rdb$depended_on_type, "
									 "rdb$depended_on_name from system.rdb$dependencies where " +
										 eqv("rdb$dependent_schema_name", functionName.schema) +
										 " and rdb$dependent_name = " + lit(functionName.object) +
										 " order by rdb$depended_on_schema_name, rdb$depended_on_type, "
										 "rdb$depended_on_name"};

					while (dep.fetch())
					{
						out(firstDep ? "; Dependencies: " : ", ");
						firstDep = false;
						outf("%s (%s)", nameToString(QName{dep.text(2), dep.text(0)}).c_str(),
							objectTypeName(dep.num(1)));
					}

					if (dep.failed())
						return Session::ERR;
				}

				out("\n");
			}

			if (q.failed())
				return Session::ERR;

			return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
		}

		State ret = Session::OBJECT_NOT_FOUND;

		// <a>.<b> is a function of a schema, or one of a package
		const QName name1 = *name;
		const QName name2 = !name1.package.empty() ? name1 : QName{name->object, "", name->schema};

		MetaQuery q{s, "select rdb$function_name, rdb$schema_name, rdb$package_name, rdb$module_name "
					   "from system.rdb$functions where (rdb$function_name = " +
						   lit(name1.object) + " and " + eqv("rdb$package_name", name1.package) +
						   ") or (rdb$function_name = " + lit(name2.object) + " and " +
						   eqv("rdb$package_name", name2.package) + ") order by rdb$schema_name, rdb$package_name"};

		while (q.fetch())
		{
			const QName functionName{q.text(0), q.text(1), q.text(2)};

			if (!schemaMatches(name1, functionName.schema) && !schemaMatches(name2, functionName.schema))
				continue;

			ret = q.null(3) ? showFunc(functionName) : showFuncLegacy(functionName);
		}

		return ret;
	}

	Show::State Show::showFunc(const QName& name)
	{
		bool first = true;

		MetaQuery fun{s, "select rdb$aggregate_flag, rdb$deterministic_flag, rdb$entrypoint, rdb$sql_security, "
						 "rdb$engine_name, rdb$function_source, rdb$return_argument from system.rdb$functions where " +
							 eqv("rdb$schema_name", name.schema) + " and rdb$function_name = " + lit(name.object) +
							 " and " + eqv("rdb$package_name", name.package)};

		while (fun.fetch())
		{
			first = false;
			outf("%s: %s\n", !fun.null(0) && fun.num(0) != 0 ? "Aggregate function" : "Function",
				nameToString(name).c_str());

			if (!fun.null(1) && fun.num(1))
				out("Deterministic function\n");

			if (!fun.null(2))
				outf("External name: %s\n", fun.text(2).c_str());

			if (!fun.null(3))
				outf("SQL SECURITY: %s\n", fun.num(3) ? "DEFINER" : "INVOKER");

			if (!fun.null(4))
				outf("Engine: %s\n", fun.text(4).c_str());

			if (!fun.null(5))
			{
				out("Function text:\n");
				out("=============================================================================\n");
				printBlob(fun.blob(5));
				out("\n=============================================================================\n");
			}

			const long long returnArgument = fun.num(6);
			bool firstParam = true;

			MetaQuery arg{s,
				"select arg.rdb$argument_name, arg.rdb$argument_position, arg.rdb$argument_mechanism, "
				"arg.rdb$default_source, arg.rdb$relation_name, arg.rdb$relation_schema_name, arg.rdb$field_name, "
				"fld.rdb$field_name, fld.rdb$schema_name, fld.rdb$system_flag, fld.rdb$field_type, "
				"fld.rdb$field_sub_type, fld.rdb$field_precision, fld.rdb$field_scale, fld.rdb$character_length, "
				"fld.rdb$character_set_id, arg.rdb$collation_id, fld.rdb$collation_id, arg.rdb$null_flag, "
				"fld.rdb$default_source "
				"from system.rdb$function_arguments arg join system.rdb$fields fld "
				"on arg.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
				"and arg.rdb$field_source = fld.rdb$field_name where " +
					eqv("arg.rdb$schema_name", name.schema) + " and arg.rdb$function_name = " + lit(name.object) +
					" and " + eqv("arg.rdb$package_name", name.package) + " order by arg.rdb$argument_position"};

			while (arg.fetch())
			{
				if (firstParam)
				{
					out("Parameters:\n");
					firstParam = false;
				}

				const bool isOutput = arg.num(1) == returnArgument;
				outf("%-33s %s ", nameToString(arg.text(0)).c_str(), isOutput ? "OUTPUT" : "INPUT");

				const QName relationName{arg.text(4), arg.text(5)};
				const auto relationField = arg.text(6);
				const QName domainName{arg.text(7), arg.text(8)};
				const bool basedOnColumn = !relationName.object.empty() && !relationField.empty();
				const int type = static_cast<int>(arg.num(10));
				const int subType = static_cast<int>(arg.num(11));

				if (!implicitDomain(domainName.object) || arg.num(9) == 1 || basedOnColumn)
				{
					outf("(%s", arg.num(2) == 1 ? "TYPE OF " : "");

					if (basedOnColumn)
						outf("COLUMN %s.%s) ", nameToString(relationName).c_str(), relationField.c_str());
					else
						outf("%s) ", nameToString(domainName).c_str());
				}

				if (!printNumericType(domainName, type, subType, static_cast<int>(arg.num(12)),
						static_cast<int>(arg.num(13))))
				{
					return Session::ERR;
				}

				if ((type == blr_text || type == blr_varying) && !arg.null(14))
					outf("(%d)", static_cast<int>(arg.num(14)));

				if (((type == blr_text || type == blr_varying) && subType != 1) || type == blr_blob)
				{
					const int charset = static_cast<int>(arg.num(15));
					int collation = 0;
					bool collationNull = arg.null(16);

					if (!collationNull)
						collation = static_cast<int>(arg.num(16));
					else
					{
						MetaQuery rfl{s, "select rdb$collation_id from system.rdb$relation_fields where " +
											 eqv("rdb$schema_name", relationName.schema) + " and rdb$relation_name = " +
											 lit(relationName.object) + " and rdb$field_name = " + lit(relationField)};

						while (rfl.fetch())
						{
							collationNull = rfl.null(0);

							if (!collationNull)
								collation = static_cast<int>(rfl.num(0));
						}
					}

					if (collationNull && !arg.null(17))
						collation = static_cast<int>(arg.num(17));

					showCharsets(charset, collation);
				}

				if (!arg.null(18) && arg.num(18))
					out(" NOT NULL");

				if (!isOutput)
				{
					if (!arg.null(3))
					{
						out(" ");
						printBlob(arg.blob(3));
					}
					else if (implicitDomain(domainName.object) && !arg.null(19))
					{
						out(" ");
						printBlob(arg.blob(19));
					}
				}

				out("\n");
			}

			if (arg.failed())
				return Session::ERR;
		}

		if (fun.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showFuncLegacy(const QName& name)
	{
		static const char* const udfParamTypes[] = {" BY VALUE", "", " BY DESCRIPTOR", "", " BY SCALAR_ARRAY",
			" NULL", " ERROR-type-unknown"};
		constexpr int MAX_UDFPARAM_TYPES = 6;

		bool first = true;

		MetaQuery q{s, "select fun.rdb$module_name, fun.rdb$entrypoint, fun.rdb$return_argument, "
					   "fna.rdb$mechanism, fna.rdb$argument_position, fna.rdb$field_type, fna.rdb$field_sub_type, "
					   "fna.rdb$field_precision, fna.rdb$field_scale, fna.rdb$field_length "
					   "from system.rdb$functions fun join system.rdb$function_arguments fna "
					   "on fna.rdb$schema_name is not distinct from fun.rdb$schema_name "
					   "and fna.rdb$function_name = fun.rdb$function_name "
					   "where fna.rdb$package_name is null and " +
						   eqv("fun.rdb$schema_name", name.schema) + " and fun.rdb$function_name = " +
						   lit(name.object) +
						   " and fun.rdb$package_name is null and fun.rdb$module_name is not null "
						   "order by fna.rdb$argument_position"};

		while (q.fetch())
		{
			if (first)
			{
				outf("\nExternal function %s:\n", nameToString(name).c_str());
				outf("Function library is %s\n", q.text(0).c_str());
				outf("Entry point is %s\n", q.text(1).c_str());
			}

			const long long mechanism = q.num(3);
			const int type = static_cast<int>(q.num(5));
			const int subType = static_cast<int>(q.num(6));
			const int scale = static_cast<int>(q.num(8));
			int ptype = static_cast<int>(std::llabs(mechanism));

			if (ptype > MAX_UDFPARAM_TYPES)
				ptype = MAX_UDFPARAM_TYPES;

			first = false;

			if (q.num(2) == q.num(4))
				outf("Returns %s%s", udfParamTypes[ptype], mechanism < 0 ? " FREE_IT " : " ");
			else
				outf("Argument %d:%s ", static_cast<int>(q.num(4)), udfParamTypes[ptype]);

			if (const char* const typeName = columnTypeName(type))
			{
				bool precisionKnown = false;

				if (type == blr_short || type == blr_long || type == blr_int64 || type == blr_int128)
				{
					if (!q.null(7) && subType > 0 && subType <= 2)
					{
						outf("%s(%d, %d)", subType == 1 ? "NUMERIC" : "DECIMAL", static_cast<int>(q.num(7)), -scale);
						precisionKnown = true;
					}
				}

				if (!precisionKnown)
				{
					if (type == blr_short && scale < 0)
						outf("NUMERIC(4, %d)", -scale);
					else if (type == blr_long && scale < 0)
						outf("NUMERIC(9, %d)", -scale);
					else if (type == blr_double && scale < 0)
						outf("NUMERIC(15, %d)", -scale);
					else
						out(typeName);
				}
			}

			if (type == blr_text || type == blr_varying || type == blr_cstring)
			{
				MetaQuery cs{s, "select cs.rdb$character_set_name, cs.rdb$schema_name, cs.rdb$bytes_per_character "
								"from system.rdb$function_arguments arg join system.rdb$character_sets cs "
								"on arg.rdb$character_set_id = cs.rdb$character_set_id where " +
									eqv("arg.rdb$schema_name", name.schema) + " and arg.rdb$function_name = " +
									lit(name.object) +
									" and arg.rdb$package_name is null and arg.rdb$argument_position = " +
									std::to_string(q.num(4))};

				while (cs.fetch())
				{
					outf("(%d) CHARACTER SET %s",
						static_cast<int>(q.num(9) / std::max<long long>(1, cs.num(2))),
						nameToString(QName{cs.text(0), cs.text(1)}).c_str());
				}

				if (cs.failed())
					return Session::ERR;
			}

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showGenerators(const QName* name)
	{
		bool found = false;
		const bool use64 = s.sqlDialect >= 2;

		MetaQuery q{s, "select rdb$generator_name, rdb$schema_name, rdb$system_flag from system.rdb$generators "
					   "order by rdb$schema_name, rdb$generator_name"};

		while (q.fetch())
		{
			const QName genName{q.text(0), q.text(1)};

			if (!(name ? *name == genName || (name->schema.empty() && name->object == genName.object) :
						 q.null(2) || q.num(2) == 0))
			{
				continue;
			}

			long long value = 0;

			{
				MetaQuery gen{s, "SELECT CAST(GEN_ID(" + nameToString(genName) + ", 0) AS " +
									 (use64 ? "BIGINT" : "INTEGER") + ") FROM SYSTEM.RDB$DATABASE"};

				if (!gen.fetch())
					continue;

				value = gen.num(0);
			}

			found = true;
			outf("Generator %s, current value: %lld", nameToString(genName).c_str(), value);

			MetaQuery g2{s, "select rdb$initial_value, rdb$generator_increment from system.rdb$generators where " +
								eqv("rdb$schema_name", genName.schema) + " and rdb$generator_name = " +
								lit(genName.object)};

			while (g2.fetch())
				outf(", initial value: %lld, increment: %d", g2.num(0), static_cast<int>(g2.num(1)));

			if (g2.failed())
				return Session::ERR;

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		return found ? Session::SKIP : Session::OBJECT_NOT_FOUND;
	}

	void Show::showIndex(const QName& relationName, const QName& indexName, int uniqueFlag, int indexType,
		bool inactive)
	{
		outf("%s%s%s%s INDEX ON %s", nameToString(indexName).c_str(), uniqueFlag & 1 ? " UNIQUE" : "",
			uniqueFlag & 2 ? " NOT VALIDATED" : "", indexType == 1 ? " DESCENDING" : "",
			nameToString(relationName).c_str());

		std::string columns;

		if (indexSegments(columns, indexName))
			outf("(%s) %s\n", columns.c_str(), inactive ? "(inactive)" : "");
		else
			out("\n");
	}

	Show::State Show::showIndices(const QName* name)
	{
		bool first = true;
		const std::string columns =
			"select idx.rdb$index_name, idx.rdb$schema_name, idx.rdb$package_name, idx.rdb$relation_name, "
			"idx.rdb$unique_flag, idx.rdb$index_type, idx.rdb$index_inactive, idx.rdb$expression_blr, "
			"idx.rdb$expression_source, idx.rdb$condition_source from system.rdb$indices idx ";

		MetaQuery q{s, name ?
						   columns + "where " + eqv("idx.rdb$package_name", name->package) +
							   " and (idx.rdb$relation_name = " + lit(name->object) + " or idx.rdb$index_name = " +
							   lit(name->object) +
							   ") and idx.rdb$index_name not starting with 'RDB$TEMP_DEPEND' "
							   "order by idx.rdb$schema_name, idx.rdb$package_name, idx.rdb$index_name" :
						   columns +
							   "join system.rdb$relations rel "
							   "on rel.rdb$schema_name is not distinct from idx.rdb$schema_name "
							   "and rel.rdb$package_name is not distinct from idx.rdb$package_name "
							   "and rel.rdb$relation_name = idx.rdb$relation_name "
							   "where (rel.rdb$system_flag <> 1 or rel.rdb$system_flag is null) "
							   "and idx.rdb$index_name not starting with 'RDB$TEMP_DEPEND' "
							   "order by idx.rdb$schema_name, idx.rdb$package_name, idx.rdb$relation_name, "
							   "idx.rdb$index_name"};

		while (q.fetch())
		{
			const QName indexName{q.text(0), q.text(1), q.text(2)};

			if (name && !schemaMatches(*name, indexName.schema))
				continue;

			showIndex(QName{q.text(3), q.text(1), q.text(2)}, indexName, static_cast<int>(q.num(4)),
				static_cast<int>(q.num(5)), q.num(6) != 0);

			if (!q.null(7))
			{
				out(" COMPUTED BY ");

				if (!q.null(8))
					printBlob(q.blob(8));

				out("\n");
			}

			if (!q.null(9))
			{
				out(" ");
				printBlob(q.blob(9));
				out("\n");
			}

			first = false;
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showPackages(const QName* name, bool system, const char* msg)
	{
		bool first = true;

		if (!name)
		{
			MetaQuery q{s, "select rdb$package_name, rdb$schema_name, rdb$system_flag from system.rdb$packages "
						   "order by rdb$schema_name, rdb$package_name"};

			while (q.fetch())
			{
				if ((!q.null(2) && q.num(2) > 0) != system)
					continue;

				if (first && msg)
					outf("%s\n", msg);

				first = false;
				outf("%s\n", nameToString(QName{q.text(0), q.text(1)}).c_str());
			}

			if (q.failed())
				return Session::ERR;

			if (!first)
				out("\n");
		}
		else
		{
			MetaQuery q{s, "select rdb$package_name, rdb$schema_name, rdb$sql_security, rdb$package_header_source, "
						   "rdb$package_body_source, rdb$valid_body_flag from system.rdb$packages "
						   "where rdb$package_name = " +
							   lit(name->object) + " order by rdb$schema_name"};

			while (q.fetch())
			{
				const QName packageName{q.text(0), q.text(1)};

				if (!schemaMatches(*name, packageName.schema))
					continue;

				first = false;
				outf("%-31s \n", nameToString(packageName).c_str());

				if (!q.null(2))
					outf("SQL SECURITY: %s\n", q.num(2) ? "DEFINER" : "INVOKER");

				if (!q.null(3))
				{
					out("Header source:\n");
					printBlob(q.blob(3));
					out("\n");
				}
				else
					out("Missing package header source.\n");

				if (!q.null(4))
				{
					outf("\nBody source%s:\n", !q.null(5) && q.num(5) != 0 ? "" : " (invalid)");
					printBlob(q.blob(4));
					out("\n");
				}
			}

			if (q.failed())
				return Session::ERR;
		}

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	// One parameter of a procedure or function, or the type of a constant:
	// "(domain) TYPE(n) CHARACTER SET x".
	Show::State Show::showProc(const QName* name, bool system, const char* msg)
	{
		if (!name)
		{
			bool firstProc = true;
			MetaQuery q{s, "select rdb$procedure_name, rdb$schema_name, rdb$package_name, rdb$system_flag, "
						   "rdb$valid_blr from system.rdb$procedures "
						   "order by rdb$schema_name, rdb$package_name, rdb$procedure_name"};

			while (q.fetch())
			{
				if ((!q.null(3) && q.num(3) > 0) != system)
					continue;

				if (firstProc)
				{
					if (msg)
						outf("\n%s\n", msg);

					firstProc = false;
				}

				const QName procedureName{q.text(0), q.text(1), q.text(2)};
				out(nameToString(procedureName));

				if (!(q.null(4) || q.num(4)))
					out("; Invalid");

				if (q.null(2))
				{
					bool firstDep = true;
					MetaQuery dep{s, "select distinct rdb$depended_on_schema_name, rdb$depended_on_type, "
									 "rdb$depended_on_name from system.rdb$dependencies where " +
										 eqv("rdb$dependent_schema_name", procedureName.schema) +
										 " and rdb$dependent_name = " + lit(procedureName.object) +
										 " order by rdb$depended_on_schema_name, rdb$depended_on_type, "
										 "rdb$depended_on_name"};

					while (dep.fetch())
					{
						out(firstDep ? "; Dependencies: " : ", ");
						firstDep = false;
						outf("%s (%s)", nameToString(QName{dep.text(2), dep.text(0)}).c_str(),
							objectTypeName(dep.num(1)));
					}

					if (dep.failed())
						return Session::ERR;
				}

				out("\n");
			}

			if (q.failed())
				return Session::ERR;

			if (firstProc)
				return Session::OBJECT_NOT_FOUND;

			out("\n");
			return Session::SKIP;
		}

		bool first = true;
		const QName name1 = *name;
		const QName name2 = !name1.package.empty() ? name1 : QName{name->object, "", name->schema};

		MetaQuery prc{s, "select rdb$procedure_name, rdb$schema_name, rdb$package_name, rdb$entrypoint, "
						 "rdb$sql_security, rdb$engine_name, rdb$procedure_source from system.rdb$procedures "
						 "where (rdb$procedure_name = " +
							 lit(name1.object) + " and " + eqv("rdb$package_name", name1.package) +
							 ") or (rdb$procedure_name = " + lit(name2.object) + " and " +
							 eqv("rdb$package_name", name2.package) + ") order by rdb$schema_name, rdb$package_name"};

		while (prc.fetch())
		{
			const QName procedureName{prc.text(0), prc.text(1), prc.text(2)};

			if (!schemaMatches(name1, procedureName.schema) && !schemaMatches(name2, procedureName.schema))
				continue;

			first = false;
			outf("Procedure: %s\n", nameToString(procedureName).c_str());

			if (!prc.null(3))
				outf("External name: %s\n", prc.text(3).c_str());

			if (!prc.null(4))
				outf("SQL SECURITY: %s\n", prc.num(4) ? "DEFINER" : "INVOKER");

			if (!prc.null(5))
				outf("Engine: %s\n", prc.text(5).c_str());

			if (!prc.null(6))
			{
				out("Procedure text:\n");
				out("=============================================================================\n");
				printBlob(prc.blob(6));
				out("\n=============================================================================\n");
			}

			bool firstParam = true;

			MetaQuery prm{s,
				"select prm.rdb$parameter_name, prm.rdb$parameter_type, prm.rdb$parameter_mechanism, "
				"prm.rdb$default_source, prm.rdb$relation_name, prm.rdb$relation_schema_name, prm.rdb$field_name, "
				"fld.rdb$field_name, fld.rdb$schema_name, fld.rdb$system_flag, fld.rdb$field_type, "
				"fld.rdb$field_sub_type, fld.rdb$field_precision, fld.rdb$field_scale, fld.rdb$character_length, "
				"fld.rdb$character_set_id, prm.rdb$collation_id, fld.rdb$collation_id, prm.rdb$null_flag, "
				"fld.rdb$default_source "
				"from system.rdb$procedure_parameters prm join system.rdb$fields fld "
				"on prm.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
				"and prm.rdb$field_source = fld.rdb$field_name where " +
					eqv("prm.rdb$schema_name", procedureName.schema) + " and " +
					eqv("prm.rdb$package_name", procedureName.package) + " and prm.rdb$procedure_name = " +
					lit(procedureName.object) + " order by prm.rdb$parameter_type, prm.rdb$parameter_number"};

			while (prm.fetch())
			{
				if (firstParam)
				{
					out("Parameters:\n");
					firstParam = false;
				}

				const bool isOutput = prm.num(1) != 0;
				outf("%-33s %s ", nameToString(prm.text(0)).c_str(), isOutput ? "OUTPUT" : "INPUT");

				const QName relationName{prm.text(4), prm.text(5)};
				const auto relationField = prm.text(6);
				const QName domainName{prm.text(7), prm.text(8)};
				const int type = static_cast<int>(prm.num(10));
				const int subType = static_cast<int>(prm.num(11));
				int collation = 0;
				bool collationNull = prm.null(16);

				if (!collationNull)
					collation = static_cast<int>(prm.num(16));

				if (collationNull && !relationName.object.empty())
				{
					MetaQuery rfl{s, "select rdb$collation_id from system.rdb$relation_fields where " +
										 eqv("rdb$schema_name", relationName.schema) + " and rdb$relation_name = " +
										 lit(relationName.object) + " and rdb$field_name = " + lit(relationField)};

					while (rfl.fetch())
					{
						collationNull = rfl.null(0);

						if (!collationNull)
							collation = static_cast<int>(rfl.num(0));
					}
				}

				if (collationNull && !prm.null(17))
					collation = static_cast<int>(prm.num(17));

				const bool basedOnColumn = !relationName.object.empty() && !relationField.empty();

				if (!implicitDomain(domainName.object) || prm.num(9) == 1 || basedOnColumn)
				{
					outf("(%s", prm.num(2) == 1 ? "TYPE OF " : "");

					if (basedOnColumn)
						outf("COLUMN %s.%s) ", nameToString(relationName).c_str(), relationField.c_str());
					else
						outf("%s) ", nameToString(domainName).c_str());
				}

				if (!printNumericType(domainName, type, subType, static_cast<int>(prm.num(12)),
						static_cast<int>(prm.num(13))))
				{
					return Session::ERR;
				}

				if ((type == blr_text || type == blr_varying) && !prm.null(14))
					outf("(%d)", static_cast<int>(prm.num(14)));

				if (((type == blr_text || type == blr_varying) && subType != 1) || type == blr_blob)
					showCharsets(static_cast<int>(prm.num(15)), collation);

				if (!prm.null(18) && prm.num(18))
					out(" NOT NULL");

				if (!isOutput)
				{
					if (!prm.null(3))
					{
						out(" ");
						printBlob(prm.blob(3));
					}
					else if (implicitDomain(domainName.object) && !prm.null(19))
					{
						out(" ");
						printBlob(prm.blob(19));
					}
				}

				out("\n");
			}

			if (prm.failed())
				return Session::ERR;
		}

		if (prc.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showPublications(const QName* name, bool system, const char* msg)
	{
		bool first = true;

		if (name)
		{
			MetaQuery q{s, "select rdb$publication_name, rdb$active_flag, rdb$auto_enable "
						   "from system.rdb$publications where rdb$publication_name = " +
							   lit(name->object)};

			while (q.fetch())
			{
				first = false;
				outf("%s: ", nameToString(q.text(0)).c_str());
				out(!q.null(1) && q.num(1) > 0 ? "Enabled" : "Disabled");

				if (!q.null(2) && q.num(2) > 0)
					out(", Auto-enable");

				out("\n");
			}

			if (q.failed())
				return Session::ERR;
		}
		else
		{
			MetaQuery q{s, "select rdb$publication_name, rdb$system_flag from system.rdb$publications "
						   "order by rdb$publication_name"};

			while (q.fetch())
			{
				if ((!q.null(1) && q.num(1) > 0) != system)
					continue;

				if (first && msg)
					outf("%s\n", msg);

				first = false;
				outf("%s\n", nameToString(q.text(0)).c_str());
			}

			if (q.failed())
				return Session::ERR;

			if (!first)
				out("\n");
		}

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	void Show::showPubTable(const QName& name)
	{
		bool first = true;

		MetaQuery q{s, "select pub.rdb$publication_name, pub.rdb$active_flag "
					   "from system.rdb$publication_tables ptab join system.rdb$publications pub "
					   "on ptab.rdb$publication_name = pub.rdb$publication_name where " +
						   eqv("ptab.rdb$table_schema_name", name.schema) + " and ptab.rdb$table_name = " +
						   lit(name.object) + " order by pub.rdb$system_flag desc, pub.rdb$publication_name"};

		while (q.fetch())
		{
			if (first)
				outf("Publications: %s", nameToString(q.text(0)).c_str());
			else
				outf(", %s", nameToString(q.text(0)).c_str());

			outf(" (%s)", !q.null(1) && q.num(1) > 0 ? "Enabled" : "Disabled");
			first = false;
		}

		if (q.failed())
			return;

		if (!first)
			out("\n");
	}

	Show::State Show::showRole(const QName* name, bool system, const char* msg)
	{
		if (!name)
		{
			bool first = true;
			MetaQuery q{s, "select rdb$role_name, rdb$system_flag from system.rdb$roles "
						   "where rdb$role_name is not null order by rdb$role_name"};

			while (q.fetch())
			{
				if ((!q.null(1) && q.num(1) > 0) != system)
					continue;

				if (first && msg)
					outf("%s\n", msg);

				first = false;
				outf("%s\n", nameToString(q.text(0)).c_str());
			}

			if (q.failed())
				return Session::ERR;

			if (!first)
			{
				out("\n");
				return Session::SKIP;
			}

			return Session::OBJECT_NOT_FOUND;
		}

		bool first = true;

		{
			MetaQuery role{s, "select first 1 rdb$role_name from system.rdb$roles where rdb$role_name = " +
								  lit(name->object)};

			while (role.fetch())
			{
				MetaQuery prv{s, "select rdb$relation_name, rdb$user from system.rdb$user_privileges "
								 "where rdb$object_type = 13 and (rdb$user_type = 8 or rdb$user_type = 13) "
								 "and rdb$relation_name = " +
									 lit(name->object) + " and rdb$privilege = 'M' order by rdb$user"};

				while (prv.fetch())
				{
					if (first)
					{
						first = false;
						outf("Role %s is granted to:\n", nameToString(prv.text(0)).c_str());
					}

					outf("%s\n", nameToString(prv.text(1)).c_str());
				}

				if (prv.failed())
					return Session::ERR;

				if (first)
				{
					first = false;
					outf("Role %s isn't granted to anyone.\n", nameToString(role.text(0)).c_str());
				}
			}

			if (role.failed())
				return Session::ERR;
		}

		if (first)
			return Session::OBJECT_NOT_FOUND;

		if (showSystemPrivileges(name->object, "System privileges:", false))
			out("\n");

		return Session::SKIP;
	}

	Show::State Show::showSchemas(const QName* name, bool system, const char* msg)
	{
		bool first = true;

		MetaQuery q{s, "select rdb$schema_name, rdb$system_flag, rdb$character_set_name, "
					   "rdb$character_set_schema_name, rdb$sql_security from system.rdb$schemas "
					   "order by rdb$schema_name"};

		while (q.fetch())
		{
			const auto schemaName = q.text(0);
			const bool systemFlag = !q.null(1) && q.num(1) > 0;

			if ((name && name->object != schemaName) || (!name && systemFlag != system))
				continue;

			if (first && msg)
				outf("%s\n", msg);

			first = false;
			out(nameToString(schemaName));

			if (!q.null(2))
				outf("; Default character set: %s", nameToString(QName{q.text(2), q.text(3)}).c_str());

			if (!q.null(4))
				outf("; Default SQL SECURITY: %s", q.num(4) ? "DEFINER" : "INVOKER");

			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		if (!first)
		{
			out("\n");
			return Session::SKIP;
		}

		return Session::OBJECT_NOT_FOUND;
	}

	// The security classes of everything of that name; with DETAIL, their
	// access control lists as well.
	Show::State Show::showSecClass(const QName* name, bool detail)
	{
		int count = 0;
		bool failed = false;

		const auto printAcl = [&](MetaQuery& q, unsigned index) {
			if (detail)
			{
				Session::Column column;
				column.subType = isc_blob_acl;
				const ISC_QUAD id = q.blob(index);
				s.printBlob(column, &id, isc_blob_acl, s.feTransaction);
			}
		};

		if (!name)
		{
			MetaQuery q{s, "select sc.rdb$security_class, sc.rdb$acl from system.rdb$database d "
						   "join system.rdb$security_classes sc on d.rdb$security_class = sc.rdb$security_class"};

			while (q.fetch())
			{
				++count;
				outf("Database-wide's sec class %s\n", q.text(0).c_str());
				printAcl(q, 1);
			}

			if (q.failed())
				return Session::ERR;

			return count ? Session::SKIP : Session::OBJECT_NOT_FOUND;
		}

		// select <class>, <acl>, <schema>, <extra> ...
		const auto list = [&](const std::string& sql, const std::function<void(MetaQuery&)>& print) {
			if (failed)
				return;

			MetaQuery q{s, sql};

			while (q.fetch())
			{
				if (!schemaMatches(*name, q.text(2)))
					continue;

				++count;
				print(q);
				printAcl(q, 1);
			}

			if (q.failed())
				failed = true;
		};

		const auto object = lit(name->object);

		list("select sc.rdb$security_class, sc.rdb$acl, rel.rdb$schema_name, rel.rdb$view_blr "
			 "from system.rdb$relations rel join system.rdb$security_classes sc "
			 "on rel.rdb$security_class = sc.rdb$security_class where rel.rdb$relation_name = " +
				 object + " order by rel.rdb$schema_name",
			[&](MetaQuery& q) {
				outf("%s's main sec class %s\n", q.null(3) ? "Table" : "View", q.text(0).c_str());
			});

		list("select sc.rdb$security_class, sc.rdb$acl, rel.rdb$schema_name, rel.rdb$view_blr "
			 "from system.rdb$relations rel join system.rdb$security_classes sc "
			 "on rel.rdb$default_class = sc.rdb$security_class where rel.rdb$relation_name = " +
				 object + " order by rel.rdb$schema_name",
			[&](MetaQuery& q) {
				outf("%s's default sec class %s\n", q.null(3) ? "Table" : "View", q.text(0).c_str());
			});

		list("select sc.rdb$security_class, sc.rdb$acl, rf.rdb$schema_name, rf.rdb$field_name "
			 "from system.rdb$relation_fields rf join system.rdb$security_classes sc "
			 "on rf.rdb$security_class = sc.rdb$security_class where rf.rdb$relation_name = " +
				 object + " order by rf.rdb$schema_name, rf.rdb$field_position",
			[&](MetaQuery& q) {
				// the class comes with the padding of its column
				outf("   Field %s - sec class %s\n", nameToString(q.text(3)).c_str(), rawName(q.text(0)).c_str());
			});

		struct Kind
		{
			const char* table;
			const char* column;
			const char* more;
			const char* label;
		};

		static const Kind kinds[] = {
			{"rdb$procedures", "rdb$procedure_name", " and o.rdb$package_name is null", "Procedure"},
			{"rdb$functions", "rdb$function_name", " and o.rdb$package_name is null", "Function"},
			{"rdb$packages", "rdb$package_name", "", "Package"},
			{"rdb$generators", "rdb$generator_name", "", "Sequence"},
			{"rdb$exceptions", "rdb$exception_name", "", "Exception"},
		};

		for (const auto& kind : kinds)
		{
			list(std::string{"select sc.rdb$security_class, sc.rdb$acl, o.rdb$schema_name from system."} +
					 kind.table + " o join system.rdb$security_classes sc "
								  "on o.rdb$security_class = sc.rdb$security_class where o." +
					 kind.column + " = " + object + kind.more + " order by o.rdb$schema_name",
				[&](MetaQuery& q) { outf("%s's sec class %s\n", kind.label, q.text(0).c_str()); });
		}

		if (name->schema.empty())
		{
			list("select sc.rdb$security_class, sc.rdb$acl, cast(null as char(1)) from system.rdb$schemas sch "
				 "join system.rdb$security_classes sc on sch.rdb$security_class = sc.rdb$security_class "
				 "where sch.rdb$schema_name = " +
					 object,
				[&](MetaQuery& q) { outf("Schema's sec class %s\n", q.text(0).c_str()); });
		}

		if (failed)
			return Session::ERR;

		return count ? Session::SKIP : Session::OBJECT_NOT_FOUND;
	}

	Show::State Show::showTable(const QName& name, bool isView)
	{
		bool first = true;
		const QName name1 = name;
		const QName name2 = !name1.package.empty() ? name1 : QName{name.object, "", name.schema};

		MetaQuery rel{s, "select rdb$relation_name, rdb$schema_name, rdb$package_name, rdb$view_blr, "
						 "rdb$sql_security, rdb$external_file, rdb$view_source from system.rdb$relations "
						 "where (rdb$relation_name = " +
							 lit(name1.object) + " and " + eqv("rdb$package_name", name1.package) +
							 ") or (rdb$relation_name = " + lit(name2.object) + " and " +
							 eqv("rdb$package_name", name2.package) + ") order by rdb$schema_name, rdb$package_name"};

		while (rel.fetch())
		{
			const QName relationName{rel.text(0), rel.text(1), rel.text(2)};

			if (!schemaMatches(name1, relationName.schema) && !schemaMatches(name2, relationName.schema))
				continue;

			if (isView == rel.null(3))
				continue;

			first = false;
			outf("%s: %s\n", isView ? "View" : "Table", nameToString(relationName).c_str());

			if (!rel.null(4))
				outf("SQL SECURITY: %s\n", rel.num(4) ? "DEFINER" : "INVOKER");

			if (!rel.null(5))
				outf("External file: %s\n", rel.text(5).c_str());

			{
				MetaQuery f{s,
					"select fld.rdb$field_name, fld.rdb$schema_name, rfr.rdb$field_name, fld.rdb$system_flag, "
					"fld.rdb$dimensions, fld.rdb$computed_blr, fld.rdb$computed_source, fld.rdb$field_type, "
					"fld.rdb$field_sub_type, fld.rdb$field_precision, fld.rdb$field_scale, "
					"fld.rdb$character_set_id, rfr.rdb$collation_id, fld.rdb$collation_id, fld.rdb$segment_length, "
					"rfr.rdb$null_flag, fld.rdb$null_flag, rfr.rdb$base_field, rfr.rdb$generator_name, "
					"rfr.rdb$identity_type, rfr.rdb$default_source, fld.rdb$default_source, "
					"fld.rdb$validation_source "
					"from system.rdb$relation_fields rfr join system.rdb$fields fld "
					"on fld.rdb$schema_name is not distinct from rfr.rdb$field_source_schema_name "
					"and fld.rdb$field_name = rfr.rdb$field_source where " +
						eqv("rfr.rdb$schema_name", relationName.schema) + " and " +
						eqv("rfr.rdb$package_name", relationName.package) + " and rfr.rdb$relation_name = " +
						lit(relationName.object) + " order by rfr.rdb$field_position, rfr.rdb$field_name"};

				while (f.fetch())
				{
					const QName domainName{f.text(0), f.text(1)};
					const auto columnName = f.text(2);
					const int type = static_cast<int>(f.num(7));
					const int subType = static_cast<int>(f.num(8));

					outf("%-31s ", nameToString(columnName).c_str());

					if (!(implicitDomain(domainName.object) && f.num(3) != 1))
						outf("(%s) ", nameToString(domainName).c_str());

					if (!f.null(4))
					{
						out("ARRAY OF ");
						arrayDimensions(domainName);
						out("\n                                ");
					}

					if (!f.null(5) && !isView)
					{
						out("Computed by: ");

						if (!f.null(6))
							printBlob(f.blob(6));

						out("\n");
						continue;
					}

					if (!printNumericType(domainName, type, subType, static_cast<int>(f.num(9)),
							static_cast<int>(f.num(10))))
					{
						return Session::ERR;
					}

					const int charSetId = static_cast<int>(f.num(11));
					const int collation = static_cast<int>(!f.null(12) ? f.num(12) : f.num(13));

					if (type == blr_text || type == blr_varying)
					{
						outf("(%d)", static_cast<int>(fieldLength(domainName)));

						if (subType != 1)
							showCharsets(charSetId, collation);
					}

					if (type == blr_blob)
					{
						outf(" segment %u, subtype ", static_cast<unsigned>(f.num(14)) & 0xffff);

						if (subType >= 0 && subType <= MAX_BLOBSUBTYPES)
							out(BLOB_SUB_TYPES[subType]);
						else
							outf("%d", subType);

						if (subType == 1)
							showCharsets(charSetId, collation);
					}

					if (!f.null(5))
					{
						out(" Expression\n");
						continue;
					}

					if (f.num(15) == 1 || f.num(16) == 1 || (!f.null(17) && !nullFlag(relationName, columnName)))
						out(" Not Null ");
					else
						out(" Nullable ");

					if (!f.null(18))
						outf("Identity (%s)", f.num(19) == 1 ? "by default" : f.num(19) == 0 ? "always" : "");

					if (!f.null(20))
						printBlob(f.blob(20));
					else if (!f.null(21))
						printBlob(f.blob(21));

					out("\n");

					if (!f.null(22))
					{
						out("                                ");
						printBlob(f.blob(22));
						out("\n");
					}
				}

				if (f.failed())
					return Session::ERR;
			}

			if (!rel.null(3))
			{
				out("View Source:\n==== ======\n");

				if (!rel.null(6))
					printBlob(rel.blob(6));

				out("\n");
			}

			if (!relationName.package.empty())
				continue;

			std::string columns;

			{
				MetaQuery relc1{s, "select rdb$index_name, rdb$schema_name, rdb$constraint_name, "
								   "rdb$constraint_type from system.rdb$relation_constraints where " +
									   eqv("rdb$schema_name", relationName.schema) + " and rdb$relation_name = " +
									   lit(relationName.object) + " order by rdb$constraint_type, rdb$constraint_name"};

				while (relc1.fetch())
				{
					const QName indexName1{relc1.text(0), relc1.text(1)};
					const auto constraintName = relc1.text(2);
					const auto type = relc1.text(3);
					indexSegments(columns, indexName1);
					bool isPK = false, isUK = false;

					if (type.starts_with("PRIMARY"))
					{
						isPK = true;
						outf("CONSTRAINT %s:\n", nameToString(constraintName).c_str());
						outf("  Primary key (%s)", columns.c_str());
					}
					else if (type.starts_with("UNIQUE"))
					{
						isUK = true;
						outf("CONSTRAINT %s:\n", nameToString(constraintName).c_str());
						outf("  Unique key (%s)", columns.c_str());
					}
					else if (type.starts_with("FOREIGN"))
					{
						outf("CONSTRAINT %s:\n", nameToString(constraintName).c_str());
						outf("  Foreign key (%s)", columns.c_str());

						MetaQuery relc2{s,
							"select relc2.rdb$index_name, relc2.rdb$schema_name, relc2.rdb$relation_name, "
							"refc.rdb$update_rule, refc.rdb$delete_rule "
							"from system.rdb$relation_constraints relc2 join system.rdb$ref_constraints refc "
							"on relc2.rdb$schema_name is not distinct from nullif(refc.rdb$const_schema_name_uq, '') "
							"and relc2.rdb$constraint_name = refc.rdb$const_name_uq where " +
								eqv("refc.rdb$schema_name", relc1.text(1)) + " and refc.rdb$constraint_name = " +
								lit(constraintName)};

						while (relc2.fetch())
						{
							indexSegments(columns, QName{relc2.text(0), relc2.text(1)});
							outf("    References %s (%s)", nameToString(QName{relc2.text(2), relc2.text(1)}).c_str(),
								columns.c_str());

							if (!relc2.null(3))
								riActionPrint(relc2.text(3), " On Update", false);

							if (!relc2.null(4))
								riActionPrint(relc2.text(4), " On Delete", false);

							out("\n");
						}

						if (relc2.failed())
							return Session::ERR;
					}

					if (isPK || isUK)
					{
						MetaQuery idx{s, "select rdb$index_name, rdb$index_type from system.rdb$indices where " +
											 eqv("rdb$schema_name", indexName1.schema) +
											 " and rdb$package_name is null and rdb$index_name = " +
											 lit(indexName1.object)};

						while (idx.fetch())
						{
							const bool explicitIndex =
								((isPK && !implicitName(idx.text(0), "RDB$PRIMARY")) ||
									(isUK && !implicitDomain(indexName1.object))) &&
								constraintName != indexName1.object;
							const bool descendingIndex = !idx.null(1) && idx.num(1) == 1;

							if (explicitIndex || descendingIndex)
								outf(" uses explicit %s index", descendingIndex ? "descending" : "ascending");

							if (explicitIndex)
								outf(" %s", nameToString(indexName1.object).c_str());

							out("\n");
						}

						if (idx.failed())
							return Session::ERR;
					}
				}

				if (relc1.failed())
					return Session::ERR;
			}

			{
				MetaQuery q{s, "select r_c.rdb$constraint_name, c_c.rdb$trigger_name "
							   "from system.rdb$relation_constraints r_c join system.rdb$check_constraints c_c "
							   "on r_c.rdb$schema_name is not distinct from c_c.rdb$schema_name "
							   "and r_c.rdb$constraint_name = c_c.rdb$constraint_name where " +
								   eqv("r_c.rdb$schema_name", relationName.schema) + " and r_c.rdb$relation_name = " +
								   lit(relationName.object) + " and r_c.rdb$constraint_type = 'NOT NULL'"};

				while (q.fetch())
				{
					if (!implicitName(q.text(0), "INTEG_"))
					{
						outf("CONSTRAINT %s:\n", nameToString(q.text(0)).c_str());
						outf("  Not Null Column (%s)\n", nameToString(q.text(1)).c_str());
					}
				}

				if (q.failed())
					return Session::ERR;
			}

			showCheck(&relationName);
			showTrigger(&relationName, false, false);
			showPubTable(relationName);
		}

		if (rel.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showTrigger(const QName* name, bool showSource, bool isTriggerName)
	{
		bool first = true;

		if (!name)
		{
			bool hasDbTrigger = false;

			{
				MetaQuery q{s, "select rdb$trigger_name, rdb$schema_name, rdb$system_flag, rdb$valid_blr "
							   "from system.rdb$triggers where (rdb$system_flag = 0 or rdb$system_flag is null) "
							   "and rdb$relation_name is null order by rdb$schema_name, rdb$trigger_name"};

				while (q.fetch())
				{
					hasDbTrigger = true;
					out(nameToString(QName{q.text(0), q.text(1)}));

					if (q.num(2) == 1)
						out("; System");

					if (!(q.null(3) || q.num(3)))
						out("; Invalid");

					out("\n");
				}

				if (q.failed())
					return Session::ERR;
			}

			MetaQuery q{s, "select trg.rdb$trigger_name, trg.rdb$schema_name, trg.rdb$relation_name, "
						   "trg.rdb$system_flag, trg.rdb$valid_blr "
						   "from system.rdb$triggers trg join system.rdb$relations rel "
						   "on trg.rdb$schema_name is not distinct from rel.rdb$schema_name "
						   "and trg.rdb$relation_name = rel.rdb$relation_name "
						   "where (trg.rdb$system_flag = 0 or trg.rdb$system_flag is null) "
						   "order by trg.rdb$schema_name, trg.rdb$relation_name, trg.rdb$trigger_name"};

			while (q.fetch())
			{
				if (first)
				{
					if (hasDbTrigger)
						out("\n");

					first = false;
				}

				out(nameToString(QName{q.text(0), q.text(1)}));

				if (!q.null(2))
					outf("; Table: %s", nameToString(q.text(2)).c_str());

				if (q.num(3) == 1)
					out("; System");

				if (!(q.null(4) || q.num(4)))
					out("; Invalid");

				out("\n");
			}

			if (q.failed())
				return Session::ERR;

			return first && !hasDbTrigger ? Session::OBJECT_NOT_FOUND : Session::SKIP;
		}

		MetaQuery q{s, "select rdb$trigger_name, rdb$schema_name, rdb$relation_name, rdb$sql_security, "
					   "rdb$trigger_sequence, rdb$trigger_type, rdb$trigger_inactive, rdb$entrypoint, "
					   "rdb$engine_name, rdb$trigger_source from system.rdb$triggers where (" +
						   std::string{isTriggerName ? "rdb$trigger_name" : "rdb$relation_name"} + " = " +
						   lit(name->object) +
						   ") and (rdb$system_flag = 0 or rdb$system_flag is null) "
						   "order by rdb$schema_name, rdb$relation_name, rdb$trigger_type, rdb$trigger_sequence, "
						   "rdb$trigger_name"};

		while (q.fetch())
		{
			const QName triggerName{q.text(0), q.text(1)};

			if (!schemaMatches(*name, triggerName.schema))
				continue;

			if (first)
			{
				if (!q.null(2))
					outf("\nTriggers on Table %s:\n", nameToString(QName{q.text(2), q.text(1)}).c_str());

				first = false;
			}

			outf("%s, Sequence: %d, Type: %s, %s%s\n",
				(isTriggerName ? nameToString(triggerName) : nameToString(triggerName.object)).c_str(),
				static_cast<int>(q.num(4)), triggerAction(q.num(5)).c_str(), q.num(6) ? "Inactive" : "Active",
				q.null(3) ? "" : q.num(3) ? ", SQL SECURITY DEFINER" : ", SQL SECURITY INVOKER");

			if (showSource)
			{
				if (!q.null(7))
					outf("External name: %s\n", q.text(7).c_str());

				if (!q.null(8))
					outf("Engine: %s\n", q.text(8).c_str());

				if (!q.null(9))
				{
					out("Trigger text:\n");
					out("=============================================================================\n");
					printBlob(q.blob(9));
					out("\n=============================================================================\n");
				}
			}
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	Show::State Show::showUsers()
	{
		State rc = Session::OBJECT_NOT_FOUND;

		MetaQuery q{s, "select cast(case when coalesce(MON$USER, SEC$USER_NAME) = current_user then '#' "
					   "when SEC$USER_NAME is distinct from null then ' ' else '-' end as char(1)), "
					   "cast(coalesce(MON$USER, SEC$USER_NAME) as varchar(252)), cast(count(MON$USER) as integer) "
					   "from SYSTEM.mon$attachments m full join SYSTEM.sec$users u on m.MON$USER = u.SEC$USER_NAME "
					   "where coalesce(MON$SYSTEM_FLAG, 0) = 0 "
					   "group by MON$USER, SEC$USER_NAME order by coalesce(MON$USER, SEC$USER_NAME)"};

		while (q.fetch())
		{
			if (rc == Session::OBJECT_NOT_FOUND)
			{
				out("Users in the database\n");
				rc = Session::SKIP;
			}

			const auto mark = q.padded(0);
			outf("%3d %c%s\n", static_cast<int>(q.num(2)), mark.empty() ? ' ' : mark[0], q.padded(1).c_str());
		}

		if (q.failed())
			rc = Session::ERR;

		return rc;
	}

	Show::State Show::showWireStats()
	{
		Session::WireStats stats;
		return s.printWireStats(stats, true) ? Session::SKIP : Session::ERR;
	}

	void Show::printConstantType(const std::string& field, const std::string& schema)
	{
		MetaQuery q{s, "select rdb$field_name, rdb$schema_name, rdb$system_flag, rdb$field_type, "
					   "rdb$field_sub_type, rdb$field_precision, rdb$field_scale, rdb$character_length, "
					   "rdb$character_set_id, rdb$collation_id, rdb$default_source from system.rdb$fields "
					   "where rdb$schema_name = " +
						   lit(schema) + " and rdb$field_name = " + lit(field)};

		while (q.fetch())
		{
			const QName domainName{q.text(0), q.text(1)};
			const int type = static_cast<int>(q.num(3));
			const int subType = static_cast<int>(q.num(4));

			if (!implicitDomain(domainName.object) || q.num(2) == 1)
				outf("(%s) ", domainName.object.c_str());

			if (!printNumericType(domainName, type, subType, static_cast<int>(q.num(5)), static_cast<int>(q.num(6))))
				return;

			if ((type == blr_text || type == blr_varying) && !q.null(7))
				outf("(%d)", static_cast<int>(q.num(7)));

			if (((type == blr_text || type == blr_varying) && subType != 1) || (type == blr_blob && subType == 1))
				showCharsets(static_cast<int>(q.num(8)), static_cast<int>(q.num(9)));

			if (implicitDomain(domainName.object) && !q.null(10))
			{
				out(" ");
				printBlob(q.blob(10));
			}
		}
	}

	Show::State Show::showConstants(const QName* name, const char* msg)
	{
		bool first = true;
		const std::string columns =
			"select rdb$constant_name, rdb$package_name, rdb$schema_name, rdb$private_flag, rdb$field_source, "
			"rdb$field_source_schema_name from system.rdb$constants ";

		MetaQuery q{s, name ?
						   columns + "where rdb$package_name = " + lit(name->package) +
							   " and rdb$constant_name = " + lit(name->object) + " order by rdb$constant_name" :
						   columns + "order by rdb$schema_name, rdb$package_name, rdb$constant_name"};

		while (q.fetch())
		{
			if (name && !schemaMatches(*name, q.text(2)))
				continue;

			if (first && msg)
				outf("%s\n", msg);

			first = false;
			outf("%s (%s %s)%-20s", q.text(0).c_str(), q.text(1).c_str(), !q.null(3) && q.num(3) != 0 ? "BODY" : "HEADER",
				" ");
			printConstantType(q.text(4), q.text(5));
			out("\n");
		}

		if (q.failed())
			return Session::ERR;

		return first ? Session::OBJECT_NOT_FOUND : Session::SKIP;
	}

	bool Session::getWireStats(WireStats& stats, bool initial)
	{
		if (!db)
			return false;

		static const unsigned char items[] = {fb_info_wire_snd_packets, fb_info_wire_rcv_packets,
			fb_info_wire_out_packets, fb_info_wire_in_packets, fb_info_wire_snd_bytes, fb_info_wire_rcv_bytes,
			fb_info_wire_out_bytes, fb_info_wire_in_bytes, fb_info_wire_roundtrips, isc_info_end};

		unsigned char buffer[128] = {};
		db->getInfo(&status, sizeof(items), items, sizeof(buffer), buffer);

		if (failed())
			return false;

		for (const unsigned char* p = buffer; p < buffer + sizeof(buffer) - 3;)
		{
			const unsigned char item = *p++;

			if (item == isc_info_end || item == isc_info_truncated || item == isc_info_error)
				break;

			const unsigned length = p[0] | (p[1] << 8);
			p += 2;

			if (p + length > buffer + sizeof(buffer))
				break;

			unsigned long long value = 0;

			for (unsigned i = 0; i < length && i < 8; ++i)
				value |= static_cast<unsigned long long>(p[i]) << (8 * i);

			p += length;
			unsigned long long* field = nullptr;

			switch (item)
			{
				case fb_info_wire_snd_packets:
					field = &stats.sndPackets;
					break;
				case fb_info_wire_rcv_packets:
					field = &stats.rcvPackets;
					break;
				case fb_info_wire_out_packets:
					field = &stats.outPackets;
					break;
				case fb_info_wire_in_packets:
					field = &stats.inPackets;
					break;
				case fb_info_wire_snd_bytes:
					field = &stats.sndBytes;
					break;
				case fb_info_wire_rcv_bytes:
					field = &stats.rcvBytes;
					break;
				case fb_info_wire_out_bytes:
					field = &stats.outBytes;
					break;
				case fb_info_wire_in_bytes:
					field = &stats.inBytes;
					break;
				case fb_info_wire_roundtrips:
					field = &stats.roundtrips;
					break;
			}

			if (field)
				*field = initial ? value : value - *field;
		}

		return true;
	}

	bool Session::printWireStats(WireStats& stats, bool initial)
	{
		if (!getWireStats(stats, initial))
		{
			errmsg();
			return false;
		}

		diagf("Wire logical statistics:\n");
		diagf("  send packets = %8lld\n", static_cast<long long>(stats.outPackets));
		diagf("  recv packets = %8lld\n", static_cast<long long>(stats.inPackets));
		diagf("  send bytes   = %8lld\n", static_cast<long long>(stats.outBytes));
		diagf("  recv bytes   = %8lld\n", static_cast<long long>(stats.inBytes));
		diagf("Wire physical statistics:\n");
		diagf("  send packets = %8lld\n", static_cast<long long>(stats.sndPackets));
		diagf("  recv packets = %8lld\n", static_cast<long long>(stats.rcvPackets));
		diagf("  send bytes   = %8lld\n", static_cast<long long>(stats.sndBytes));
		diagf("  recv bytes   = %8lld\n", static_cast<long long>(stats.rcvBytes));
		diagf("  roundtrips   = %8lld\n", static_cast<long long>(stats.roundtrips));
		return true;
	}
}  // namespace fbq
