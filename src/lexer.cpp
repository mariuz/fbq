#include "lexer.h"

#include <algorithm>
#include <cctype>

namespace fbq
{
	namespace
	{
		std::string upper(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::toupper(c); });
			return text;
		}
	}  // namespace

	bool Lexer::isSpace(char c)
	{
		return std::isspace(static_cast<unsigned char>(c)) != 0;
	}

	std::string Lexer::trim(std::string_view text)
	{
		std::size_t b = 0, e = text.size();

		while (b < e && isSpace(text[b]))
			++b;

		while (e > b && isSpace(text[e - 1]))
			--e;

		return std::string{text.substr(b, e - b)};
	}

	// Each run of blanks and comments becomes one blank; strings are kept.
	std::string Lexer::stripComments(std::string_view statement)
	{
		// The statement may end in a line comment without its newline.
		Lexer lexer{std::string{statement} + "\n"};
		std::string out;

		try
		{
			while (lexer.pos < lexer.buffer.size())
			{
				auto old = lexer.pos;
				lexer.skipSpacesAndComments();

				if (lexer.pos > old)
					out += ' ';

				old = lexer.pos;
				Token ignored;

				if (!lexer.stringToken(ignored) && lexer.pos < lexer.buffer.size())
					++lexer.pos;

				out.append(lexer.buffer, old, lexer.pos - old);
			}
		}
		catch (const Incomplete&)
		{
			return trim(statement);
		}

		return trim(out);
	}

	bool Lexer::isEmpty() const
	{
		return trim(std::string_view{buffer}.substr(deletePos)).empty();
	}

	void Lexer::append(std::string_view text)
	{
		buffer.append(text);
	}

	void Lexer::reset()
	{
		buffer.clear();
		pos = deletePos = 0;
	}

	std::optional<Lexer::Statement> Lexer::nextStatement(std::string_view term, Incomplete& incomplete)
	{
		buffer.erase(0, deletePos);
		pos -= deletePos;
		deletePos = 0;
		incomplete.insideComment = false;

		try
		{
			if (pos < buffer.size())
			{
				skipSpacesAndComments();
				const auto save = pos;

				// "?" alone on a line is the help command, with no terminator.
				if (buffer.size() - pos > 1 && buffer[pos] == '?')
				{
					if (buffer[++pos] == '\r')
						++pos;

					if (pos < buffer.size() && buffer[pos] == '\n')
					{
						deletePos = ++pos;
						const auto text = trim(std::string_view{buffer}.substr(0, pos));
						return Statement{text, text};
					}
				}

				pos = save;
			}

			while (pos < buffer.size())
			{
				if (buffer.size() - pos >= term.size() && buffer.compare(pos, term.size(), term) == 0)
				{
					const auto head = buffer.substr(0, pos);
					pos += term.size();
					const auto trailing = pos;
					skipSpacesAndComments();
					deletePos = pos;

					const auto tail = buffer.substr(trailing, pos - trailing);
					return Statement{trim(head + tail), trim(head + ";" + tail)};
				}

				Token ignored;

				if (!stringToken(ignored) && pos < buffer.size())
					++pos;

				skipSpacesAndComments();
			}
		}
		catch (const Incomplete& error)
		{
			incomplete = error;
			return std::nullopt;
		}

		return std::nullopt;
	}

	Token Lexer::token()
	{
		skipSpacesAndComments();
		Token token;

		if (pos >= buffer.size())
		{
			token.type = Token::END;
			return token;
		}

		if (stringToken(token))
			return token;

		const auto start = pos;

		if (buffer[pos] == ';' || buffer[pos] == '.')
			token.processed = buffer[pos++];
		else
		{
			while (pos < buffer.size() && !isSpace(buffer[pos]))
				++pos;

			token.processed = upper(buffer.substr(start, pos - start));
		}

		token.raw = buffer.substr(start, pos - start);
		return token;
	}

	Token Lexer::nameToken()
	{
		skipSpacesAndComments();
		Token token;

		if (pos >= buffer.size())
		{
			token.type = Token::END;
			return token;
		}

		if (stringToken(token))
			return token;

		const auto start = pos;

		if (buffer[pos] == ';')
			token.processed = buffer[pos++];
		else
		{
			while (pos < buffer.size() && !isSpace(buffer[pos]) && buffer[pos] != '.')
				++pos;

			token.processed = upper(buffer.substr(start, pos - start));
		}

		token.raw = buffer.substr(start, pos - start);
		return token;
	}

	// A quoted string, a quoted identifier or a q'{...}' literal at pos.
	// Throws Incomplete (and leaves pos at its start) when it is not closed.
	bool Lexer::stringToken(Token& token)
	{
		if (pos >= buffer.size())
			return false;

		const auto start = pos;
		const auto end = buffer.size();
		const char first = buffer[pos];
		token.processed.clear();

		if (first == '\'' || first == '"')
		{
			++pos;

			while (pos != end)
			{
				if (buffer[pos] == first)
				{
					if (pos + 1 < end && buffer[pos + 1] == first)
						++pos;
					else
						break;
				}

				token.processed += buffer[pos++];
			}

			if (pos == end)
			{
				pos = start;
				throw Incomplete{false};
			}

			++pos;
			token.type = first == '\'' ? Token::STRING : Token::META_STRING;
		}
		else if ((first == 'q' || first == 'Q') && pos + 1 != end && buffer[pos + 1] == '\'')
		{
			bool closed = false;

			if (pos + 4 < end)
			{
				char close = buffer[pos + 2];

				switch (close)
				{
					case '{':
						close = '}';
						break;
					case '[':
						close = ']';
						break;
					case '(':
						close = ')';
						break;
					case '<':
						close = '>';
						break;
				}

				pos += 3;

				while (pos + 1 < end)
				{
					if (buffer[pos] == close && buffer[pos + 1] == '\'')
					{
						pos += 2;
						closed = true;
						break;
					}

					token.processed += buffer[pos++];
				}
			}

			if (!closed)
			{
				pos = start;
				throw Incomplete{false};
			}

			token.type = Token::STRING;
		}
		else
			return false;

		token.raw = buffer.substr(start, pos - start);
		return true;
	}

	void Lexer::skipSpacesAndComments()
	{
		const auto end = buffer.size();

		while (pos != end && (isSpace(buffer[pos]) || buffer[pos] == '-' || buffer[pos] == '/'))
		{
			while (pos != end && isSpace(buffer[pos]))
				++pos;

			if (pos == end)
				break;

			const auto start = pos;

			if (buffer[pos] == '-')
			{
				if (pos + 1 == end || buffer[pos + 1] != '-')
					break;

				bool finished = false;
				pos += 2;

				while (pos != end)
				{
					const char c = buffer[pos++];

					if (c == '\r')
					{
						if (pos != end && buffer[pos] == '\n')
							++pos;

						finished = true;
						break;
					}
					else if (c == '\n')
					{
						finished = true;
						break;
					}
				}

				if (!finished)
				{
					pos = start;
					throw Incomplete{true};
				}
			}
			else if (buffer[pos] == '/')
			{
				if (pos + 1 == end || buffer[pos + 1] != '*')
					break;

				bool finished = false;
				pos += 2;

				while (pos != end)
				{
					const char c = buffer[pos++];

					if (c == '*' && pos != end && buffer[pos] == '/')
					{
						++pos;
						finished = true;
						break;
					}
				}

				if (!finished)
				{
					pos = start;
					throw Incomplete{true};
				}
			}
		}
	}

	namespace
	{
		class Parser
		{
		public:
			explicit Parser(const std::string& statement)
				: lexer{statement}
			{
			}

			Command parse()
			{
				const auto commandToken = lexer.token();

				if (commandToken.type != Token::OTHER)
					return {};

				const auto& command = commandToken.processed;
				Command result;

				if (command == "ADD")
				{
					if (qualifiedName() && eof())
						return unsupported("ADD");
				}
				else if (command == "BLOBDUMP" || command == "BLOBVIEW")
				{
					if (const auto id = lexer.token(); id.type != Token::END)
					{
						if (id.processed.empty())
							return {};

						if (command == "BLOBDUMP")
						{
							if (fileName() && eof())
								return unsupported("BLOBDUMP");
						}
						else if (eof())
							return unsupported("BLOBVIEW");
					}
				}
				else if (command == "CONNECT")
				{
					result.kind = Command::CONNECT;

					if (tokenList(result.args))
						return result;
				}
				else if (command == "COPY")
				{
					if (qualifiedName() && qualifiedName() && fileName() && eof())
						return unsupported("COPY");
				}
				else if (command == "CREATE")
				{
					if (const auto what = lexer.token(); what.type == Token::OTHER && what.processed == "DATABASE")
					{
						result.kind = Command::CREATE_DATABASE;

						if (tokenList(result.args))
							return result;
					}
				}
				else if (command == "DROP")
				{
					if (const auto what = lexer.token(); what.type == Token::OTHER && what.processed == "DATABASE")
					{
						if (eof())
							return simple(Command::DROP_DATABASE);
					}
				}
				else if (command == "EDIT")
				{
					fileName();

					if (eof())
						return unsupported("EDIT");
				}
				else if (command == "EXIT")
				{
					if (eof())
						return simple(Command::EXIT);
				}
				else if (command == "EXPLAIN")
				{
					if (auto query = restOfText())
					{
						result.kind = Command::EXPLAIN;
						result.arg = std::move(*query);
						return result;
					}
				}
				else if (command == "HELP" || command == "?")
				{
					if (const auto token = lexer.token(); token.type == Token::END)
						return unsupported("HELP");
					else if (token.type == Token::OTHER && eof())
						return unsupported("HELP");
				}
				else if (command.length() >= 2 && isPrefix(command, "INPUT"))
				{
					if (auto file = fileName())
					{
						result.kind = Command::INPUT;
						result.arg = std::move(*file);

						if (eof())
							return result;
					}
				}
				else if (command.length() >= 3 && isPrefix(command, "OUTPUT"))
				{
					result.kind = Command::OUTPUT;

					if (auto file = fileName())
						result.arg = std::move(*file);

					if (eof())
						return result;
				}
				else if (command == "QUIT")
				{
					if (eof())
						return simple(Command::QUIT);
				}
				else if (command == "SET")
					return parseSet();
				else if (command == "SHELL")
				{
					result.kind = Command::SHELL;

					if (auto text = restOfText())
						result.arg = std::move(*text);

					return result;
				}
				else if (command == "SHOW")
					return parseShow();

				return {};
			}

		private:
			static bool isPrefix(const std::string& text, std::string_view of)
			{
				return of.substr(0, text.size()) == text;
			}

			static bool matches(const std::string& text, std::string_view command, unsigned minLength)
			{
				return text == command || (minLength && text.length() >= minLength && isPrefix(text, command));
			}

			static Command simple(Command::Kind kind)
			{
				Command command;
				command.kind = kind;
				return command;
			}

			static Command unsupported(const char* what)
			{
				Command command;
				command.kind = Command::UNSUPPORTED;
				command.what = what;
				return command;
			}

			bool eof()
			{
				return lexer.token().type == Token::END;
			}

			std::optional<std::string> name()
			{
				const auto token = lexer.nameToken();

				if (token.type != Token::END)
					return token.processed;

				return std::nullopt;
			}

			// [schema.]object ; `schema` stays empty without a dot.
			bool qualifiedName(std::string* schema = nullptr, std::string* object = nullptr)
			{
				auto first = name();

				if (!first)
					return false;

				std::string schemaName, objectName = *first;
				auto savePos = lexer.position();

				if (const auto dot = lexer.token(); dot.type == Token::OTHER && dot.raw == ".")
				{
					if (auto second = name())
					{
						schemaName = objectName;
						objectName = *second;
						savePos = lexer.position();
					}
				}

				lexer.setPosition(savePos);

				if (schema)
					*schema = schemaName;

				if (object)
					*object = objectName;

				return true;
			}

			std::optional<std::string> fileName()
			{
				const auto token = lexer.token();

				if (token.type == Token::STRING || token.type == Token::META_STRING)
					return token.processed;
				else if (token.type != Token::END)
					return token.raw;

				return std::nullopt;
			}

			// Everything up to the last token, as written.
			std::optional<std::string> restOfText()
			{
				const auto start = lexer.position();
				auto last = start;
				bool first = true;

				while (true)
				{
					if (lexer.token().type == Token::END)
					{
						if (first)
							return std::nullopt;

						return Lexer::trim(std::string_view{lexer.text()}.substr(start, last - start));
					}

					last = lexer.position();
					first = false;
				}
			}

			// One or more tokens up to the end; false when there is none.
			bool tokenList(std::vector<Token>& args)
			{
				while (true)
				{
					auto token = lexer.token();

					if (token.type == Token::END)
						return !args.empty();

					args.push_back(std::move(token));
				}
			}

			// SET <command> [<arg>] : nullopt when it is another command.
			std::optional<Command> setOption(const std::string& text, Command::Kind kind, std::string_view command,
				unsigned minLength = 0, bool processed = true)
			{
				if (!matches(text, command, minLength))
					return std::nullopt;

				Command result;
				result.kind = kind;

				if (const auto arg = lexer.token(); arg.type != Token::END)
				{
					result.arg = processed ? arg.processed : arg.raw;
					result.hasArg = true;

					if (!eof())
						return Command{};
				}

				return result;
			}

			Command parseSet()
			{
				const auto setToken = lexer.token();

				if (setToken.type == Token::END)
					return simple(Command::SET);

				if (setToken.type != Token::OTHER)
					return {};

				const auto& text = setToken.processed;
				Command result;

				if (auto parsed = setOption(text, Command::SET_AUTODDL, "AUTODDL", 4))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_AUTOTERM, "AUTOTERM"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_BAIL, "BAIL"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_BLOBDISPLAY, "BLOBDISPLAY", 4))
					return *parsed;
				else if (text == "BULK_INSERT")
				{
					if (restOfText())
						return unsupported("SET BULK_INSERT");
				}
				else if (auto parsed = setOption(text, Command::SET_COUNT, "COUNT"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_ECHO, "ECHO"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::UNSUPPORTED, "EXEC_PATH_DISPLAY"))
					return parsed->kind == Command::NONE ? *parsed : unsupported("SET EXEC_PATH_DISPLAY");
				else if (auto parsed = setOption(text, Command::SET_EXPLAIN, "EXPLAIN"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_HEADING, "HEADING"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_KEEP_TRAN_PARAMS, "KEEP_TRAN_PARAMS", 9))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_LIST, "LIST"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_LOCAL_TIMEOUT, "LOCAL_TIMEOUT"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_MAXROWS, "MAXROWS"))
					return *parsed;
				else if (text == "NAMES")
				{
					result.kind = Command::SET_NAMES;
					result.hasArg = qualifiedName(&result.arg2, &result.arg);

					if (eof())
						return result;
				}
				else if (auto parsed = setOption(text, Command::UNSUPPORTED, "PER_TABLE_STATS", 7))
					return parsed->kind == Command::NONE ? *parsed : unsupported("SET PER_TABLE_STATS");
				else if (auto parsed = setOption(text, Command::SET_PLAN, "PLAN"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_PLANONLY, "PLANONLY"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_MAXROWS, "ROWCOUNT"))
					return *parsed;
				else if (text == "SQL")
				{
					if (const auto dialect = lexer.token(); dialect.type == Token::OTHER && dialect.processed == "DIALECT")
					{
						if (const auto arg = lexer.token(); arg.type != Token::END)
						{
							result.kind = Command::SET_SQL_DIALECT;
							result.arg = arg.processed;

							if (eof())
								return result;
						}
					}
				}
				else if (auto parsed = setOption(text, Command::SET_SQLDA_DISPLAY, "SQLDA_DISPLAY"))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_STATS, "STATS", 4))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_TERM, "TERMINATOR", 4, false))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_TIME, "TIME"))
				{
					// SET TIME ZONE is the server's
					if (parsed->kind == Command::SET_TIME && parsed->arg == "ZONE")
						return {};

					return *parsed;
				}
				else if (text.length() >= 5 && isPrefix(text, "TRANSACTION"))
				{
					result.kind = Command::SET_TRANSACTION;
					result.arg = lexer.text();
					return result;
				}
				else if (auto parsed = setOption(text, Command::SET_WARNINGS, "WARNINGS", 7))
					return *parsed;
				else if (auto parsed = setOption(text, Command::SET_WARNINGS, "WNG"))
					return *parsed;
				else if (text == "WIDTH")
				{
					if (const auto column = lexer.token(); column.type != Token::END)
					{
						result.kind = Command::SET_WIDTH;
						result.arg = column.processed;

						if (const auto width = lexer.token(); width.type != Token::END)
						{
							result.arg2 = width.processed;

							if (!eof())
								return {};
						}

						return result;
					}
				}
				else if (auto parsed = setOption(text, Command::UNSUPPORTED, "WIRE_STATS", 4))
					return parsed->kind == Command::NONE ? *parsed : unsupported("SET WIRE_STATS");

				return {};
			}

			// SHOW is not implemented, except SHOW VERSION.  What isql would
			// not accept as a SHOW command either still goes to the server.
			Command parseShow()
			{
				const auto showToken = lexer.token();

				if (showToken.type == Token::END)
					return unsupported("SHOW");

				if (showToken.type != Token::OTHER)
					return {};

				const auto& text = showToken.processed;

				if (text == "VER" || text == "VERSION")
				{
					if (eof())
						return simple(Command::SHOW_VERSION);

					return {};
				}

				struct Show
				{
					std::string_view name;
					unsigned minLength;
				};

				static constexpr Show shows[] = {
					{"CHECKS", 5}, {"COLLATES", 7}, {"COLLATIONS", 9}, {"COMMENTS", 7}, {"DATABASE", 0},
					{"DB", 0}, {"DEPENDENCIES", 5}, {"DEPENDENCY", 5}, {"DOMAINS", 6}, {"EXCEPTIONS", 5},
					{"FILTERS", 6}, {"FUNCTIONS", 4}, {"INDEXES", 3}, {"INDICES", 0}, {"GENERATORS", 3},
					{"GRANTS", 5}, {"MAPPINGS", 3}, {"PACKAGES", 4}, {"PROCEDURES", 4}, {"PUBLICATIONS", 3},
					{"ROLES", 4}, {"SCHEMAS", 4}, {"SECCLASSES", 6}, {"SEQUENCES", 3}, {"SQL", 0},
					{"SYSTEM", 3}, {"TABLES", 5}, {"TRIGGERS", 4}, {"USERS", 0}, {"VIEWS", 4},
					{"WIRE_STATISTICS", 9}, {"WIRE_STATS", 0}, {"CONSTANTS", 5},
				};

				for (const auto& show : shows)
				{
					if (matches(text, show.name, show.minLength))
						return unsupported("SHOW");
				}

				return {};
			}

			Lexer lexer;
		};
	}  // namespace

	Command parseCommand(const std::string& statement)
	{
		return Parser{statement}.parse();
	}
}  // namespace fbq
