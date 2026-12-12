// -x / -a: the metadata of the database as a script, as isql's extract.epp
// writes it.
#include "extract.h"

#include <cstdlib>

namespace fbq
{
	namespace
	{
		const char* const PROC_TERM = "^";

		// 'text', the quotes inside doubled
		std::string sqlQuoted(std::string_view text)
		{
			std::string result{"'"};

			for (const char c : text)
			{
				if (c == '\'')
					result += c;

				result += c;
			}

			return result + "'";
		}

		bool isText(int type)
		{
			return type == blr_text || type == blr_varying;
		}

		const char* const INTEGRAL_SUB_TYPES[] = {"UNKNOWN", "NUMERIC", "DECIMAL"};
		const char* const UDF_PARAM_TYPES[] = {
			" BY VALUE", "", " BY DESCRIPTOR", "", " BY SCALAR_ARRAY", " NULL", " ERROR-type-unknown"};
		constexpr int MAX_UDFPARAM_TYPES = 6;

		const char* const USER_FLAG = "(rdb$system_flag <> 1 or rdb$system_flag is null)";
	}  // namespace

	// isql -x / -a: connect, write the script, disconnect.
	int Session::runExtract(bool all, const std::string& targetDb)
	{
		if (!initialOutputFile.empty() && newOutput(initialOutputFile) == FAIL)
			return 1;

		if (dbName.empty())
			return 0;

		interactive = false;
		int result = 1;

		if (newDatabase(dbName, user.c_str(), password.c_str(), numBuffers, role.c_str(), false) == SKIP)
		{
			Extract extract{*this};
			result = extract.run(all, targetDb);
			disconnect(true);
		}

		flushOutput();
		return result;
	}

	int Extract::run(bool all, const std::string& targetDb)
	{
		// isql reads the version once more here: a dialect warning comes twice
		s.getVersion(false);

		if (s.sqlDialect != s.dbDialect)
		{
			outf("/*=========================================================*/\n");
			outf("/*=                                                      ==*/\n");
			outf("/*=     Command Line -sqldialect %d is overwritten by    ==*/\n", s.sqlDialect);
			outf("/*=     Database SQL Dialect %d.                          ==*/\n", s.dbDialect);
			outf("/*=                                                      ==*/\n");
			outf("/*=========================================================*/\n");
		}

		out("\n");
		outf("SET SQL DIALECT %d; \n", s.dbDialect);
		out("\n");

		if (!s.frontendTransaction())
			return 1;

		listCreateDb(targetDb);
		listFilters();
		listSchemas();
		listCharsets();
		listCollations();
		listGenerators();
		listDomains();
		listAllTables(all);
		listFunctionsLegacy();
		listFunctionHeaders();
		listProcedureHeaders();
		listPackageHeaders();
		listIndexes();
		listForeign();
		listViews();
		listExceptions();
		listFunctionBodies();
		listProcedureBodies();
		listPackageBodies();
		listDomainConstraints();
		listCheck();
		listRelationComputed(all);
		listAllTriggers();
		listGrants(true, s.term.c_str());
		showMaps(true, nullptr);
		showComments(true, "\n/* Comments for database objects. */\n");

		if (s.feTransaction && !s.commit(s.feTransaction))
			return 1;

		return 0;
	}

	int Extract::charLength(int fieldLength, bool characterLengthNull, int characterLength, bool charSetNull,
		int charSetId)
	{
		if (!characterLengthNull && characterLength != 0)
			return characterLength;

		if (!charSetNull)
		{
			MetaQuery q{s, "select rdb$bytes_per_character from system.rdb$character_sets "
						   "where rdb$character_set_id = " +
							   std::to_string(charSetId) + " and rdb$bytes_per_character > 0"};

			while (q.fetch())
				fieldLength = static_cast<short>(fieldLength / q.num(0));
		}

		return fieldLength;
	}

	// The type of a column that has no domain of its own: TYPE(n)[dims]
	// SUB_TYPE x SEGMENT SIZE n.
	bool Extract::printFieldType(const FieldType& f)
	{
		if (!printNumericType(f.name, f.type, f.subType, f.precision, f.scale))
			return false;

		if (isText(f.type))
			outf("(%d)", charLength(f.length, f.charLengthNull, f.charLength, f.charSetNull, f.charSetId));

		if (f.hasDimensions)
			arrayDimensions(f.name);

		if (f.type == blr_blob)
		{
			out(" SUB_TYPE ");

			if (f.subType > 0 && f.subType <= MAX_BLOBSUBTYPES)
				out(BLOB_SUB_TYPES[f.subType]);
			else
				outf("%d", f.subType);

			outf(" SEGMENT SIZE %u", static_cast<unsigned>(f.segmentLength) & 0xffff);
		}

		return true;
	}

