// SHOW <what> [<name>]
#ifndef FBQ_SHOW_H
#define FBQ_SHOW_H

#include "meta.h"

namespace fbq
{
	class Show : public Meta
	{
	public:
		using Meta::Meta;

		State run(const Command& command);

	private:
		void showOptions();
		State showAllTables(int sysFlag);
		void showCharsets(int charSetId, int collation);
		State showCheck(const QName* name);
		State showCollations(const QName* name, int sysFlag, const char* msg, bool compact);
		State showConstants(const QName* name, const char* msg);
		void printConstantType(const std::string& field, const std::string& schema);
		void showDb();
		State showDependencies(const QName* name);
		State showDependencies(const QName& name, int objType);
		State showDialect();
		State showDomains(const QName* name);
		State showExceptions(const QName* name);
		State showFilters(const QName* name);
		State showFunctions(const QName* name, bool system, const char* msg);
		State showFunc(const QName& name);
		State showFuncLegacy(const QName& name);
		State showGenerators(const QName* name);
		void showIndex(const QName& relationName, const QName& indexName, int uniqueFlag, int indexType,
			bool inactive);
		State showIndices(const QName* name);
		State showPackages(const QName* name, bool system, const char* msg);
		State showProc(const QName* name, bool system, const char* msg);
		State showPublications(const QName* name, bool system, const char* msg);
		void showPubTable(const QName& name);
		State showRole(const QName* name, bool system, const char* msg);
		State showSchemas(const QName* name, bool system, const char* msg);
		State showSecClass(const QName* name, bool detail);
		State showTable(const QName& name, bool isView);
		State showTrigger(const QName* name, bool showSource, bool isTriggerName);
		State showUsers();
		State showWireStats();
	};
}  // namespace fbq

#endif
