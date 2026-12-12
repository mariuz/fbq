// -x / -a: the metadata of the database as a script
#ifndef FBQ_EXTRACT_H
#define FBQ_EXTRACT_H

#include "meta.h"

namespace fbq
{
	class Extract : public Meta
	{
	public:
		using Meta::Meta;

		// `all`: -a, also the tables that were not created with SQL.
		// `targetDb`: the name for CREATE DATABASE, from -d.  The exit code.
		int run(bool all, const std::string& targetDb);

	private:
		struct FieldType
		{
			QName name;
			int type = 0, subType = 0, precision = 0, scale = 0, length = 0;
			bool charLengthNull = true;
			int charLength = 0;
			bool charSetNull = true;
			int charSetId = 0;
			bool hasDimensions = false;
			int segmentLength = 0;
		};

		int charLength(int fieldLength, bool characterLengthNull, int characterLength, bool charSetNull,
			int charSetId);
		bool printFieldType(const FieldType& field);
		bool listTable(const QName& relationName);
		bool relConstraints(const QName& relationName);
		void routineArgs(const QName& name, bool function, int returnArgument);
		void routineBody(MetaQuery& q, unsigned entryPoint, unsigned sqlSecurity, unsigned engine, unsigned source,
			bool procedure);
		void procPrefix(int objType, bool headerOnly);
		void procSuffix(int objType);

		void listCreateDb(const std::string& targetDb);
		void listFilters();
		void listSchemas();
		void listCharsets();
		void listCollations();
		void listGenerators();
		void listDomains();
		void listAllTables(bool all);
		void listFunctionsLegacy();
		void listFunctionHeaders();
		void listProcedureHeaders();
		void listPackageHeaders();
		void listIndexes();
		void listForeign();
		void listViews();
		void listExceptions();
		void listFunctionBodies();
		void listProcedureBodies();
		void listPackageBodies();
		void listDomainConstraints();
		void listCheck();
		void listRelationComputed(bool all);
		void listAllTriggers();
	};
}  // namespace fbq

#endif
