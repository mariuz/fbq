// Reading the system tables for SHOW and the metadata extract.
//
// isql reads them with precompiled GDML requests; fbq sends the same
// queries as SQL.  What both print depends only on the rows and their
// order, so each query here says in a comment which request it stands for
// only where the translation is not obvious.
#ifndef FBQ_META_H
#define FBQ_META_H

#include "session.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fbq
{
	// [schema.][package.]object
	struct QName
	{
		QName() = default;

		explicit QName(std::string object, std::string schema = {}, std::string package = {})
			: schema{std::move(schema)},
			  package{std::move(package)},
			  object{std::move(object)}
		{
		}

		bool operator==(const QName&) const = default;

		std::string schema, package, object;
	};

	// How isql writes it: each part quoted when it has to be.
	std::string nameToString(const QName& name);

	// 'text' as an SQL string literal.
	std::string lit(std::string_view text);

	// column = 'value', or column IS NULL for an empty value (GDML's
	// EQUIV NULLIF(value, '')).
	std::string eqv(std::string_view column, std::string_view value);

	// RDB$<digits>: a domain or an index the engine named.
	bool implicitName(std::string_view name, std::string_view prefix);

	inline bool implicitDomain(std::string_view name)
	{
		return implicitName(name, "RDB$");
	}

	// The same test in SQL (GDML: NOT MATCHING "RDB$+" USING "+=[0-9][0-9]* *").
	std::string notImplicitDomain(std::string_view column);

	// A cursor over system tables, in the session's frontend transaction.
	// An error is reported the way isql reports it, and ends the rows.
	class MetaQuery
	{
	public:
		// `quiet`: an error ends the rows without a message.
		MetaQuery(Session& session, const std::string& sql, bool quiet = false);
		~MetaQuery();

		MetaQuery(const MetaQuery&) = delete;
		MetaQuery& operator=(const MetaQuery&) = delete;

		bool fetch();

		bool failed() const
		{
			return error;
		}

		bool null(unsigned index) const;
		// Text without the padding of a CHAR column; empty when NULL.
		std::string text(unsigned index) const;
		// Text as isql holds it in a C buffer of the column's size: a CHAR
		// column keeps its padding.
		std::string padded(unsigned index) const;
		long long num(unsigned index) const;
		ISC_QUAD blob(unsigned index) const;

	private:
		struct Field
		{
			unsigned type, length, offset, nullOffset;
		};

		Session& session;
		fb::IResultSet* cursor = nullptr;
		std::vector<Field> fields;
		std::vector<unsigned char> row;
		bool error = false;
		bool quiet;

		bool check();
	};

	// What SHOW and the extract share.
	class Meta
	{
	public:
		explicit Meta(Session& session)
			: s{session}
		{
		}

	protected:
		using State = Session::State;

		void out(std::string_view text)
		{
			s.out(text);
		}

		void outf(const char* format, ...) __attribute__((format(printf, 2, 3)));

		// isql's SHOW_print_metadata_text_blob
		void printBlob(const ISC_QUAD& id, bool escapeQuotes = false, bool avoidEndInComment = false);
		// isql's ISQL_print_validation
		void printValidation(const ISC_QUAD& id, bool isComputedField);

		void arrayDimensions(const QName& field);
		bool printNumericType(const QName& field, int type, int subType, int precision, int scale);
		long fieldLength(const QName& field);
		// The columns of an index, "A, B"; the number of them.
		long indexSegments(std::string& list, const QName& index);
		long indexSegments(std::string& list, const QName& index, std::size_t bufferSize);
		// isql's ISQL_get_character_sets: " CHARACTER SET x COLLATE y", the
		// parts that are not the default
		enum class Get
		{
			CHARSET_ONLY,
			COLLATE_ONLY,
			BOTH
		};
		bool characterSets(int charSetId, int collation, int defaultCharSetId, Get what, bool notNull,
			std::string& text);
		ISC_QUAD domainDefaultSource(const QName& field);
		int defaultCharSetForSchema(const std::string& schema);
		int defaultCharSetId();
		bool nullFlag(const QName& relation, const std::string& field);
		void riActionPrint(const std::string& action, const char* prefix, bool allCaps);

		// " GRANTED BY x", unless the owner of the database granted it
		std::string grantedBy(const std::string& grantor, bool nullGrantor);
		std::string grantee(int userType, const QName& name);

		State showGrants(const QName* name, const char* terminator, int objType, const char* message);
		State showDdlGrants(const QName* name, const char* terminator, int objType, const char* message);
		void showGrantRoles(const char* terminator, bool* first, const char* message);
		State listGrants(bool extract, const char* terminator);
		State showMaps(bool extract, const std::string* name);
		bool showSystemPrivileges(const std::string& role, const char* prefix, bool lineFeed);
		State showComments(bool extract, const char* banner);
		void showDbParameters(const unsigned char* items, unsigned length, bool translate, const char* separator);

		static std::string triggerAction(long long type);

		Session& s;

	private:
		std::vector<std::pair<std::string, int>> schemaCharSets;
		int defaultCharSet = 0;
		bool defaultCharSetKnown = false;

		void showComment(const char* type, const QName& name, const std::string& name2, const ISC_QUAD& blob,
			bool extract, const char* banner);
		bool baseColumnNullFlag(const QName& view, int context, const std::string& baseField);
	};

	// Object types, as RDB$DEPENDENCIES and RDB$USER_PRIVILEGES store them.
	enum ObjectType
	{
		obj_relation = 0,
		obj_view = 1,
		obj_trigger = 2,
		obj_computed = 3,
		obj_validation = 4,
		obj_procedure = 5,
		obj_index_expression = 6,
		obj_exception = 7,
		obj_user = 8,
		obj_field = 9,
		obj_index = 10,
		obj_charset = 11,
		obj_user_group = 12,
		obj_sql_role = 13,
		obj_generator = 14,
		obj_udf = 15,
		obj_blob_filter = 16,
		obj_collation = 17,
		obj_package_header = 18,
		obj_package_body = 19,
		obj_privilege = 20,
		obj_database = 21,
		obj_relations = 22,
		obj_views = 23,
		obj_procedures = 24,
		obj_functions = 25,
		obj_packages = 26,
		obj_generators = 27,
		obj_domains = 28,
		obj_exceptions = 29,
		obj_roles = 30,
		obj_charsets = 31,
		obj_collations = 32,
		obj_filters = 33,
		obj_jobs = 34,
		obj_tablespace = 35,
		obj_tablespaces = 36,
		obj_index_condition = 37,
		obj_schema = 38,
		obj_schemas = 39,
		obj_package_constant = 40,
		obj_publication = 103,
		obj_any = 255
	};

	extern const char* const OBJECT_TYPES[20];
	extern const char* const BLOB_SUB_TYPES[9];
	constexpr int MAX_BLOBSUBTYPES = 8;
	constexpr const char* TAB_AS_SPACES = "        ";

	// isql's type names; nullptr for a type it does not know.
	const char* columnTypeName(int blrType);
}  // namespace fbq

#endif
