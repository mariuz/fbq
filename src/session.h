// An isql-compatible session: one script, one attachment.
//
// The session reproduces what isql prints, byte for byte.  The logic follows
// isql.epp closely on purpose - the order in which isql starts transactions,
// prints blank lines and reports errors IS the output format.
#ifndef FBQ_SESSION_H
#define FBQ_SESSION_H

#include "fb-cpp/fb-cpp.h"

#include "lexer.h"
#include "output.h"

#include <ibase.h>

#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fbq
{
	namespace fb = Firebird;

	// The client library: fb-cpp loads it and owns the master interface; the
	// status-vector helpers isql prints with are plain C entry points.
	struct ClientLibrary
	{
		explicit ClientLibrary(const std::string& name);

		// The version text, in the form isql prints its own.
		std::string version() const;

		boost::dll::shared_library library;
		fbcpp::Client client;
		fb::IMaster* master;
		fb::IUtil* util;
		fb::IDecFloat16* decFloat16 = nullptr;
		fb::IDecFloat34* decFloat34 = nullptr;
		fb::IInt128* int128 = nullptr;
		ISC_LONG (*interpret)(ISC_SCHAR*, unsigned, const ISC_STATUS**);
		void (*sqlState)(char*, const ISC_STATUS*);
		void (*clientVersion)(ISC_SCHAR*);
	};

	// What the command line asked for; the same for every script of a run.
	struct IsqlOptions
	{
		std::string database;
		std::string user;
		std::string password;
		std::string role;
		std::string searchPath;
		std::string charsetSchema, charset;
		std::string term = ";";
		std::string outputFile;
		bool hasUser = false, hasPassword = false, hasRole = false, hasSearchPath = false, hasCharset = false;
		int numBuffers = 0;
		bool hasNumBuffers = false;
		int pageLength = 20;
		int sqlDialect = 0;
		int requestedDialect = 3;
		bool bail = false, echo = false, mergeStderr = false, mergeDiagnostic = false;
		bool autoDdl = true, noDbTriggers = false, warnings = true, quiet = false;
		bool heading = true, autoTerm = false, versionInfo = false;
	};

	class LineReader
	{
	public:
		LineReader(int fd, bool owned)
			: fd{fd},
			  owned{owned}
		{
		}

		LineReader(const LineReader&) = delete;
		LineReader& operator=(const LineReader&) = delete;
		~LineReader();

		// The next line without its line end; `ends` counts the \n and \r
		// characters removed.  False at the end of the input.
		bool next(std::string& line, unsigned& ends, Channel* flushBeforeBlocking);

	private:
		bool fill(Channel* flushBeforeBlocking);

		int fd;
		bool owned;
		std::string buffer;
		std::size_t pos = 0;
		bool eof = false;
	};

	class Session
	{
	public:
		Session(ClientLibrary& lib, const IsqlOptions& options, Channel& stdoutChannel, Channel& stderrChannel);
		~Session();

		Session(const Session&) = delete;
		Session& operator=(const Session&) = delete;

		// False (and a message printed) when the file cannot be opened.
		bool openInput(const std::string& file);
		void useStdin();

		// Runs the script; returns the exit code.
		int run();

	private:
		enum State
		{
			FOUND_EOF = -1,
			CONT = 0,
			EXIT = 1,
			BACKOUT = 2,
			ERR = 3,
			END = 4,
			SKIP = 5,
			FAIL = 6,
			TRUNCATED = 11
		};

		struct Input
		{
			std::unique_ptr<LineReader> reader;
			std::string fileName;
			std::string displayName;
			bool isStdin = false;
			unsigned line = 0;  // lines read when the current statement began
			unsigned aux = 0;   // lines read
		};

		struct Column
		{
			std::string field, relation, owner, alias, schema;
			int subType = 0, scale = 0;
			unsigned type = 0, length = 0, charSet = 0;
			bool nullable = false;
			unsigned offset = 0, nullOffset = 0;
			unsigned width = 0;
			bool isDbKey = false;
		};

		// output
		void out(std::string_view text)
		{
			outChannel->write(text);
		}

		void outf(const char* format, ...) __attribute__((format(printf, 2, 3)));
		void diagf(const char* format, ...) __attribute__((format(printf, 2, 3)));
		void errLine(std::string_view text);
		void flushOutput();

		// status
		bool failed()
		{
			return (status.getState() & fb::IStatus::STATE_ERRORS) != 0;
		}

		bool errmsg();
		void warning();

		// input
		bool readLine();
		int nextChar();
		State getStatement(Lexer::Statement& statement);

		// commands
		State frontend(const std::string& statement);
		State setFlag(const Command& command, bool& flag);
		State setDialect(const std::string& arg, std::string& badDialect);
		State setTerm(const Command& command);
		State setMaxRows(const std::string& arg);
		State setWidth(const Command& command);
		State printSettings();
		State connectCommand(const Command& command);
		State createDatabase(const Command& command);
		State dropDatabase();
		State newInput(const std::string& file);
		State newOutput(const std::string& file);
		State shell(const std::string& command);
		State showVersion();
		State newTransaction(const std::string& statement);

		// connection
		State newDatabase(const std::string& name, const char* user, const char* password, int numBuffers,
			const char* role, bool startUserTransaction);
		void disconnect(bool quietMode);
		bool dbCheck();
		void getVersion(bool calledByCreate);
		void checkAutoTerm();
		bool printUser(const std::string& name);
		std::string charsetName() const;

		// transactions
		bool startTransaction(fb::ITransaction*& transaction, unsigned length, const unsigned char* tpb);
		bool startUserTransaction();
		bool startDdlTransaction();
		bool commit(fb::ITransaction*& transaction);
		State endTransaction();
		void rollbackAll();
		void finish(bool commitWork);

		// statements
		State processStatement(const std::string& text);
		bool describe(fb::IMessageMetadata* metadata, std::vector<Column>& columns);
		void printMessage(fb::IMessageMetadata* metadata, const char* direction);
		void processPlan();
		long long recordCount(unsigned statementType);
		bool printPerformance(const ISC_INT64* before);
		const std::string& charsetToString(unsigned id);

		// values
		void computeWidths(std::vector<Column>& columns);
		void makeHeader(const std::vector<Column>& columns, std::string& header, std::string& underline);
		State printLine(const std::vector<Column>& columns, const unsigned char* buffer, std::string& line);
		unsigned printItem(std::string& line, const Column& column, const unsigned char* buffer);
		State printBlob(const Column& column, const ISC_QUAD* blobId, int subType);

		ClientLibrary& lib;
		fb::IStatus* rawStatus;
		fb::CheckStatusWrapper status;

		// streams
		Channel* stdoutChannel;
		Channel* stderrChannel;
		Channel* outChannel;
		Channel* errChannel;
		Channel* diagChannel;
		std::unique_ptr<FileChannel> outFile;

		// input
		std::vector<Input> inputs;
		Lexer lexer;
		std::string currentLine;
		bool haveLine = false;
		int column = -1;
		bool interactive = true;
		bool inputFile = false;
		std::string prompt;

		// the connection
		fb::IAttachment* db = nullptr;
		fb::ITransaction* userTransaction = nullptr;  // M__trans
		fb::ITransaction* ddlTransaction = nullptr;   // D__trans
		fb::IStatement* statement = nullptr;
		std::string dbName;
		unsigned sqlDialect = 0;
		unsigned requestedDialect = 3;
		unsigned dbDialect = 0;
		unsigned dialectSpoken = 0;
		unsigned majorOds = 0, minorOds = 0;
		unsigned attCharset = 0;
		std::vector<std::pair<unsigned, std::string>> charsetNames;
		bool charsetNamesLoaded = false;

		// command line
		std::string user, password, role, searchPath;
		bool hasUser, hasPassword, hasRole, hasSearchPath;
		int numBuffers;
		bool hasNumBuffers;
		bool quiet, versionInfo, mergeStderr, mergeDiagnostic, noDbTriggers;
		unsigned pageLength;
		std::string term;
		std::string initialOutputFile;

		// SET
		bool echo, timeDisplay = false, sqldaDisplay = false, stats = false, autoDdl, warnings;
		int blobDisplay = 1;
		bool list = false, count = false, plan = false, planOnly = false, explainPlan = false;
		bool autoTerm, heading, bail, keepTranParams = true, explainCommand = false;
		unsigned long maxRows = 0;
		unsigned statementTimeout = 0;
		bool hasCharset;
		std::string charsetSchema, charset;
		std::string tranParams = "SET TRANSACTION";
		std::vector<std::pair<std::string, unsigned>> widths;

		int exitValue = 0;
		bool abortFlag = false;
		std::vector<unsigned char> rowBuffer;
	};

	std::string nameToString(const std::string& name);
}  // namespace fbq

#endif