	// One table: CREATE TABLE with its columns and primary and unique keys.
	// True when there is such a table.
	bool Extract::listTable(const QName& relationName)
	{
		bool first = true;
		std::string charSets;
		int relType = 0;
		std::string ss;

		MetaQuery q{s,
			"select rel.rdb$relation_type, rel.rdb$owner_name, rel.rdb$sql_security, rel.rdb$external_file, "
			"fld.rdb$field_name, fld.rdb$schema_name, fld.rdb$system_flag, fld.rdb$field_type, "
			"fld.rdb$field_sub_type, fld.rdb$field_precision, fld.rdb$field_scale, fld.rdb$field_length, "
			"fld.rdb$character_length, fld.rdb$character_set_id, fld.rdb$dimensions, fld.rdb$segment_length, "
			"fld.rdb$collation_id, iif(fld.rdb$computed_blr is null, 0, 1), fld.rdb$computed_source, "
			"rfr.rdb$field_name, rfr.rdb$collation_id, rfr.rdb$default_source, rfr.rdb$generator_name, "
			"rfr.rdb$identity_type, rfr.rdb$null_flag, rfr.rdb$schema_name "
			"from system.rdb$relations rel join system.rdb$relation_fields rfr "
			"on rfr.rdb$schema_name is not distinct from rel.rdb$schema_name and rfr.rdb$package_name is null "
			"and rfr.rdb$relation_name = rel.rdb$relation_name "
			"join system.rdb$fields fld on fld.rdb$schema_name is not distinct from rfr.rdb$field_source_schema_name "
			"and fld.rdb$field_name = rfr.rdb$field_source where " +
				eqv("rel.rdb$schema_name", relationName.schema) + " and rel.rdb$relation_name = " +
				lit(relationName.object) +
				" and rel.rdb$package_name is null order by rfr.rdb$field_position, rfr.rdb$field_name"};

		while (q.fetch())
		{
			if (!q.null(0))
				relType = static_cast<int>(q.num(0));

			FieldType f;
			f.name = QName{q.text(4), q.text(5)};
			f.type = static_cast<int>(q.num(7));
			f.subType = static_cast<int>(q.num(8));
			f.precision = static_cast<int>(q.num(9));
			f.scale = static_cast<int>(q.num(10));
			f.length = static_cast<int>(q.num(11));
			f.charLengthNull = q.null(12);
			f.charLength = static_cast<int>(q.num(12));
			f.charSetNull = q.null(13);
			f.charSetId = static_cast<int>(q.num(13));
			f.hasDimensions = !q.null(14);
			f.segmentLength = static_cast<int>(q.num(15));

			int collation = 0;
			int charSetId = 0;

			if (first)
			{
				first = false;

				outf("\n/* Table: %s, Owner: %s */\n", nameToString(relationName).c_str(),
					nameToString(q.text(1)).c_str());

				if (relType == 4 || relType == 5)
					out("CREATE GLOBAL TEMPORARY TABLE ");
				else
					out("CREATE TABLE ");

				outf("%s ", nameToString(relationName).c_str());

				if (!q.null(2))
					ss = q.num(2) ? "SQL SECURITY DEFINER" : "SQL SECURITY INVOKER";

				if (!q.null(3))
					outf("EXTERNAL FILE %s ", sqlQuoted(q.text(3)).c_str());

				out("(");
			}
			else
				outf(",\n%s", TAB_AS_SPACES);

			const auto columnName = q.text(19);
			outf("%s ", nameToString(columnName).c_str());

			if (!(implicitDomain(f.name.object) && q.num(6) != 1))
			{
				out(nameToString(f.name));

				// only the collation, later
				if (isText(f.type) && !q.null(20))
				{
					collation = static_cast<int>(q.num(20));
					charSetId = f.charSetId;
				}
			}
			else
			{
				if (!printFieldType(f))
					return false;

				if (((isText(f.type) && f.subType == 0) || f.type == blr_blob) && !f.charSetNull)
				{
					if (!q.null(20))
						collation = static_cast<int>(q.num(20));
					else if (!q.null(16))
						collation = static_cast<int>(q.num(16));

					charSetId = f.charSetId;

					if (characterSets(charSetId, collation, defaultCharSetForSchema(relationName.schema),
							Get::CHARSET_ONLY, false, charSets))
					{
						out(charSets);
					}
				}
			}

			// A placeholder: the expression comes with ALTER TABLE, when
			// everything it may use is there.
			if (q.num(17))
			{
				out(" COMPUTED BY ");

				if (!q.null(20))
				{
					std::string collateName;

					if (characterSets(charSetId, collation, defaultCharSetForSchema(relationName.schema),
							Get::COLLATE_ONLY, false, collateName))
					{
						// `charSets` is what the last column with a character set left
						outf("(CAST(NULL AS VARCHAR(1)%s)", charSets.c_str());
						outf("%s)", collateName.c_str());
					}
					else
						out("(NULL)");

					collation = 0;
				}
				else
					out("(NULL)");
			}

			if (!q.null(21))
			{
				out(" ");
				printBlob(q.blob(21), false, true);
			}

			if (!q.null(22))
			{
				MetaQuery gen{s, "select rdb$initial_value, rdb$generator_increment from system.rdb$generators where " +
									 eqv("rdb$schema_name", q.text(25)) + " and rdb$generator_name = " + lit(q.text(22))};

				while (gen.fetch())
				{
					outf(" GENERATED %s AS IDENTITY", q.num(23) == 1 ? "BY DEFAULT" : q.num(23) == 0 ? "ALWAYS" : "");

					const bool printInitial = !gen.null(0) && gen.num(0) != 0;
					const bool printIncrement = !gen.null(1) && gen.num(1) != 1;

					if (printInitial || printIncrement)
					{
						out(" (");

						if (printInitial)
							outf("START WITH %lld%s", gen.num(0), printIncrement ? " " : "");

						if (printIncrement)
							outf("INCREMENT %d", static_cast<int>(gen.num(1)));

						out(")");
					}
				}

				if (gen.failed())
					return false;
			}

			if (q.num(24) == 1)
			{
				MetaQuery con{s, "select con.rdb$constraint_name from system.rdb$relation_constraints rco "
								 "join system.rdb$check_constraints con "
								 "on con.rdb$constraint_name = rco.rdb$constraint_name "
								 "and rco.rdb$schema_name is not distinct from con.rdb$schema_name where " +
									 eqv("con.rdb$schema_name", q.text(25)) + " and con.rdb$trigger_name = " +
									 lit(columnName) + " and rco.rdb$constraint_type = 'NOT NULL' "
													   "and rco.rdb$relation_name = " +
									 lit(relationName.object)};

				while (con.fetch())
				{
					if (!implicitName(con.text(0), "INTEG_"))
						outf(" CONSTRAINT %s", nameToString(con.text(0)).c_str());
				}

				if (con.failed())
					return false;

				out(" NOT NULL");
			}

			if (!q.null(20))
			{
				if (characterSets(charSetId, collation, defaultCharSetForSchema(relationName.schema),
						Get::COLLATE_ONLY, false, charSets))
				{
					out(charSets);
				}
			}
		}

		if (q.failed())
			return false;

		if (!relConstraints(relationName))
			return false;

		if (first)
			return false;

		const char* gttScope = relType == 4 ? "ON COMMIT PRESERVE ROWS" : relType == 5 ? "ON COMMIT DELETE ROWS" : "";

		if (*gttScope || !ss.empty())
			outf(")\n%s%s%s", gttScope, *gttScope && !ss.empty() ? ", " : "", ss.c_str());
		else
			out(")");

		outf("%s\n", s.term.c_str());
		return true;
	}

	// The primary and unique keys of a table, inside its CREATE TABLE.
	bool Extract::relConstraints(const QName& relationName)
	{
		std::string columns;

		MetaQuery q{s, "select idx.rdb$index_name, idx.rdb$schema_name, relc.rdb$constraint_name, "
					   "relc.rdb$constraint_type, idx.rdb$index_type "
					   "from system.rdb$relation_constraints relc join system.rdb$indices idx "
					   "on idx.rdb$schema_name is not distinct from relc.rdb$schema_name "
					   "and idx.rdb$package_name is null and idx.rdb$index_name = relc.rdb$index_name "
					   "where (relc.rdb$constraint_type = 'PRIMARY KEY' or relc.rdb$constraint_type = 'UNIQUE') and " +
						   eqv("relc.rdb$schema_name", relationName.schema) + " and relc.rdb$relation_name = " +
						   lit(relationName.object) + " order by relc.rdb$constraint_type, relc.rdb$constraint_name"};

		while (q.fetch())
		{
			const QName indexName{q.text(0), q.text(1)};
			const auto constraintName = q.text(2);

			out(",\n");

			if (!implicitName(constraintName, "INTEG_"))
				outf("CONSTRAINT %s ", nameToString(constraintName).c_str());

			indexSegments(columns, indexName, 1024);

			const bool isPK = q.text(3).starts_with("PRIMARY");
			outf(isPK ? "PRIMARY KEY (%s)" : "UNIQUE (%s)", columns.c_str());

			const bool explicitIndex = ((isPK && !implicitName(indexName.object, "RDB$PRIMARY")) ||
										   (!isPK && !implicitDomain(indexName.object))) &&
									   constraintName != indexName.object;
			const bool descendingIndex = !q.null(4) && q.num(4) == 1;

			if (explicitIndex || descendingIndex)
			{
				outf(" USING %sINDEX %s", descendingIndex ? "DESCENDING " : "",
					nameToString(indexName.object).c_str());
			}
		}

		return !q.failed();
	}

