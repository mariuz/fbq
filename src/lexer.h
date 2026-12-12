// The statement splitter and the frontend command parser.
//
// Both follow isql's own rules (FrontendLexer / FrontendParser in the Firebird
// tree), because every quirk is observable: where a statement ends decides
// which text the server sees, and which line number an error reports.
#ifndef FBQ_LEXER_H
#define FBQ_LEXER_H

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fbq
{
	struct Token
	{
		enum Type
		{
			END,
			STRING,       // '...' or q'{...}'
			META_STRING,  // "..."
			OTHER
		};

		Type type = OTHER;
		std::string raw;        // as written
		std::string processed;  // unquoted (strings) or upper-cased (words)

		const std::string& text() const
		{
			return type == STRING || type == META_STRING ? processed : raw;
		}
	};

	class Lexer
	{
	public:
		struct Statement
		{
			std::string withoutTerm;
			std::string withSemicolon;
		};

		// A token (a string, a comment) is still open at the end of the buffer.
		struct Incomplete
		{
			bool insideComment;
		};

		explicit Lexer(std::string_view text = {})
			: buffer{text}
		{
		}

		static bool isSpace(char c);
		static std::string trim(std::string_view text);
		static std::string stripComments(std::string_view statement);

		const std::string& text() const
		{
			return buffer;
		}

		std::size_t position() const
		{
			return pos;
		}

		void setPosition(std::size_t newPos)
		{
			pos = newPos;
		}

		// Start again from the beginning of the buffer: the statement that
		// was cut there was not complete (SET AUTOTERM).
		void rewind()
		{
			deletePos = 0;
		}

		bool isEmpty() const;
		void append(std::string_view text);
		void reset();

		// The next statement closed by `term`, or nullopt when the buffer
		// does not hold a whole one yet (`incomplete` then says why).
		std::optional<Statement> nextStatement(std::string_view term, Incomplete& incomplete);

		Token token();
		Token nameToken();

	private:
		bool stringToken(Token& token);
		void skipSpacesAndComments();

		std::string buffer;
		std::size_t pos = 0;
		std::size_t deletePos = 0;
	};

	// A frontend command: one that isql executes itself instead of sending
	// it to the server.
	struct Command
	{
		enum Kind
		{
			NONE,  // not a frontend command: goes to the server
			CONNECT,
			CREATE_DATABASE,
			DROP_DATABASE,
			EXIT,
			QUIT,
			INPUT,
			OUTPUT,
			SHELL,
			EXPLAIN,
			SHOW,
			HELP,
			BLOB,  // BLOBDUMP (hasArg: arg2 is the file) and BLOBVIEW; arg is the blob id
			EDIT,
			UNSUPPORTED,  // an isql command fbq does not implement
			SET,          // SET alone: print the settings
			SET_AUTODDL,
			SET_AUTOTERM,
			SET_BAIL,
			SET_BLOBDISPLAY,
			SET_COUNT,
			SET_ECHO,
			SET_EXPLAIN,
			SET_HEADING,
			SET_KEEP_TRAN_PARAMS,
			SET_LIST,
			SET_LOCAL_TIMEOUT,
			SET_MAXROWS,
			SET_NAMES,
			SET_PLAN,
			SET_PLANONLY,
			SET_SQL_DIALECT,
			SET_SQLDA_DISPLAY,
			SET_STATS,
			SET_PER_TABLE_STATS,
			SET_WIRE_STATS,
			SET_EXEC_PATH_DISPLAY,
			SET_TERM,
			SET_TIME,
			SET_TRANSACTION,
			SET_WARNINGS,
			SET_WIDTH
		};

		// SHOW <what>
		enum Show
		{
			SHOW_OPTIONS,  // SHOW alone: the list of what can be shown
			SHOW_CHECKS,
			SHOW_COLLATIONS,
			SHOW_COMMENTS,
			SHOW_CONSTANTS,
			SHOW_DATABASE,
			SHOW_DEPENDENCIES,
			SHOW_DOMAINS,
			SHOW_EXCEPTIONS,
			SHOW_FILTERS,
			SHOW_FUNCTIONS,
			SHOW_GENERATORS,
			SHOW_GRANTS,
			SHOW_INDEXES,
			SHOW_MAPPINGS,
			SHOW_PACKAGES,
			SHOW_PROCEDURES,
			SHOW_PUBLICATIONS,
			SHOW_ROLES,
			SHOW_SCHEMAS,
			SHOW_SECCLASSES,
			SHOW_SQL_DIALECT,
			SHOW_SYSTEM,
			SHOW_TABLES,
			SHOW_TRIGGERS,
			SHOW_USERS,
			SHOW_VERSION,
			SHOW_VIEWS,
			SHOW_WIRE_STATS
		};

		Kind kind = NONE;
		Show show = SHOW_OPTIONS;
		bool hasName = false;                // SHOW: a name was given
		std::string schema, package, object;  // SHOW: that name
		bool detail = false;                 // SHOW SECCLASSES ... DETAIL
		int objectType = -1;                 // SHOW SYSTEM <type>
		std::string arg;          // the argument, or the whole text
		std::string arg2;         // SET WIDTH: the width
		bool hasArg = false;      // an optional argument was given
		std::vector<Token> args;  // CONNECT, CREATE DATABASE
		const char* what = "";    // UNSUPPORTED: the command's name
	};

	Command parseCommand(const std::string& statement);
}  // namespace fbq

#endif