	// The parameters of a procedure (function: `returnArgument` >= 0) that is
	// not in a package.
	void Extract::routineArgs(const QName& name, bool function, int returnArgument)
	{
		std::string charSets;

		for (int pass = 0; pass < 2; ++pass)
		{
			bool firstTime = true;

			const std::string sql = function ?
				"select prm.rdb$collation_id, prm.rdb$default_source, prm.rdb$null_flag, "
				"prm.rdb$argument_mechanism, prm.rdb$relation_name, prm.rdb$relation_schema_name, "
				"prm.rdb$field_name, prm.rdb$argument_name, fld.rdb$field_name, fld.rdb$schema_name, "
				"fld.rdb$system_flag, fld.rdb$field_type, fld.rdb$field_sub_type, fld.rdb$field_precision, "
				"fld.rdb$field_scale, fld.rdb$field_length, fld.rdb$character_length, fld.rdb$character_set_id, "
				"fld.rdb$collation_id, fld.rdb$default_source, prm.rdb$argument_position "
				"from system.rdb$function_arguments prm join system.rdb$fields fld "
				"on fld.rdb$schema_name is not distinct from prm.rdb$field_source_schema_name "
				"and fld.rdb$field_name = prm.rdb$field_source where " +
					eqv("prm.rdb$schema_name", name.schema) + " and prm.rdb$function_name = " + lit(name.object) +
					" and prm.rdb$package_name is null order by prm.rdb$argument_position" :
				"select prm.rdb$collation_id, prm.rdb$default_source, prm.rdb$null_flag, "
				"prm.rdb$parameter_mechanism, prm.rdb$relation_name, prm.rdb$relation_schema_name, "
				"prm.rdb$field_name, prm.rdb$parameter_name, fld.rdb$field_name, fld.rdb$schema_name, "
				"fld.rdb$system_flag, fld.rdb$field_type, fld.rdb$field_sub_type, fld.rdb$field_precision, "
				"fld.rdb$field_scale, fld.rdb$field_length, fld.rdb$character_length, fld.rdb$character_set_id, "
				"fld.rdb$collation_id, fld.rdb$default_source, prm.rdb$parameter_number "
				"from system.rdb$procedure_parameters prm join system.rdb$fields fld "
				"on fld.rdb$schema_name is not distinct from prm.rdb$field_source_schema_name "
				"and fld.rdb$field_name = prm.rdb$field_source where " +
					eqv("prm.rdb$schema_name", name.schema) + " and prm.rdb$procedure_name = " + lit(name.object) +
					" and prm.rdb$parameter_type = " + std::to_string(pass) +
					" and prm.rdb$package_name is null order by prm.rdb$parameter_number";

			MetaQuery q{s, sql};

			while (q.fetch())
			{
				if (function && ((pass == 0) == (q.num(20) == returnArgument)))
					continue;

				const bool notNull = !q.null(2) && q.num(2);
				const QName relationName{q.text(4), q.text(5)};
				const auto relationField = q.text(6);
				const QName fieldName{q.text(8), q.text(9)};
				const int type = static_cast<int>(q.num(11));
				const int subType = static_cast<int>(q.num(12));

				if (firstTime)
				{
					firstTime = false;
					out(pass == 0 ? "(" : function ? "RETURNS " : "RETURNS (");
				}
				else
					out(",\n");

				if (pass == 0 || !function)
					outf("%s ", nameToString(q.text(7)).c_str());

				const bool basedOnColumn = !relationName.object.empty() && !relationField.empty();

				if (!implicitDomain(fieldName.object) || q.num(10) == 1 || basedOnColumn)
				{
					if (q.num(3) == 1)
						out("TYPE OF ");

					if (basedOnColumn)
					{
						outf("COLUMN %s.%s", nameToString(relationName).c_str(),
							nameToString(relationField).c_str());
					}
					else
						out(nameToString(fieldName));

					if (isText(type) && !q.null(0))
					{
						if (characterSets(static_cast<int>(q.num(17)), static_cast<int>(q.num(0)),
								defaultCharSetForSchema(name.schema), Get::COLLATE_ONLY, notNull, charSets))
						{
							out(charSets);
						}
					}
					else if (notNull)
						out(" NOT NULL");

					if (pass == 0 && !q.null(1))
					{
						out(" ");
						printBlob(q.blob(1), false, true);
					}
				}
				else
				{
					if (!printNumericType(fieldName, type, subType, static_cast<int>(q.num(13)),
							static_cast<int>(q.num(14))))
					{
						return;
					}

					if (isText(type))
					{
						outf("(%d)", charLength(static_cast<int>(q.num(15)), q.null(16), static_cast<int>(q.num(16)),
										 q.null(17), static_cast<int>(q.num(17))));
					}

					if ((!q.null(18) || !q.null(17)) && !(isText(type) && subType != 0))
					{
						const int collation = static_cast<int>(!q.null(0) ? q.num(0) : q.num(18));

						if (characterSets(static_cast<int>(q.num(17)), collation,
								defaultCharSetForSchema(name.schema), Get::BOTH, notNull, charSets))
						{
							out(charSets);
						}
					}
					else if (notNull)
						out(" NOT NULL");

					if (pass == 0)
					{
						if (!q.null(1))
						{
							out(" ");
							printBlob(q.blob(1), false, true);
						}
						else if (!q.null(19))
						{
							out(" ");
							printBlob(q.blob(19), false, true);
						}
					}
				}
			}

			if (q.failed())
				return;

			if (!firstTime)
				out(pass == 0 || !function ? ")\n" : "\n");
		}
	}

	void Extract::listDomainConstraints()
	{
		bool first = true;

		MetaQuery q{s, "select rdb$field_name, rdb$schema_name, rdb$validation_source from system.rdb$fields where " +
						   notImplicitDomain("rdb$field_name") +
						   " and rdb$system_flag <> 1 and rdb$validation_source is not null "
						   "order by rdb$schema_name, rdb$field_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/* Domain constraints */\n");
				first = false;
			}

			outf("ALTER DOMAIN %s ADD CONSTRAINT", nameToString(QName{q.text(0), q.text(1)}).c_str());
			outf("\n%s ", TAB_AS_SPACES);
			printValidation(q.blob(2), false);
			outf("%s\n", s.term.c_str());
		}
	}

	// ALTER TABLE ... ALTER <column> TYPE ... COMPUTED BY, now that
	// everything an expression may use is there.
	void Extract::listRelationComputed(bool all)
	{
		QName lastRelation;
		std::string charSets;

		MetaQuery q{s,
			"select rel.rdb$flags, rel.rdb$security_class, rel.rdb$relation_name, rel.rdb$schema_name, "
			"fld.rdb$field_name, fld.rdb$schema_name, fld.rdb$system_flag, fld.rdb$field_type, "
			"fld.rdb$field_sub_type, fld.rdb$field_precision, fld.rdb$field_scale, fld.rdb$field_length, "
			"fld.rdb$character_length, fld.rdb$character_set_id, fld.rdb$dimensions, fld.rdb$segment_length, "
			"fld.rdb$collation_id, fld.rdb$computed_source, rfr.rdb$field_name, rfr.rdb$collation_id "
			"from system.rdb$relations rel join system.rdb$relation_fields rfr "
			"on rfr.rdb$schema_name is not distinct from rel.rdb$schema_name and rfr.rdb$package_name is null "
			"and rfr.rdb$relation_name = rel.rdb$relation_name "
			"join system.rdb$fields fld on rfr.rdb$field_source_schema_name is not distinct from fld.rdb$schema_name "
			"and rfr.rdb$field_source = fld.rdb$field_name "
			"where (rel.rdb$system_flag <> 1 or rel.rdb$system_flag is null) and rel.rdb$view_blr is null "
			"and rel.rdb$package_name is null and fld.rdb$computed_blr is not null "
			"order by rel.rdb$schema_name, rel.rdb$relation_name, rfr.rdb$field_position, rfr.rdb$field_name"};

		while (q.fetch())
		{
			if ((q.null(0) || !(q.num(0) & 1)) && !all)
				continue;

			int collation = 0;
			int charSetId = 0;

			const QName relationName{q.text(2), q.text(3)};

			FieldType f;
			f.name = QName{q.text(4), q.text(5)};
			f.type = static_cast<int>(q.num(7));
			f.subType = static_cast<int>(q.num(8));
			f.precision = static_cast<int>(q.num(9));
			f.scale = static_cast<int>(q.num(10));
			f.length = static_cast<int>(q.num(11));
			f.charLengthNull = q.null(12);
			f.charLength = static_cast<int>(q.num(12));
			f.charSetNull = q.null(13);
			f.charSetId = static_cast<int>(q.num(13));
			f.hasDimensions = !q.null(14);
			f.segmentLength = static_cast<int>(q.num(15));

			if (!all && !q.text(1).starts_with("SQL$"))
				continue;

			if (lastRelation.object.empty())
				out("\n/* Computed fields */\n\n");

			if (lastRelation != relationName)
			{
				if (!lastRelation.object.empty())
					outf("%s\n\n", s.term.c_str());

				outf("ALTER TABLE %s", nameToString(relationName).c_str());
				lastRelation = relationName;
			}
			else
				out(",");

			outf("\n%sALTER %s ", TAB_AS_SPACES, nameToString(q.text(18)).c_str());
			out("TYPE ");

			if (!(implicitDomain(f.name.object) && q.num(6) != 1))
			{
				out(nameToString(f.name));

				if (isText(f.type) && !q.null(19))
				{
					collation = static_cast<int>(q.num(19));
					charSetId = f.charSetId;

					if (characterSets(charSetId, collation, defaultCharSetForSchema(relationName.schema),
							Get::COLLATE_ONLY, false, charSets))
					{
						out(charSets);
					}
				}
			}
			else
			{
				if (!printFieldType(f))
					return;

				if (((isText(f.type) && f.subType == 0) || f.type == blr_blob) && !f.charSetNull)
				{
					charSets.clear();

					if (!q.null(19))
						collation = static_cast<int>(q.num(19));
					else if (!q.null(16))
						collation = static_cast<int>(q.num(16));

					charSetId = f.charSetId;

					if (charSetId != defaultCharSetForSchema(relationName.schema))
					{
						if (characterSets(charSetId, collation, defaultCharSetForSchema(relationName.schema),
								Get::CHARSET_ONLY, false, charSets))
						{
							out(charSets);
						}
					}
				}
			}

			out(" COMPUTED BY ");

			if (!q.null(17))
				printValidation(q.blob(17), true);
		}

		if (q.failed())
			return;

		if (!lastRelation.object.empty())
			outf("%s\n\n", s.term.c_str());
	}

	void Extract::listExceptions()
	{
		bool first = true;

		MetaQuery q{s, "select rdb$exception_name, rdb$schema_name, rdb$message from system.rdb$exceptions "
					   "order by rdb$schema_name, rdb$exception_name"};

		while (q.fetch())
		{
			if (first)
				out("\n/*  Exceptions */\n");

			first = false;
			outf("CREATE EXCEPTION %s %s%s\n", nameToString(QName{q.text(0), q.text(1)}).c_str(),
				sqlQuoted(q.padded(2)).c_str(), s.term.c_str());
		}
	}

	void Extract::listFilters()
	{
		bool first = true;

		MetaQuery q{s, "select rdb$function_name, rdb$input_sub_type, rdb$output_sub_type, rdb$entrypoint, "
					   "rdb$module_name from system.rdb$filters order by rdb$function_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/*  BLOB Filter declarations */\n");
				first = false;
			}

			outf("DECLARE FILTER %s INPUT_TYPE %d OUTPUT_TYPE %d\n", nameToString(q.text(0)).c_str(),
				static_cast<int>(q.num(1)), static_cast<int>(q.num(2)));
			outf("%sENTRY_POINT %s MODULE_NAME %s%s\n\n", TAB_AS_SPACES, sqlQuoted(q.text(3)).c_str(),
				sqlQuoted(q.text(4)).c_str(), s.term.c_str());
		}
	}

	void Extract::listForeign()
	{
		std::string columns;

		MetaQuery q{s,
			"select relc1.rdb$relation_name, relc1.rdb$schema_name, relc1.rdb$index_name, "
			"relc2.rdb$relation_name, relc2.rdb$schema_name, relc2.rdb$index_name, relc1.rdb$constraint_name, "
			"refc.rdb$update_rule, refc.rdb$delete_rule "
			"from system.rdb$relation_constraints relc1 join system.rdb$ref_constraints refc "
			"on refc.rdb$schema_name is not distinct from relc1.rdb$schema_name "
			"and refc.rdb$constraint_name = relc1.rdb$constraint_name "
			"join system.rdb$relation_constraints relc2 "
			"on refc.rdb$const_schema_name_uq is not distinct from relc2.rdb$schema_name "
			"and refc.rdb$const_name_uq = relc2.rdb$constraint_name "
			"where relc1.rdb$constraint_type = 'FOREIGN KEY' "
			"and (relc2.rdb$constraint_type = 'UNIQUE' or relc2.rdb$constraint_type = 'PRIMARY KEY') "
			"order by relc1.rdb$schema_name, relc1.rdb$relation_name, relc1.rdb$constraint_name"};

		while (q.fetch())
		{
			const QName relationName1{q.text(0), q.text(1)};
			const QName indexName1{q.text(2), q.text(1)};
			const QName relationName2{q.text(3), q.text(4)};
			const QName indexName2{q.text(5), q.text(4)};
			const auto constraintName = q.text(6);

			indexSegments(columns, indexName1, 1024);
			out("\n");
			outf("ALTER TABLE %s ADD ", nameToString(relationName1).c_str());

			if (!q.null(6) && !implicitName(constraintName, "INTEG_"))
				outf("CONSTRAINT %s ", nameToString(constraintName).c_str());

			outf("FOREIGN KEY (%s) REFERENCES %s ", columns.c_str(), nameToString(relationName2).c_str());
			indexSegments(columns, indexName2, 1024);
			outf("(%s)", columns.c_str());

			if (!q.null(7))
				riActionPrint(q.text(7), " ON UPDATE", true);

			if (!q.null(8))
				riActionPrint(q.text(8), " ON DELETE", true);

			outf("%s\n", s.term.c_str());
		}
	}

	// DECLARE EXTERNAL FUNCTION for the functions that live in a UDF module.
	void Extract::listFunctionsLegacy()
	{
		std::string typeBuffer, returnBuffer;
		bool first = true;

		MetaQuery fun{s, std::string{"select rdb$function_name, rdb$schema_name, rdb$module_name, rdb$entrypoint, "
									 "rdb$return_argument from system.rdb$functions where "} +
							 USER_FLAG + " and rdb$module_name is not null and rdb$package_name is null "
										 "order by rdb$schema_name, rdb$function_name"};

		while (fun.fetch())
		{
			if (first)
			{
				out("\n/*  External Function declarations */\n");
				first = false;
			}

			const QName name{fun.text(0), fun.text(1)};
			outf("DECLARE EXTERNAL FUNCTION %s\n", nameToString(name).c_str());

			bool firstArg = true;

			MetaQuery fna{s, "select rdb$field_type, rdb$character_set_id, rdb$field_length, rdb$field_precision, "
							 "rdb$field_sub_type, rdb$field_scale, rdb$mechanism, rdb$argument_position "
							 "from system.rdb$function_arguments where " +
								 eqv("rdb$schema_name", name.schema) + " and rdb$function_name = " + lit(name.object) +
								 " and rdb$package_name is null order by rdb$argument_position"};

			while (fna.fetch())
			{
				const int type = static_cast<int>(fna.num(0));
				const int subType = static_cast<int>(fna.num(4));
				const int scale = static_cast<int>(fna.num(5));
				const char* typeName = columnTypeName(type);
				char buffer[512];

				if (isText(type) || type == blr_cstring)
				{
					bool didCharset = false;

					MetaQuery cs{s, "select rdb$character_set_name, rdb$schema_name, rdb$bytes_per_character "
									"from system.rdb$character_sets where rdb$character_set_id = " +
										(fna.null(1) ? std::string{"null"} : std::to_string(fna.num(1)))};

					while (cs.fetch())
					{
						didCharset = true;
						std::snprintf(buffer, sizeof(buffer), "%s(%d) CHARACTER SET %s", typeName,
							static_cast<int>(fna.num(2) / std::max(1LL, cs.num(2))),
							nameToString(QName{cs.text(0), cs.text(1)}).c_str());
					}

					if (cs.failed())
						return;

					if (!didCharset)
						std::snprintf(buffer, sizeof(buffer), "%s(%d)", typeName, static_cast<int>(fna.num(2)));
				}
				else
				{
					bool precisionKnown = false;

					if ((type == blr_short || type == blr_long || type == blr_int64 || type == blr_int128) &&
						!fna.null(3) && subType > 0 && subType <= 2)
					{
						std::snprintf(buffer, sizeof(buffer), "%s(%d, %d)", INTEGRAL_SUB_TYPES[subType],
							static_cast<int>(fna.num(3)), -scale);
						precisionKnown = true;
					}

					if (!precisionKnown)
					{
						if (type == blr_short && scale < 0)
							std::snprintf(buffer, sizeof(buffer), "NUMERIC(4, %d)", -scale);
						else if (type == blr_long && scale < 0)
							std::snprintf(buffer, sizeof(buffer), "NUMERIC(9, %d)", -scale);
						else if (type == blr_double && scale < 0)
							std::snprintf(buffer, sizeof(buffer), "NUMERIC(15, %d)", -scale);
						else
							std::snprintf(buffer, sizeof(buffer), "%s", typeName);
					}
				}

				typeBuffer = buffer;

				const int mechanism = static_cast<int>(fna.num(6));
				const int ptype = std::min(std::abs(mechanism), MAX_UDFPARAM_TYPES);
				bool printArg = true;

				if (fun.num(4) == fna.num(7))
				{
					if (fun.num(4))
						returnBuffer = "RETURNS PARAMETER " + std::to_string(fun.num(4));
					else
					{
						returnBuffer = "RETURNS " + typeBuffer + UDF_PARAM_TYPES[ptype] + " " +
									   (mechanism < 0 ? "FREE_IT" : "");
						printArg = false;
					}
				}

				if (printArg)
				{
					outf("%s%s%s", firstArg ? "" : ", ", typeBuffer.c_str(), UDF_PARAM_TYPES[ptype]);
					firstArg = false;
				}
			}

			if (fna.failed())
				return;

			outf("\n%s\n", returnBuffer.c_str());
			outf("ENTRY_POINT %s MODULE_NAME %s%s\n\n", sqlQuoted(fun.text(3)).c_str(), sqlQuoted(fun.text(2)).c_str(),
				s.term.c_str());
		}
	}

	// The functions without their bodies, so that anything may refer to them.
	void Extract::listFunctionHeaders()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$function_name, rdb$schema_name, rdb$aggregate_flag, "
								   "rdb$return_argument, rdb$deterministic_flag from system.rdb$functions where "} +
						   USER_FLAG + " and rdb$package_name is null and rdb$module_name is null "
									   "order by rdb$schema_name, rdb$function_name"};

		while (q.fetch())
		{
			const QName name{q.text(0), q.text(1)};
			const bool aggregate = !q.null(2) && q.num(2) != 0;

			if (header)
			{
				procPrefix(obj_udf, true);
				header = false;
			}

			outf(aggregate ? "CREATE OR ALTER AGGREGATE FUNCTION %s " : "CREATE OR ALTER FUNCTION %s ",
				nameToString(name).c_str());
			routineArgs(name, true, static_cast<int>(q.num(3)));

			if (!aggregate && !q.null(4) && q.num(4))
				out("DETERMINISTIC \n");

			out("AS \n");

			if (aggregate)
			{
				outf("BEGIN\nON ACCUMULATE DO BEGIN END\nON GROUP DO BEGIN RETURN NULL; END\nEND %s\n",
					PROC_TERM);
			}
			else
				outf("BEGIN END %s\n", PROC_TERM);
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_udf);
	}

	void Extract::listFunctionBodies()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$function_name, rdb$schema_name, rdb$aggregate_flag, "
								   "rdb$return_argument, rdb$deterministic_flag, rdb$entrypoint, rdb$sql_security, "
								   "rdb$engine_name, rdb$function_source from system.rdb$functions where "} +
						   USER_FLAG + " and rdb$package_name is null and rdb$module_name is null "
									   "order by rdb$schema_name, rdb$function_name"};

		while (q.fetch())
		{
			const QName name{q.text(0), q.text(1)};
			const bool aggregate = !q.null(2) && q.num(2) != 0;

			if (header)
			{
				procPrefix(obj_udf, false);
				header = false;
			}

			outf("\nALTER %sFUNCTION %s ", aggregate ? "AGGREGATE " : "", nameToString(name).c_str());
			routineArgs(name, true, static_cast<int>(q.num(3)));

			if (!q.null(4) && q.num(4))
				out("DETERMINISTIC \n");

			if (!q.null(5))
				outf("EXTERNAL NAME %s\n", sqlQuoted(q.text(5)).c_str());

			if (!q.null(6))
				outf("%s\n", q.num(6) ? "SQL SECURITY DEFINER" : "SQL SECURITY INVOKER");

			if (!q.null(7))
			{
				outf("ENGINE %s", q.text(7).c_str());

				if (!q.null(8))
				{
					out("\nAS '");
					printBlob(q.blob(8), true);
					out("'\n");
				}
			}
			else if (!q.null(8))
			{
				out("AS \n");
				printBlob(q.blob(8));
			}

			outf(" %s\n", PROC_TERM);
		}

		if (q.failed())
		{
			return;
		}

		if (!header)
			procSuffix(obj_udf);
	}

	void Extract::listGenerators()
	{
		bool first = true;

		MetaQuery q{s, "select rdb$generator_name, rdb$schema_name, rdb$initial_value, rdb$generator_increment "
					   "from system.rdb$generators where " +
						   notImplicitDomain("rdb$generator_name") +
						   " and rdb$generator_name not similar to 'SQL$[0-9]+ *' "
						   "and (rdb$system_flag is null or rdb$system_flag <> 1) "
						   "order by rdb$schema_name, rdb$generator_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/*  Generators or sequences */\n");
				first = false;
			}

			outf("CREATE GENERATOR %s", nameToString(QName{q.text(0), q.text(1)}).c_str());

			if (!q.null(2) && q.num(2) != 0)
				outf(" START WITH %lld", q.num(2));

			if (q.num(3) != 1)
				outf(" INCREMENT %d", static_cast<int>(q.num(3)));

			outf("%s\n", s.term.c_str());
		}

		if (q.failed())
			return;

		out("\n");
	}

	// The indexes that do not belong to a constraint.
	void Extract::listIndexes()
	{
		std::string columns;
		bool first = true;

		MetaQuery q{s,
			"select idx.rdb$index_name, idx.rdb$schema_name, idx.rdb$relation_name, idx.rdb$unique_flag, "
			"idx.rdb$index_type, idx.rdb$index_inactive, iif(idx.rdb$expression_blr is null, 0, 1), "
			"idx.rdb$expression_source, idx.rdb$condition_source "
			"from system.rdb$indices idx join system.rdb$relations relc "
			"on relc.rdb$schema_name is not distinct from idx.rdb$schema_name and relc.rdb$package_name is null "
			"and relc.rdb$relation_name = idx.rdb$relation_name "
			"where (relc.rdb$system_flag <> 1 or relc.rdb$system_flag is null) and idx.rdb$package_name is null "
			"and not exists (select 1 from system.rdb$relation_constraints rc "
			"where rc.rdb$schema_name is not distinct from idx.rdb$schema_name "
			"and rc.rdb$index_name = idx.rdb$index_name) "
			"order by idx.rdb$schema_name, idx.rdb$relation_name, idx.rdb$index_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/*  Index definitions for all user tables */\n");
				first = false;
			}

			const QName name{q.text(0), q.text(1)};

			outf("CREATE%s%s INDEX %s%s ON %s", q.num(3) ? " UNIQUE" : "", q.num(4) ? " DESCENDING" : "",
				nameToString(name).c_str(), q.num(5) ? " INACTIVE" : "", nameToString(q.text(2)).c_str());

			if (q.num(6))
			{
				out(" COMPUTED BY ");

				if (!q.null(7))
					printBlob(q.blob(7), false, true);
			}
			else if (indexSegments(columns, name, 1024))
				outf(" (%s)", columns.c_str());

			if (!q.null(8))
			{
				out("\n ");
				printBlob(q.blob(8), false, true);
			}

			outf("%s\n", s.term.c_str());
		}
	}

	void Extract::listPackageBodies()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$package_name, rdb$schema_name, rdb$owner_name, rdb$valid_body_flag, "
								   "rdb$package_body_source from system.rdb$packages where "} +
						   USER_FLAG + " and rdb$package_body_source is not null "
									   "order by rdb$schema_name, rdb$package_name"};

		while (q.fetch())
		{
			if (header)
			{
				procPrefix(obj_package_body, false);
				header = false;
			}

			const auto name = nameToString(QName{q.text(0), q.text(1)});
			const bool valid = !q.null(3) && q.num(3) != 0;

			outf("\n/* Package body: %s, Owner: %s%s */\n", name.c_str(), nameToString(q.text(2)).c_str(),
				valid ? "" : ", Invalid");

			if (valid)
			{
				outf("CREATE PACKAGE BODY %s AS\n", name.c_str());
				printBlob(q.blob(4));
				outf("%s\n", PROC_TERM);
			}
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_package_body);
	}

	void Extract::listPackageHeaders()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$package_name, rdb$schema_name, rdb$owner_name, rdb$sql_security, "
								   "rdb$package_header_source from system.rdb$packages where "} +
						   USER_FLAG + " order by rdb$schema_name, rdb$package_name"};

		while (q.fetch())
		{
			if (header)
			{
				procPrefix(obj_package_header, false);
				header = false;
			}

			const auto name = nameToString(QName{q.text(0), q.text(1)});

			outf("\n/* Package header: %s, Owner: %s */\n", name.c_str(), nameToString(q.text(2)).c_str());
			outf("CREATE PACKAGE %s%s AS\n", name.c_str(),
				q.null(3) ? "" : q.num(3) ? " SQL SECURITY DEFINER" : " SQL SECURITY INVOKER");

			if (!q.null(4))
				printBlob(q.blob(4));
			else
				out("BEGIN END /* Missing package header info. */");

			outf("%s\n", PROC_TERM);
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_package_header);
	}

	void Extract::listSchemas()
	{
		bool first = true;

		MetaQuery q{s, std::string{"select rdb$schema_name, rdb$owner_name, rdb$character_set_name, "
								   "rdb$character_set_schema_name, rdb$sql_security from system.rdb$schemas where "} +
						   USER_FLAG + " order by rdb$schema_name"};

		while (q.fetch())
		{
			const auto name = q.text(0);

			if (first)
			{
				out("\n/* Schema definitions */\n");
				first = false;
			}

			outf("\n/* Schema: %s, Owner: %s */\n", nameToString(name).c_str(), nameToString(q.text(1)).c_str());
			outf("CREATE%s SCHEMA %s", name == "PUBLIC" ? " OR ALTER" : "", nameToString(name).c_str());

			if (!q.null(2))
				outf(" DEFAULT CHARACTER SET %s", nameToString(QName{q.text(2), q.text(3)}).c_str());

			if (!q.null(4))
				outf(" DEFAULT SQL SECURITY %s", q.num(4) ? "DEFINER" : "INVOKER");

			outf("%s\n", s.term.c_str());
		}

		if (q.failed())
			return;

		if (!first)
			outf("\nCOMMIT WORK%s\n", s.term.c_str());
	}

	void Extract::listViews()
	{
		MetaQuery q{s, "select rdb$relation_name, rdb$schema_name, rdb$owner_name, rdb$view_source "
					   "from system.rdb$relations where (rdb$system_flag <> 1 or rdb$system_flag is null) "
					   "and rdb$view_blr is not null and rdb$package_name is null and rdb$flags = 1 "
					   "order by rdb$schema_name, rdb$relation_id"};

		while (q.fetch())
		{
			const QName name{q.text(0), q.text(1)};

			outf("\n/* View: %s, Owner: %s */\n", nameToString(name).c_str(), nameToString(q.text(2)).c_str());
			outf("CREATE VIEW %s (", nameToString(name).c_str());

			bool first = true;

			MetaQuery rfr{s, "select rdb$field_name from system.rdb$relation_fields where " +
								 eqv("rdb$schema_name", name.schema) +
								 " and rdb$package_name is null and rdb$relation_name = " + lit(name.object) +
								 " order by rdb$field_position"};

			while (rfr.fetch())
			{
				outf("%s%s", first ? "" : ", ", nameToString(rfr.text(0)).c_str());
				first = false;
			}

			if (rfr.failed())
				return;

			out(") AS\n");

			if (!q.null(3))
				printBlob(q.blob(3));

			outf("%s\n", s.term.c_str());
		}
	}

	void Extract::procPrefix(int objType, bool headerOnly)
	{
		const char* const term = s.term.c_str();

		if (objType == obj_procedure || objType == obj_udf || objType == obj_package_header ||
			objType == obj_package_body)
		{
			outf("\nCOMMIT WORK%s\n", term);
		}

		if (objType != obj_trigger)
			outf("SET AUTODDL OFF%s\n", term);

		outf("SET TERM %s %s\n", PROC_TERM, term);

		const char* legend = nullptr;

		switch (objType)
		{
			case obj_procedure:
				legend = headerOnly ? "Stored procedures headers" : "Stored procedures bodies";
				break;
			case obj_udf:
				legend = headerOnly ? "Stored functions headers" : "Stored functions bodies";
				break;
			case obj_trigger:
				legend = "Triggers only will work for SQL triggers";
				break;
			case obj_package_header:
				legend = "Package headers";
				break;
			case obj_package_body:
				legend = "Package bodies";
				break;
		}

		if (legend)
			outf("\n/* %s */\n", legend);
	}

	void Extract::procSuffix(int objType)
	{
		const char* const term = s.term.c_str();

		outf("\nSET TERM %s %s\n", term, PROC_TERM);
		outf("COMMIT WORK%s\n", term);

		if (objType != obj_trigger)
			outf("SET AUTODDL ON%s\n", term);
	}

	// The procedures with empty bodies, so that anything may refer to them.
	void Extract::listProcedureHeaders()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$procedure_name, rdb$schema_name, rdb$procedure_type "
								   "from system.rdb$procedures where "} +
						   USER_FLAG + " and rdb$package_name is null order by rdb$schema_name, rdb$procedure_name"};

		while (q.fetch())
		{
			const QName name{q.text(0), q.text(1)};

			if (header)
			{
				procPrefix(obj_procedure, true);
				header = false;
			}

			outf("CREATE OR ALTER PROCEDURE %s ", nameToString(name).c_str());
			routineArgs(name, false, -1);
			out("AS \n");

			// 2: executable; legacy procedures are taken as selectable
			if (!q.null(2) && q.num(2) == 2)
				outf("BEGIN EXIT; END %s\n", PROC_TERM);
			else
				outf("BEGIN SUSPEND; END %s\n", PROC_TERM);
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_procedure);
	}

	void Extract::listProcedureBodies()
	{
		bool header = true;

		MetaQuery q{s, std::string{"select rdb$procedure_name, rdb$schema_name, rdb$entrypoint, rdb$sql_security, "
								   "rdb$engine_name, rdb$procedure_source from system.rdb$procedures where "} +
						   USER_FLAG + " and rdb$package_name is null order by rdb$schema_name, rdb$procedure_name"};

		while (q.fetch())
		{
			const QName name{q.text(0), q.text(1)};

			if (header)
			{
				procPrefix(obj_procedure, false);
				header = false;
			}

			outf("\nALTER PROCEDURE %s ", nameToString(name).c_str());
			routineArgs(name, false, -1);
			routineBody(q, 2, 3, 4, 5, true);
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_procedure);
	}

	// EXTERNAL NAME, SQL SECURITY, ENGINE and the source of a procedure or a
	// trigger, up to its terminator.
	void Extract::routineBody(MetaQuery& q, unsigned entryPoint, unsigned sqlSecurity, unsigned engine,
		unsigned source, bool procedure)
	{
		if (procedure)
		{
			if (!q.null(entryPoint))
				outf("EXTERNAL NAME %s\n", sqlQuoted(q.text(entryPoint)).c_str());

			if (!q.null(sqlSecurity))
				outf("%s\n", q.num(sqlSecurity) ? "SQL SECURITY DEFINER" : "SQL SECURITY INVOKER");
		}
		else
		{
			if (!q.null(sqlSecurity))
				outf("%s\n", q.num(sqlSecurity) ? "SQL SECURITY DEFINER" : "SQL SECURITY INVOKER");

			if (!q.null(entryPoint))
				outf("EXTERNAL NAME %s\n", sqlQuoted(q.text(entryPoint)).c_str());
		}

		if (!q.null(engine))
		{
			outf("ENGINE %s", q.text(engine).c_str());

			if (!q.null(source))
			{
				out("\nAS '");
				printBlob(q.blob(source), true);
				out("'\n");
			}
		}
		else if (!q.null(source))
		{
			if (procedure)
				out("AS \n");

			printBlob(q.blob(source));
		}

		outf(" %s\n", PROC_TERM);
	}

	void Extract::listAllTables(bool all)
	{
		MetaQuery q{s, "select rdb$relation_name, rdb$schema_name, rdb$flags, rdb$security_class "
					   "from system.rdb$relations where (rdb$system_flag <> 1 or rdb$system_flag is null) "
					   "and rdb$view_blr is null and rdb$package_name is null "
					   "order by rdb$schema_name, rdb$relation_name"};

		while (q.fetch())
		{
			// not an SQL table, and not everything was asked for
			if ((q.null(2) || !(q.num(2) & 1)) && !all)
				continue;

			if (all || q.text(3).starts_with("SQL$"))
				listTable(QName{q.text(0), q.text(1)});
		}
	}

	void Extract::listAllTriggers()
	{
		bool header = true;

		// database and DDL triggers first
		{
			MetaQuery q{s, "select rdb$trigger_name, rdb$schema_name, rdb$trigger_inactive, rdb$flags, "
						   "rdb$trigger_type, rdb$trigger_sequence, rdb$sql_security, rdb$entrypoint, "
						   "rdb$engine_name, rdb$trigger_source from system.rdb$triggers "
						   "where (rdb$system_flag = 0 or rdb$system_flag is null) and rdb$relation_name is null "
						   "order by rdb$trigger_type, rdb$trigger_sequence, rdb$schema_name, rdb$trigger_name"};

			while (q.fetch())
			{
				if (header)
				{
					procPrefix(obj_trigger, false);
					header = false;
				}

				const bool sql = (q.num(3) & 1) != 0;

				// not an SQL trigger: in a comment
				if (!sql)
					out("/* ");

				outf("CREATE TRIGGER %s \n%s %s POSITION %d \n", nameToString(QName{q.text(0), q.text(1)}).c_str(),
					q.num(2) ? "INACTIVE" : "ACTIVE", triggerAction(q.num(4)).c_str(), static_cast<int>(q.num(5)));
				routineBody(q, 7, 6, 8, 9, false);
				out("\n");

				if (!sql)
					out("*/\n");
			}

			if (q.failed())
				return;
		}

		MetaQuery q{s, "select trg.rdb$trigger_name, trg.rdb$schema_name, trg.rdb$trigger_inactive, trg.rdb$flags, "
					   "trg.rdb$trigger_type, trg.rdb$trigger_sequence, trg.rdb$sql_security, trg.rdb$entrypoint, "
					   "trg.rdb$engine_name, trg.rdb$trigger_source, trg.rdb$relation_name "
					   "from system.rdb$triggers trg join system.rdb$relations rel "
					   "on rel.rdb$schema_name is not distinct from trg.rdb$schema_name "
					   "and rel.rdb$relation_name = trg.rdb$relation_name "
					   "where (trg.rdb$system_flag = 0 or trg.rdb$system_flag is null) "
					   "order by trg.rdb$schema_name, trg.rdb$relation_name, trg.rdb$trigger_type, "
					   "trg.rdb$trigger_sequence, trg.rdb$trigger_name"};

		while (q.fetch())
		{
			if (header)
			{
				outf("SET TERM %s %s\n", PROC_TERM, s.term.c_str());
				out("\n/* Triggers only will work for SQL triggers */\n");
				header = false;
			}

			const bool sql = (q.num(3) & 1) != 0;

			if (!sql)
				out("/* ");

			outf("CREATE TRIGGER %s FOR %s \n%s %s POSITION %d \n", nameToString(QName{q.text(0), q.text(1)}).c_str(),
				nameToString(q.text(10)).c_str(), q.num(2) ? "INACTIVE" : "ACTIVE", triggerAction(q.num(4)).c_str(),
				static_cast<int>(q.num(5)));
			routineBody(q, 7, 6, 8, 9, false);
			out("\n");

			if (!sql)
				out("*/\n");
		}

		if (q.failed())
			return;

		if (!header)
			procSuffix(obj_trigger);
	}

	// The CHECK constraints of the tables, after everything they may refer to.
	void Extract::listCheck()
	{
		bool first = true;

		MetaQuery q{s, "select trg.rdb$relation_name, trg.rdb$schema_name, chk.rdb$constraint_name, "
					   "trg.rdb$trigger_source from system.rdb$triggers trg join system.rdb$check_constraints chk "
					   "on trg.rdb$schema_name is not distinct from chk.rdb$schema_name "
					   "and trg.rdb$trigger_name = chk.rdb$trigger_name "
					   "where trg.rdb$trigger_type = 1 and trg.rdb$system_flag = 3 "
					   "and exists (select 1 from system.rdb$relation_constraints relc "
					   "where chk.rdb$schema_name is not distinct from relc.rdb$schema_name "
					   "and chk.rdb$constraint_name = relc.rdb$constraint_name and relc.rdb$constraint_type = 'CHECK') "
					   "order by chk.rdb$schema_name, chk.rdb$constraint_name"};

		std::string last;

		while (q.fetch())
		{
			// one row for each constraint
			const auto key = q.text(1) + '\n' + q.text(2);

			if (!first && key == last)
				continue;

			last = key;

			if (first)
			{
				out("\n/* Table constraints */\n");
				first = false;
			}

			out("\n");
			outf("ALTER TABLE %s ADD \n%s", nameToString(QName{q.text(0), q.text(1)}).c_str(), TAB_AS_SPACES);

			if (!implicitName(q.text(2), "INTEG_"))
				outf("CONSTRAINT %s ", nameToString(q.text(2)).c_str());

			if (!q.null(3))
				printBlob(q.blob(3));

			outf("%s\n", s.term.c_str());
		}
	}

	void Extract::listCharsets()
	{
		bool first = true;

		MetaQuery q{s, "select rdb$character_set_name, rdb$schema_name, rdb$default_collate_name, "
					   "rdb$default_collate_schema_name from system.rdb$character_sets "
					   "where not (rdb$schema_name is not distinct from rdb$default_collate_schema_name "
					   "and rdb$character_set_name = rdb$default_collate_name) "
					   "order by rdb$schema_name, rdb$character_set_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/*  Character sets */\n");
				first = false;
			}

			outf("ALTER CHARACTER SET %s SET DEFAULT COLLATION %s", nameToString(QName{q.text(0), q.text(1)}).c_str(),
				nameToString(QName{q.text(2), q.text(3)}).c_str());
			outf("%s\n", s.term.c_str());
		}

		if (q.failed())
			return;

		if (!first)
			out("\n");
	}

	void Extract::listCollations()
	{
		bool first = true;

		MetaQuery q{s, "select cl.rdb$collation_name, cl.rdb$schema_name, cs.rdb$character_set_name, "
					   "cs.rdb$schema_name, cl.rdb$base_collation_name, cl.rdb$collation_attributes, "
					   "cl.rdb$specific_attributes from system.rdb$collations cl join system.rdb$character_sets cs "
					   "on cs.rdb$character_set_id = cl.rdb$character_set_id "
					   "where (cl.rdb$system_flag is null or cl.rdb$system_flag <> 1) "
					   "order by cs.rdb$schema_name, cs.rdb$character_set_name, cl.rdb$schema_name, "
					   "cl.rdb$collation_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("\n/*  Collations */\n");
				first = false;
			}

			outf("CREATE COLLATION %s FOR %s", nameToString(QName{q.text(0), q.text(1)}).c_str(),
				nameToString(QName{q.text(2), q.text(3)}).c_str());

			if (!q.null(4))
				outf(" FROM EXTERNAL (%s)", sqlQuoted(q.text(4)).c_str());

			if (!q.null(5))
			{
				if (q.num(5) & 1)
					out(" PAD SPACE");

				if (q.num(5) & 2)
					out(" CASE INSENSITIVE");

				if (q.num(5) & 4)
					out(" ACCENT INSENSITIVE");
			}

			if (!q.null(6))
			{
				out(" '");
				printBlob(q.blob(6));
				out("'");
			}

			outf("%s\n", s.term.c_str());
		}

		if (q.failed())
			return;

		out("\n");
	}

	// CREATE DATABASE, in a comment unless -d named the database to create.
	void Extract::listCreateDb(const std::string& targetDb)
	{
		static const unsigned char pageItems[] = {isc_info_page_size, isc_info_end};
		const char* const term = s.term.c_str();
		const bool noDb = targetDb.empty();

		if (noDb)
			out("/* ");

		outf("CREATE DATABASE '%s' ", (noDb ? s.dbName : targetDb).c_str());
		showDbParameters(pageItems, sizeof(pageItems), true, " ");

		{
			MetaQuery q{s, "select rdb$character_set_name, rdb$character_set_schema_name from system.rdb$database "
						   "where rdb$character_set_name is not null and rdb$character_set_name <> ' '"};

			while (q.fetch())
				outf("DEFAULT CHARACTER SET %s%s", nameToString(QName{q.text(0), q.text(1)}).c_str(), term);

			if (q.failed())
				return;
		}

		{
			MetaQuery q{s, "select rdb$linger from system.rdb$database where rdb$linger is not null and rdb$linger > 0"};

			while (q.fetch())
				outf("\nALTER DATABASE SET LINGER TO %d%s", static_cast<int>(q.num(0)), term);

			if (q.failed())
				return;
		}

		{
			MetaQuery q{s, "select 1 from system.rdb$database where rdb$sql_security is not null "
						   "and rdb$sql_security = true"};

			while (q.fetch())
				outf("\nALTER DATABASE SET DEFAULT SQL SECURITY DEFINER%s", term);

			if (q.failed())
				return;
		}

		out(noDb ? " */\n" : "\n");

		// secondary files and shadows, in a comment
		bool first = true;

		MetaQuery q{s, "select coalesce(rdb$file_flags, 0), coalesce(rdb$file_length, 0), "
					   "coalesce(rdb$file_sequence, 0), coalesce(rdb$file_start, 0), rdb$file_name, "
					   "rdb$shadow_number from system.rdb$files order by rdb$shadow_number, rdb$file_sequence"};

		const auto banner = [&] {
			if (first)
			{
				out("\n/* Add secondary files in comments \n");
				first = false;
			}
		};

		while (q.fetch())
		{
			const long long flags = q.num(0);
			const long length = static_cast<long>(q.num(1));
			const long start = static_cast<long>(q.num(3));
			const auto fileName = q.text(4);

			if (flags == 0)
			{
				banner();
				outf("\nALTER DATABASE ADD FILE '%s'", fileName.c_str());

				if (start)
					outf(" STARTING %ld", start);

				if (length)
					outf(" LENGTH %ld", length);

				outf("%s\n", term);
			}
			else if (flags & 1)
			{
				banner();

				if (q.num(2))
					outf("%sFILE '%s' ", TAB_AS_SPACES, fileName.c_str());
				else
				{
					outf("\nCREATE SHADOW %d '%s' ", static_cast<int>(q.num(5)), fileName.c_str());

					if (flags & 2)
						out("INACTIVE ");

					out(flags & 4 ? "MANUAL " : "AUTO ");

					if (flags & 16)
						out("CONDITIONAL ");
				}

				if (length)
					outf("LENGTH %ld ", length);

				if (start)
					outf("STARTING %ld ", start);

				outf("%s\n", term);
			}
			else if ((flags & 32) && !q.null(4))
			{
				banner();
				outf("\nALTER DATABASE ADD DIFFERENCE FILE '%s'", fileName.c_str());
				outf("%s\n", term);
			}
		}

		if (q.failed())
			return;

		if (!first)
			out("\n */\n");
	}

	// The domains, without their CHECK constraints: those come later.
	void Extract::listDomains()
	{
		bool first = true;
		std::string charSets;

		MetaQuery q{s, "select rdb$field_name, rdb$schema_name, rdb$field_type, rdb$field_sub_type, "
					   "rdb$field_precision, rdb$field_scale, rdb$segment_length, rdb$dimensions, "
					   "rdb$character_set_id, rdb$collation_id, rdb$default_source, rdb$null_flag "
					   "from system.rdb$fields where " +
						   notImplicitDomain("rdb$field_name") +
						   " and rdb$system_flag <> 1 order by rdb$schema_name, rdb$field_name"};

		while (q.fetch())
		{
			if (first)
			{
				out("/* Domain definitions */\n");
				first = false;
			}

			const QName name{q.text(0), q.text(1)};
			const int type = static_cast<int>(q.num(2));
			const int subType = static_cast<int>(q.num(3));

			outf("CREATE DOMAIN %s AS ", nameToString(name).c_str());

			if (!printNumericType(name, type, subType, static_cast<int>(q.num(4)), static_cast<int>(q.num(5))))
				return;

			if (type == blr_blob)
			{
				out(" SUB_TYPE ");

				if (subType > 0 && subType <= MAX_BLOBSUBTYPES)
					out(BLOB_SUB_TYPES[subType]);
				else
					outf("%d", subType);

				outf(" SEGMENT SIZE %u", static_cast<unsigned>(q.num(6)) & 0xffff);
			}
			else if (isText(type))
				outf("(%d)", static_cast<int>(fieldLength(name)));

			if (!q.null(7))
				arrayDimensions(name);

			// the character set is part of the type; the collation comes last
			if (!q.null(8) && !(isText(type) && subType != 0))
			{
				if (characterSets(static_cast<int>(q.num(8)), static_cast<int>(q.num(9)),
						defaultCharSetForSchema(name.schema), Get::CHARSET_ONLY, false, charSets))
				{
					out(charSets);
				}
			}

			if (!q.null(10))
			{
				outf("\n%s ", TAB_AS_SPACES);
				printBlob(q.blob(10), false, true);
			}

			if (q.num(11) == 1)
				out(" NOT NULL");

			if (!q.null(9))
			{
				if (characterSets(static_cast<int>(q.num(8)), static_cast<int>(q.num(9)),
						defaultCharSetForSchema(name.schema), Get::COLLATE_ONLY, false, charSets))
				{
					out(charSets);
				}
			}

			outf("%s\n", s.term.c_str());
		}

		if (q.failed())
			return;

		outf("COMMIT WORK%s\n", s.term.c_str());
	}
}  // namespace fbq
