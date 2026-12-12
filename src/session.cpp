// The session: input, frontend commands, connections and transactions.
#include "session.h"

#include "meta.h"

#include <utility>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdarg>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace fbq
{
	namespace
	{
		// isql's transaction for DDL under SET AUTODDL
		const unsigned char DDL_TPB[] = {
			isc_tpb_version1, isc_tpb_write, isc_tpb_read_committed, isc_tpb_wait, isc_tpb_no_rec_version};

		constexpr std::size_t MAX_TERM = 31;
		constexpr const char* SQL_PROMPT = "SQL> ";
		constexpr const char* CON_PROMPT = "CON> ";

		unsigned vaxInteger(const unsigned char* p, unsigned length)
		{
			unsigned value = 0;

			for (unsigned i = 0; i < length && i < 4; ++i)
				value |= static_cast<unsigned>(p[i]) << (8 * i);

			return value;
		}

		std::string formatv(const char* format, va_list args)
		{
			va_list copy;
			va_copy(copy, args);
			char small[512];
			const int n = std::vsnprintf(small, sizeof(small), format, copy);
			va_end(copy);

			if (n < 0)
				return {};

			if (static_cast<std::size_t>(n) < sizeof(small))
				return std::string(small, n);

			std::string big(n + 1, '\0');
			std::vsnprintf(big.data(), big.size(), format, args);
			big.resize(n);
			return big;
		}

		// The directory part of a path, with its separator.
		std::string directoryOf(const std::string& path)
		{
			const auto slash = path.rfind('/');
			return slash == std::string::npos ? std::string{} : path.substr(0, slash + 1);
		}
	}  // namespace

	ClientLibrary::ClientLibrary(const std::string& name)
		: library{name, boost::dll::load_mode::append_decorations | boost::dll::load_mode::search_system_folders},
		  client{library},
		  master{client.getMaster()},
		  util{client.getUtil()}
	{
		interpret = library.get<ISC_LONG(ISC_SCHAR*, unsigned, const ISC_STATUS**)>("fb_interpret");
		sqlState = library.get<void(char*, const ISC_STATUS*)>("fb_sqlstate");
		clientVersion = library.get<void(ISC_SCHAR*)>("isc_get_client_version");

		if (library.has("KEYWORD_stringIsAToken"))
			isKeyword = library.get<bool(const char*)>("KEYWORD_stringIsAToken");

		setKeywordCheck(isKeyword);

		if (library.has("fb_shutdown_callback"))
		{
			shutdownCallback = library.get<ISC_STATUS(ISC_STATUS*, int (*)(const int, const int, void*), const int, void*)>(
				"fb_shutdown_callback");
		}

		fb::IStatus* raw = master->getStatus();
		fb::CheckStatusWrapper status{raw};
		decFloat16 = util->getDecFloat16(&status);
		decFloat34 = util->getDecFloat34(&status);
		int128 = util->getInt128(&status);
		raw->dispose();
	}

	// The version isql prints is the version of its build.  fbq has no
	// such thing; it prints the client library's, which is what an isql of
	// the same installation says.  The library reports "LI-V6.3.<n>.<build>
	// Firebird <major>.<minor> ..." where 6.3 is a constant kept for old
	// InterBase clients; the real version is put back in its place.
	std::string ClientLibrary::version() const
	{
		char raw[256] = "";
		clientVersion(raw);
		std::string text = raw;

		const auto product = text.find(" Firebird ");
		const auto fixed = text.find("6.3.");

		if (product != std::string::npos && fixed != std::string::npos && fixed < product)
		{
			auto end = product + 10;

			while (end < text.size() && (std::isdigit(static_cast<unsigned char>(text[end])) || text[end] == '.'))
				++end;

			const auto real = text.substr(product + 10, end - product - 10);

			if (std::count(real.begin(), real.end(), '.') == 1)
				text.replace(fixed, 3, real);
		}

		return text;
	}

	LineReader::~LineReader()
	{
		if (owned)
			::close(fd);
	}

	bool LineReader::fill(Channel* flushBeforeBlocking)
	{
		if (eof)
			return false;

		if (pos > 0)
		{
			buffer.erase(0, pos);
			pos = 0;
		}

		// Someone may be waiting for the answer before sending more.
		if (flushBeforeBlocking)
		{
			pollfd p{fd, POLLIN, 0};

			if (::poll(&p, 1, 0) == 0)
				flushBeforeBlocking->flush();
		}

		char chunk[65536];
		ssize_t n;

		do
		{
			n = ::read(fd, chunk, sizeof(chunk));
		} while (n < 0 && errno == EINTR);

		if (n <= 0)
		{
			eof = true;
			return false;
		}

		buffer.append(chunk, static_cast<std::size_t>(n));
		return true;
	}

	bool LineReader::next(std::string& line, unsigned& ends, Channel* flushBeforeBlocking)
	{
		line.clear();
		ends = 0;
		std::size_t newline;

		while ((newline = buffer.find('\n', pos)) == std::string::npos)
		{
			if (!fill(flushBeforeBlocking))
				break;
		}

		if (newline == std::string::npos)
		{
			if (pos >= buffer.size())
				return false;

			line.assign(buffer, pos, std::string::npos);
			pos = buffer.size();
		}
		else
		{
			line.assign(buffer, pos, newline + 1 - pos);
			pos = newline + 1;
		}

		// isql strips every trailing \n and \r, and counts each as a line.
		while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
		{
			line.pop_back();
			++ends;
		}

		return true;
	}

	Session::Session(ClientLibrary& lib, const IsqlOptions& o, Channel& stdoutChannel, Channel& stderrChannel)
		: lib{lib},
		  rawStatus{lib.master->getStatus()},
		  status{rawStatus},
		  stdoutChannel{&stdoutChannel},
		  stderrChannel{&stderrChannel},
		  outChannel{&stdoutChannel},
		  errChannel{o.mergeStderr ? &stdoutChannel : &stderrChannel},
		  diagChannel{&stdoutChannel},
		  dbName{o.database},
		  sqlDialect{static_cast<unsigned>(o.sqlDialect)},
		  requestedDialect{static_cast<unsigned>(o.requestedDialect)},
		  user{o.user},
		  password{o.password},
		  role{o.role},
		  searchPath{o.searchPath},
		  hasUser{o.hasUser},
		  hasPassword{o.hasPassword},
		  hasRole{o.hasRole},
		  hasSearchPath{o.hasSearchPath},
		  numBuffers{o.numBuffers},
		  hasNumBuffers{o.hasNumBuffers},
		  quiet{o.quiet},
		  versionInfo{o.versionInfo},
		  mergeStderr{o.mergeStderr},
		  mergeDiagnostic{o.mergeDiagnostic},
		  noDbTriggers{o.noDbTriggers},
		  pageLength{static_cast<unsigned>(o.pageLength)},
		  term{o.term.substr(0, MAX_TERM)},
		  initialOutputFile{o.outputFile},
		  echo{o.echo},
		  autoDdl{o.autoDdl},
		  warnings{o.warnings},
		  autoTerm{o.autoTerm},
		  heading{o.heading},
		  bail{o.bail},
		  hasCharset{o.hasCharset},
		  charsetSchema{o.charsetSchema},
		  charset{o.charset}
	{
		if (const char* fast = std::getenv("FBQ_FAST_DML"); fast && *fast == '0')
			fastDml = false;
	}

	Session::~Session()
	{
		releaseInterrupt();

		if (!historyFile.empty())
			::unlink(historyFile.c_str());

		flushOutput();
		rawStatus->dispose();
	}

	void Session::outf(const char* format, ...)
	{
		if (!pendingOut.empty())
			writePending();

		va_list args;
		va_start(args, format);
		outChannel->write(formatv(format, args));
		va_end(args);
	}

	void Session::diagf(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		diagChannel->write(formatv(format, args));
		va_end(args);
	}

	// A line on the error stream.  Whatever stdout holds goes out first, so
	// that the two streams interleave as isql's unbuffered writes do.
	void Session::errLine(std::string_view text)
	{
		if (errChannel == stderrChannel)
			flushOutput();

		errChannel->write(text);
		errChannel->write("\n");

		if (errChannel == stderrChannel)
			errChannel->flush();
	}

	void Session::writePending()
	{
		const std::string text = std::move(pendingOut);
		pendingOut.clear();
		outChannel->write(text);
	}

	void Session::flushOutput()
	{
		stdoutChannel->flush();

		if (outFile)
			outFile->flush();
	}

	// isql's ISQL_errmsg: prints the status vector, errors and warnings, and
	// tells whether there was an error.
	bool Session::errmsg()
	{
		const unsigned state = status.getState();

		if (quiet && (state & fb::IStatus::STATE_ERRORS))
			exitValue = 1;

		const ISC_STATUS* const vector = status.getErrors();
		const ISC_STATUS* vec = vector;

		if (vec[0] != isc_arg_gds)
			return false;

		if (!(state & fb::IStatus::STATE_ERRORS) && (!(state & fb::IStatus::STATE_WARNINGS) || !warnings))
			return false;

		char text[1024];

		if (state & fb::IStatus::STATE_ERRORS)
		{
			char sqlState[6] = "";
			lib.sqlState(sqlState, vector);
			errLine(std::string{"Statement failed, SQLSTATE = "} + sqlState);

			if (lib.interpret(text, sizeof(text), &vec))
			{
				errLine(text);
				text[0] = '-';

				while (lib.interpret(text + 1, sizeof(text) - 1, &vec))
					errLine(text);
			}
		}

		if (inputFile)
		{
			long line = -1;

			if (vector[0] == isc_arg_gds && vector[1] == isc_dsql_error && vector[2] == isc_arg_gds &&
				vector[3] == isc_sqlerr && vec > &vector[9])
			{
				switch (vector[7])
				{
					case isc_dsql_field_err:
					case isc_dsql_procedure_err:
					case isc_dsql_relation_err:
					case isc_dsql_procedure_use_err:
					case isc_dsql_no_dup_name:
						vec = &vector[8];

						while (*vec++ != isc_arg_end)
						{
							if (vec[0] == isc_dsql_line_col_error && vec[1] == isc_arg_number)
							{
								line = static_cast<long>(vec[2]);
								break;
							}
						}
						break;

					case isc_dsql_token_unk_err:
						if (vector[8] == isc_arg_number)
							line = static_cast<long>(vector[9]);
						break;
				}
			}

			const auto& input = inputs.back();
			std::string where;

			if (line != -1)
				where = "At line " + std::to_string(line + static_cast<long>(input.line));
			else
				where = "After line " + std::to_string(input.line);

			where += " in file " + input.displayName;
			warning();
			errLine(where);
		}
		else
			warning();

		return (state & fb::IStatus::STATE_ERRORS) != 0;
	}

	void Session::warning()
	{
		if ((status.getState() & fb::IStatus::STATE_WARNINGS) && warnings)
		{
			const ISC_STATUS* vec = status.getWarnings();
			char text[1024];

			if (lib.interpret(text, sizeof(text), &vec))
			{
				errLine(text);
				text[0] = '-';

				while (lib.interpret(text + 1, sizeof(text) - 1, &vec))
					errLine(text);
			}
		}

		status.init();
	}

	bool Session::openInput(const std::string& file)
	{
		return newInput(file) == SKIP;
	}

	void Session::useStdin()
	{
		Input input;
		input.reader = std::make_unique<LineReader>(STDIN_FILENO, false);
		input.fileName = input.displayName = "stdin";
		input.isStdin = true;
		inputs.push_back(std::move(input));
	}

	bool Session::readLine()
	{
		column = 0;
		auto& input = inputs.back();

		unsigned ends = 0;

		if (interactive && !inputFile && input.isStdin && lineEditingAvailable())
		{
			// the editor shows the prompt itself
			flushOutput();
			stderrChannel->flush();
			haveLine = readTerminalLine(prompt.c_str(), currentLine);
			ends = haveLine ? 1 : 0;
		}
		else
		{
			if (interactive && !inputFile)
			{
				stdoutChannel->write(prompt);
				stdoutChannel->flush();
			}

			haveLine = input.reader->next(currentLine, ends, input.isStdin ? stdoutChannel : nullptr);
		}

		input.aux += ends;

		if (haveLine && echo)
		{
			out(currentLine);
			out("\n");
		}

		return haveLine;
	}

	int Session::nextChar()
	{
		if (column == -1)
			readLine();

		if (!haveLine)
			return EOF;

		if (static_cast<std::size_t>(column) == currentLine.size())
		{
			column = -1;
			return '\n';
		}

		return static_cast<unsigned char>(currentLine[column++]);
	}

	Session::State Session::getStatement(Lexer::Statement& result)
	{
		inputs.back().line = inputs.back().aux;

		const char* nextPrompt = lexer.isEmpty() ? SQL_PROMPT : CON_PROMPT;
		std::string pending;

		while (true)
		{
			if ((interactive && !inputFile) || echo)
				prompt = nextPrompt;

			const int c = nextChar();

			if (c == EOF)
			{
				pending += '\n';
				lexer.append(pending);
				pending.clear();

				bool empty = lexer.isEmpty();

				// Something of value before the end is an error.
				if (!empty)
				{
					empty = Lexer::stripComments(lexer.text()).empty();

					if (!empty)
						errLine("Expected end of statement, encountered EOF");
				}

				if (inputs.size() == 1)
					return FOUND_EOF;

				inputs.pop_back();
				inputs.back().line = inputs.back().aux;

				if ((interactive && !inputFile) || echo)
					nextPrompt = SQL_PROMPT;

				if (inputs.back().isStdin)
				{
					interactive = ::isatty(STDIN_FILENO) != 0;
					inputFile = false;
				}

				column = -1;

				if (!empty)
				{
					lexer.reset();
					exitValue = 1;
					return FAIL;
				}
			}
			else
			{
				pending += static_cast<char>(c);

				if (c == '\n' ||
					(pending.size() >= term.size() &&
						pending.compare(pending.size() - term.size(), term.size(), term) == 0))
				{
					lexer.append(pending);
					pending.clear();

					Lexer::Incomplete incomplete{false};

					if (auto found = lexer.nextStatement(term, incomplete))
					{
						result = std::move(*found);
						return CONT;
					}

					nextPrompt = incomplete.insideComment ? "---> " : lexer.isEmpty() ? SQL_PROMPT : CON_PROMPT;
				}
			}
		}
	}

	int Session::run()
	{
		if (inputs.empty())
			useStdin();

		interactive = !inputFile && ::isatty(STDIN_FILENO) != 0;

		if (!initialOutputFile.empty() && newOutput(initialOutputFile) == FAIL)
			return 1;

		if (mergeDiagnostic)
			diagChannel = outChannel;

		if (versionInfo)
			outf("ISQL Version: %s\n", lib.version().c_str());

		if (handleInterrupt)
			catchInterrupt();

		newDatabase(dbName, user.c_str(), password.c_str(), numBuffers, role.c_str(), true);
		dbCheck();

		bool done = false;

		while (!done)
		{
			if (abortFlag)
			{
				finish(false);
				break;
			}

			// Ctrl-C at a terminal: drop the input files, back to the prompt.
			if (interruptFlag)
			{
				interruptFlag = false;

				if (inputFile)
				{
					while (inputs.size() > 1 && !inputs.back().isStdin)
						inputs.pop_back();

					inputFile = false;
					lexer.reset();
					column = -1;
				}
			}

			Lexer::Statement text;
			State ret = getStatement(text);

			if (ret == CONT)
			{
				const auto stripped = Lexer::stripComments(text.withoutTerm);

				if (stripped.empty())
					ret = SKIP;
				else
					ret = frontend(Lexer::stripComments(stripped));
			}

			// No database yet: remind of the need to connect, and do not
			// execute the statement.
			if (dbName.empty() && ret == CONT)
			{
				if (!quiet)
					errLine("Use CONNECT or CREATE DATABASE to specify a database");

				ret = (!interactive && bail) ? FAIL : SKIP;
			}

			switch (ret)
			{
				case CONT:
				{
					// what EDIT shows: the statements that came from stdin
					const bool fromStdin = inputs.back().isStdin;

					switch (processStatement(autoTerm ? text.withSemicolon : text.withoutTerm))
					{
						case TRUNCATED:
							lexer.rewind();
							break;

						case ERR:
							exitValue = 1;

							if (!interactive && bail)
								abortFlag = true;
							[[fallthrough]];

						default:
							if (fromStdin)
								history.push_back(autoTerm ? text.withSemicolon : text.withoutTerm + term);
							break;
					}
					break;
				}

				case END:
				case FOUND_EOF:
				case EXIT:
					finish(!abortFlag);
					done = true;
					break;

				case BACKOUT:
					finish(false);
					done = true;
					break;

				case SKIP:
					break;

				default:
					exitValue = 1;

					if (!interactive && bail)
						abortFlag = true;
					break;
			}
		}

		if (!pendingOut.empty())
			writePending();

		if (!pendingStdout.empty())
			stdoutChannel->write(std::exchange(pendingStdout, {}));

		flushOutput();
		return exitValue;
	}

	// The end of the session: commit or roll back, then detach.
	void Session::finish(bool commitWork)
	{
		if (commitWork)
		{
			if (ddlTransaction)
				commit(ddlTransaction);

			if (userTransaction)
				commit(userTransaction);
		}
		else
			rollbackAll();

		if (statement)
		{
			statement->free(&status);

			if (!failed())
				statement = nullptr;
		}

		if (db)
		{
			db->detach(&status);

			if (!failed())
				db = nullptr;
		}

		statement = nullptr;
		db = nullptr;
		dbName.clear();
		ddlTransaction = userTransaction = nullptr;
	}

	void Session::rollbackAll()
	{
		if (ddlTransaction)
		{
			ddlTransaction->rollback(&status);

			if (!failed())
				ddlTransaction = nullptr;
		}

		if (userTransaction)
		{
			userTransaction->rollback(&status);

			if (!failed())
				userTransaction = nullptr;
		}
	}

	Session::State Session::setFlag(const Command& command, bool& flag)
	{
		if (command.arg.empty())
			flag = !flag;
		else if (command.arg == "ON")
			flag = true;
		else if (command.arg == "OFF")
			flag = false;
		else
			return ERR;

		return SKIP;
	}

	Session::State Session::frontend(const std::string& text)
	{
		const auto command = parseCommand(text);
		std::string badDialect;
		State ret = SKIP;

		switch (command.kind)
		{
			case Command::NONE:
				return CONT;

			case Command::CONNECT:
				ret = connectCommand(command);
				break;

			case Command::CREATE_DATABASE:
				ret = createDatabase(command);
				break;

			case Command::DROP_DATABASE:
				ret = dropDatabase();
				break;

			case Command::EXIT:
				return EXIT;

			case Command::QUIT:
				return BACKOUT;

			case Command::EXPLAIN:
			{
				// EXPLAIN <query>: the detailed plan, nothing executed
				const bool savePlanOnly = planOnly, savePlan = plan, saveExplain = explainPlan;
				const bool saveSqlda = sqldaDisplay;
				explainCommand = planOnly = plan = explainPlan = true;
				sqldaDisplay = false;
				processStatement(command.arg);
				explainCommand = false;
				planOnly = savePlanOnly;
				plan = savePlan;
				explainPlan = saveExplain;
				sqldaDisplay = saveSqlda;
				break;
			}

			case Command::INPUT:
				ret = newInput(command.arg);
				break;

			case Command::OUTPUT:
				ret = newOutput(command.arg);
				break;

			case Command::SHELL:
				ret = shell(command.arg);
				break;

			case Command::SHOW:
				ret = showCommand(command);
				break;

			case Command::HELP:
				ret = help(command);
				break;

			case Command::BLOB:
				ret = blobEdit(command);
				break;

			case Command::EDIT:
				ret = edit(command);
				break;

			case Command::UNSUPPORTED:
				errLine(std::string{"fbq: "} + command.what + " is not implemented");
				ret = FAIL;
				break;

			case Command::SET:
				ret = printSettings();
				break;

			case Command::SET_AUTODDL:
				ret = setFlag(command, autoDdl);
				break;

			case Command::SET_AUTOTERM:
				ret = setFlag(command, autoTerm);

				if (autoTerm)
					term = ";";
				break;

			case Command::SET_BAIL:
				ret = setFlag(command, bail);
				break;

			case Command::SET_BLOBDISPLAY:
				if (command.arg.empty() || command.arg == "OFF")
					blobDisplay = -1;
				else if (command.arg == "ALL")
					blobDisplay = -2;
				else
					blobDisplay = std::atoi(command.arg.c_str());
				break;

			case Command::SET_COUNT:
				ret = setFlag(command, count);
				break;

			case Command::SET_ECHO:
				ret = setFlag(command, echo);

				if (!echo)
					prompt.clear();
				break;

			case Command::SET_EXPLAIN:
				ret = setFlag(command, explainPlan);

				if (explainPlan)
					plan = true;
				break;

			case Command::SET_HEADING:
				ret = setFlag(command, heading);
				break;

			case Command::SET_KEEP_TRAN_PARAMS:
			{
				const bool old = keepTranParams;
				ret = setFlag(command, keepTranParams);

				if (ret != ERR && old != keepTranParams)
					tranParams = keepTranParams ? "SET TRANSACTION" : "";
				break;
			}

			case Command::SET_LIST:
				ret = setFlag(command, list);
				break;

			case Command::SET_LOCAL_TIMEOUT:
			{
				const long value = std::strtol(command.arg.c_str(), nullptr, 10);

				if (value < 0)
					ret = ERR;
				else
					statementTimeout = static_cast<unsigned>(value);
				break;
			}

			case Command::SET_MAXROWS:
				ret = setMaxRows(command.arg.empty() ? "0" : command.arg);
				break;

			case Command::SET_NAMES:
				hasCharset = command.hasArg;
				charsetSchema = command.arg2;
				charset = command.arg;
				break;

			case Command::SET_PLAN:
				ret = setFlag(command, plan);

				if (planOnly && !plan)
					planOnly = false;
				break;

			case Command::SET_PLANONLY:
				ret = setFlag(command, planOnly);

				if (planOnly && !plan)
					plan = true;
				break;

			case Command::SET_SQL_DIALECT:
				ret = setDialect(command.arg, badDialect);
				break;

			case Command::SET_SQLDA_DISPLAY:
				ret = setFlag(command, sqldaDisplay);
				break;

			case Command::SET_STATS:
				ret = setFlag(command, stats);
				break;

			case Command::SET_PER_TABLE_STATS:
				ret = setFlag(command, perTableStats);
				break;

			case Command::SET_WIRE_STATS:
				ret = setFlag(command, wireStats);
				break;

			case Command::SET_EXEC_PATH_DISPLAY:
				ret = setExecPathDisplay(command);
				break;

			case Command::SET_TERM:
				ret = setTerm(command);
				break;

			case Command::SET_TIME:
				ret = setFlag(command, timeDisplay);
				break;

			case Command::SET_TRANSACTION:
				ret = newTransaction(command.arg);
				break;

			case Command::SET_WARNINGS:
				ret = setFlag(command, warnings);
				break;

			case Command::SET_WIDTH:
				ret = setWidth(command);
				break;
		}

		// a transaction started for the command ends with it
		if (feTransaction)
			commit(feTransaction);

		if (ret == ERR)
			errLine("Command error: " + (badDialect.empty() ? text : badDialect));

		return ret;
	}

	Session::State Session::setDialect(const std::string& arg, std::string& badDialect)
	{
		const unsigned old = sqlDialect;
		const int requested = std::atoi(arg.c_str());

		if (!requested || requested < 1 || requested > 3)
		{
			badDialect = "invalid SQL dialect " + arg;
			return ERR;
		}

		sqlDialect = static_cast<unsigned>(requested);

		if (majorOds)
		{
			bool warn = false;

			if (majorOds < 10)
			{
				if (sqlDialect > 1)
				{
					if (dialectSpoken)
					{
						outf("ERROR: Database SQL dialect %u database does not accept Client SQL dialect %s setting. "
							 "Client SQL dialect still remains %u\n",
							dialectSpoken, arg.c_str(), old);
					}
					else
					{
						outf("ERROR: Pre IB V6 database only speaks Database SQL dialect 1 and does not accept "
							 "Client SQL dialect %s setting. Client SQL dialect still remains 1.\n",
							arg.c_str());
					}

					sqlDialect = old;
				}
			}
			else
			{
				if (dialectSpoken == 1 && sqlDialect > 1)
					warn = true;
				else if (dialectSpoken == 3 && (sqlDialect == 1 || sqlDialect == 2))
					warn = true;

				// isql sets its merge flag here, but the error stream only
				// follows it at the next OUTPUT command
				if (warn)
					mergeStderr = true;

				if (warn && warnings)
				{
					outf("WARNING: Client SQL dialect has been set to %u when connecting to Database SQL dialect %u "
						 "database.\n",
						sqlDialect, dialectSpoken);
				}
			}
		}

		return SKIP;
	}

	Session::State Session::setTerm(const Command& command)
	{
		const std::string newTerm = command.arg.empty() ? ";" : command.arg;

		for (const char forbidden : {'\n', '-', '*', '/', '\'', '"'})
		{
			if (newTerm.find(forbidden) != std::string::npos)
			{
				out("Invalid characters for SET TERMINATOR are <ENTER>, -, *, /, SINGLE_QUOTE, DOUBLE_QUOTE\n");
				return ERR;
			}
		}

		autoTerm = false;
		term = newTerm.substr(0, MAX_TERM);
		return SKIP;
	}

	Session::State Session::setMaxRows(const std::string& arg)
	{
		char* end;
		errno = 0;
		const long value = std::strtol(arg.c_str(), &end, 10);

		if (end == arg.c_str())
		{
			errLine("Unable to convert " + arg + " to a number for MAXROWS option");
			return ERR;
		}

		if (errno == ERANGE)
		{
			errLine("Value " + arg + " for MAXROWS is out of range. Max value is 2147483647");
			return ERR;
		}
		else if (errno)
		{
			errLine("Unable to convert " + arg + " to a number for MAXROWS option");
			return ERR;
		}

		if (value < 0)
		{
			errLine("The value (" + arg + ") for MAXROWS must be zero or greater");
			return ERR;
		}

		maxRows = static_cast<unsigned long>(value);
		return SKIP;
	}

	Session::State Session::setWidth(const Command& command)
	{
		if (command.arg.empty() || command.arg.size() > 252)
			return ERR;

		const auto found = std::find_if(
			widths.begin(), widths.end(), [&](const auto& item) { return item.first == command.arg; });

		// Without a width the entry goes away.
		if (command.arg2.empty())
		{
			if (found != widths.end())
				widths.erase(found);

			return SKIP;
		}

		const int size = std::atoi(command.arg2.c_str());

		if (size <= 0)
			return ERR;

		if (found != widths.end())
			found->second = static_cast<unsigned>(size);
		else
			widths.emplace_back(command.arg, static_cast<unsigned>(size));

		return SKIP;
	}

	std::string Session::charsetName() const
	{
		auto name = nameToString(charsetSchema);

		if (!charset.empty())
		{
			if (!name.empty())
				name += ".";

			name += nameToString(charset);
		}

		return name;
	}

	Session::State Session::printSettings()
	{
		const auto flag = [&](const char* name, bool value) { outf("%-25s%s\n", name, value ? "ON" : "OFF"); };

		flag("Print statistics:", stats);
		flag("Print per-table stats:", perTableStats);
		flag("Print wire stats:", wireStats);
		flag("Echo commands:", echo);
		flag("List format:", list);
		flag("Show Row Count:", count);
		outf("%-25s%lu\n", "Select maxrows limit:", maxRows);
		flag("Autocommit DDL:", autoDdl);
		flag("Access Plan:", plan);
		flag("Access Plan only:", planOnly);
		flag("Explain Access Plan:", explainPlan);

		outf("%-25s", "Display BLOB type:");

		if (blobDisplay == -2)
			out("ALL");
		else if (blobDisplay == -1)
			out("NONE");
		else
			outf("%d", blobDisplay);

		out("\n");

		if (hasCharset)
			outf("%-25s%s\n", "Set names:", charsetName().c_str());

		flag("Column headings:", heading);

		if (!widths.empty())
		{
			out("Column print widths:\n");

			for (const auto& [name, width] : widths)
				outf("        %s width: %u\n", name.c_str(), width);
		}

		flag("Auto Term:", autoTerm);
		outf("%-25s%s\n", "Terminator:", term.c_str());
		flag("Time:", timeDisplay);
		flag("Warnings:", warnings);
		flag("Bail on error:", bail);
		outf("%-25s%lu\n", "Local statement timeout:", static_cast<unsigned long>(statementTimeout));
		flag("Keep transaction params:", keepTranParams);

		if (keepTranParams)
			outf("    %s\n", tranParams.c_str());

		return SKIP;
	}

	Session::State Session::connectCommand(const Command& command)
	{
		std::optional<std::string> newPassword;
		const char* newUser = nullptr;
		const char* newRole = nullptr;
		int buffers = 0;
		const auto& args = command.args;

		// A parameter given more than once: the last one wins.  They may
		// come in any order, each with a value.
		for (std::size_t i = 1; i + 1 < args.size();)
		{
			const auto& clause = args[i].processed;

			if (clause == "CACHE")
			{
				char* end;
				const long value = std::strtol(args[i + 1].processed.c_str(), &end, 10);

				if (*end || value <= 0 || value >= INT_MAX)
					return ERR;

				buffers = static_cast<int>(value);
				i += 2;
			}
			else if (clause == "USER")
			{
				newUser = args[i + 1].raw.c_str();
				i += 2;
			}
			else if (clause == "PASSWORD")
			{
				newPassword = args[i + 1].text();
				i += 2;
			}
			else if (clause == "ROLE")
			{
				newRole = args[i + 1].raw.c_str();
				i += 2;
			}
			else if (!clause.empty())
				return ERR;
			else
				++i;
		}

		return newDatabase(
			args[0].text(), newUser, newPassword ? newPassword->c_str() : nullptr, buffers, newRole, true);
	}

	Session::State Session::newDatabase(const std::string& name, const char* newUser, const char* newPassword,
		int buffers, const char* newRole, bool startUserTrans)
	{
		if (name.empty())
			return ERR;

		const std::string saved = name;
		disconnect(false);
		dbName = saved;

		std::string localUser = newUser ? newUser : "";
		std::string localPassword = newPassword ? newPassword : "";
		std::string localRole = newRole ? newRole : "";

		// The command line's values apply where the command gave none.
		if (localRole.empty() && hasRole)
			localRole = role;

		if (localUser.empty() && hasUser)
			localUser = user;

		if (localPassword.empty() && hasPassword)
			localPassword = password;

		if (buffers == 0 && hasNumBuffers)
			buffers = numBuffers;

		fb::IXpbBuilder* dpb = lib.util->getXpbBuilder(&status, fb::IXpbBuilder::DPB, nullptr, 0);

		if (errmsg())
		{
			dbName.clear();
			return FAIL;
		}

		if (hasCharset)
			dpb->insertString(&status, isc_dpb_lc_ctype, charsetName().c_str());

		if (!localUser.empty())
			dpb->insertString(&status, isc_dpb_user_name, localUser.c_str());

		if (!localPassword.empty())
			dpb->insertString(&status, isc_dpb_password, localPassword.c_str());

		if (!localRole.empty())
		{
			dpb->insertInt(&status, isc_dpb_sql_dialect, static_cast<int>(sqlDialect));
			dpb->insertString(&status, isc_dpb_sql_role_name, localRole.c_str());
		}

		if (hasSearchPath && !searchPath.empty())
			dpb->insertString(&status, isc_dpb_search_path, searchPath.c_str());

		if (buffers > 0)
			dpb->insertInt(&status, isc_dpb_num_buffers, buffers);

		if (noDbTriggers)
			dpb->insertInt(&status, isc_dpb_no_db_triggers, 1);

		const unsigned dpbLength = dpb->getBufferLength(&status);
		const unsigned char* dpbBuffer = dpb->getBuffer(&status);

		fb::IProvider* provider = lib.master->getDispatcher();
		db = provider->attachDatabase(&status, dbName.c_str(), dpbLength, dpbBuffer);
		const bool attachFailed = errmsg();
		provider->release();
		dpb->dispose();

		if (attachFailed)
		{
			db = nullptr;
			dbName.clear();
			return FAIL;
		}

		charsetNamesLoaded = false;
		charsetNames.clear();
		getVersion(false);

		if (startUserTrans && !userTransaction)
		{
			startUserTransaction();

			if (ddlTransaction)
				commit(ddlTransaction);

			if (autoDdl)
				startDdlTransaction();
		}

		// Only an interactive login is told who it is.
		if (interactive && !printUser(dbName))
		{
			if (!localUser.empty())
			{
				if (!localRole.empty())
					outf("Database:  %s, User: %s, Role: %s\n", dbName.c_str(), localUser.c_str(), localRole.c_str());
				else
					outf("Database:  %s, User: %s\n", dbName.c_str(), localUser.c_str());
			}
			else if (!localRole.empty())
				outf("Database:  %s, Role:  %s\n", dbName.c_str(), localRole.c_str());
			else
				outf("Database:  %s\n", dbName.c_str());
		}

		statement = nullptr;
		return SKIP;
	}

	bool Session::printUser(const std::string& name)
	{
		const unsigned char items[] = {fb_info_username, fb_info_sqlrole};
		unsigned char buffer[1024] = {};
		std::string login, sqlRole;

		db->getInfo(&status, sizeof(items), items, sizeof(buffer), buffer);

		if (failed())
			return false;

		for (const unsigned char* p = buffer; p < buffer + sizeof(buffer) - 3;)
		{
			const unsigned char item = *p++;

			if (item != fb_info_username && item != fb_info_sqlrole)
				break;

			const unsigned length = vaxInteger(p, 2);
			const std::string value(reinterpret_cast<const char*>(p + 2), length);
			p += 2 + length;

			if (item == fb_info_username)
				login = value;
			else if (value != "NONE")
				sqlRole = value;
		}

		if (login.empty() && sqlRole.empty())
			return false;

		bool wasOut = !name.empty();

		if (wasOut)
			outf("Database: %s", name.c_str());

		if (!login.empty())
		{
			outf("%sUser: %s", wasOut ? ", " : "", login.c_str());
			wasOut = true;
		}

		if (!sqlRole.empty())
		{
			outf("%sRole: %s", wasOut ? ", " : "", sqlRole.c_str());
			wasOut = true;
		}

		if (wasOut)
			out("\n");

		return true;
	}

	void Session::disconnect(bool quietMode)
	{
		const bool originalQuiet = quiet;
		quiet = quietMode;

		// In a database: end its work before leaving.
		if (db && (userTransaction || ddlTransaction))
			endTransaction();

		if (statement)
		{
			statement->free(&status);

			if (!failed())
				statement = nullptr;
		}

		if (db)
		{
			db->detach(&status);

			if (!failed())
				db = nullptr;
		}

		quiet = originalQuiet;
		statement = nullptr;
		db = nullptr;
		dbName.clear();
		ddlTransaction = userTransaction = nullptr;
		dbDialect = 0;
		reReadDbOwner = true;
		tableNames.clear();
		dialectSpoken = 0;
	}

	bool Session::dbCheck()
	{
		if (!(db && !dbName.empty()))
		{
			if (!quiet)
				errLine("Use CONNECT or CREATE DATABASE to specify a database");

			return false;
		}

		return true;
	}

	// What the database is: ODS, dialect, connection character set.
	void Session::getVersion(bool calledByCreate)
	{
		const unsigned char items[] = {isc_info_ods_version, isc_info_ods_minor_version, isc_info_db_sql_dialect,
			frb_info_att_charset, static_cast<unsigned char>(versionInfo ? isc_info_firebird_version : isc_info_end),
			isc_info_end};
		unsigned char buffer[1024] = {};
		bool printWarning = false;

		dialectSpoken = 0;

		if (!db)
			return;

		db->getInfo(&status, sizeof(items), items, sizeof(buffer), buffer);

		if (errmsg())
			return;

		for (const unsigned char* p = buffer; p < buffer + sizeof(buffer) - 3;)
		{
			const unsigned char item = *p++;

			if (item == isc_info_end || item == isc_info_truncated)
				break;

			const unsigned length = vaxInteger(p, 2);
			const unsigned char* data = p + 2;
			p = data + length;

			if (p > buffer + sizeof(buffer))
				break;

			switch (item)
			{
				case isc_info_ods_version:
					majorOds = vaxInteger(data, length);
					break;

				case isc_info_ods_minor_version:
					minorOds = vaxInteger(data, length);
					break;

				case isc_info_db_sql_dialect:
					dialectSpoken = vaxInteger(data, length);

					if (majorOds < 10)
					{
						if (sqlDialect > 1 && warnings)
						{
							outf("\nWARNING: Pre IB V6 database only speaks SQL dialect 1 and does not accept Client "
								 "SQL dialect %u . Client SQL dialect is reset to 1.\n",
								sqlDialect);
						}
					}
					else
					{
						if (dialectSpoken == 1 && sqlDialect > 1)
							printWarning = true;
						else if (dialectSpoken == 3 && sqlDialect != 0 && sqlDialect < 3)
							printWarning = true;

						if (printWarning && warnings)
						{
							printWarning = false;
							outf("\nWARNING: This database speaks SQL dialect %u but Client SQL dialect was set to "
								 "%u .\n",
								dialectSpoken, sqlDialect);
						}
					}
					break;

				case isc_info_error:
					if (length && data[0] == isc_info_firebird_version)
						break;

					if ((sqlDialect && sqlDialect != 1 && warnings) || sqlDialect == 0)
					{
						if (sqlDialect)
							out("\n");

						outf("%s: Pre IB V6 server only speaks SQL dialect 1 and does not accept Client SQL dialect "
							 "%u . Client SQL dialect is reset to 1.\n",
							sqlDialect && calledByCreate ? "WARNING" : "ERROR", sqlDialect);
					}
					break;

				case isc_info_firebird_version:
					if (versionInfo && length)
					{
						out("Server version:\n");
						const unsigned char* q = data;
						const unsigned char* const limit = data + length;

						for (int times = *q++; times && q < limit; --times)
						{
							int l = *q++;

							if (l > limit - q)
								l = static_cast<int>(limit - q);

							outf("%.*s\n", l, reinterpret_cast<const char*>(q));
							q += l;
						}
					}
					break;

				case frb_info_att_charset:
					attCharset = vaxInteger(data, length);
					break;

				default:
					outf("Internal error: Unexpected isc_info_value %d\n", item);
					break;
			}
		}

		if (majorOds < 8)
		{
			errLine("Server version too old to support the isql command");
			return;
		}

		// A server that does not say which dialect it speaks speaks 1.
		if (dialectSpoken == 0)
			sqlDialect = 1;
		else if (majorOds < 10)
			sqlDialect = dialectSpoken;
		else if (sqlDialect == 0)
			sqlDialect = dialectSpoken;

		dbDialect = dialectSpoken > 0 ? dialectSpoken : 1;

		if (execPathDisplay)
			execSetDebugCommand();
	}

	Session::State Session::createDatabase(const Command& command)
	{
		State ret = SKIP;
		const auto& args = command.args;

		disconnect(false);

		for (const bool withRole : {true, false})
		{
			std::string text = "create database " + args[0].raw;

			// What the command line gave goes into the statement.
			if (hasUser)
				text += " USER " + user;

			if (hasPassword)
				text += " PASSWORD '" + password + "'";

			if (hasRole && withRole)
				text += " ROLE " + role;

			if (hasCharset)
			{
				if (charsetSchema.empty())
					text += " SET NAMES '" + charset + "'";
				else
				{
					const auto quote = [](const std::string& name) {
						std::string quoted = "\"";

						for (const char c : name)
						{
							quoted += c;

							if (c == '"')
								quoted += c;
						}

						return quoted + "\"";
					};

					text += " SET NAMES '" + quote(charsetSchema) + "." + quote(charset) + "'";
				}
			}

			for (std::size_t i = 1; i < args.size(); ++i)
				text += " " + args[i].raw;

			const unsigned dialect = (sqlDialect == 0 || sqlDialect == 2) ? requestedDialect : sqlDialect;

			fb::IXpbBuilder* dpb = lib.util->getXpbBuilder(&status, fb::IXpbBuilder::DPB, nullptr, 0);

			if (hasSearchPath && !searchPath.empty())
				dpb->insertString(&status, isc_dpb_search_path, searchPath.c_str());

			const unsigned dpbLength = dpb->getBufferLength(&status);
			const unsigned char* dpbBuffer = dpb->getBuffer(&status);

			db = lib.util->executeCreateDatabase2(
				&status, static_cast<unsigned>(text.length()), text.c_str(), dialect, dpbLength, dpbBuffer, nullptr);
			dpb->dispose();

			// An old server does not know the ROLE clause.
			if (!db && withRole && status.getErrors()[1] == isc_dsql_error)
				continue;

			if (errmsg())
				ret = FAIL;

			break;
		}

		if (db)
		{
			dbName = args[0].text();
			charsetNamesLoaded = false;
			charsetNames.clear();
			getVersion(true);

			if (!userTransaction)
			{
				startUserTransaction();

				if (ddlTransaction)
					commit(ddlTransaction);

				if (autoDdl)
					startDdlTransaction();
			}
		}

		return ret;
	}

	Session::State Session::dropDatabase()
	{
		if (!(db && !dbName.empty()))
			return FAIL;

		db->dropDatabase(&status);

		if (errmsg())
			return FAIL;

		// The database is gone, and its handles with it.
		userTransaction = ddlTransaction = nullptr;
		statement = nullptr;
		dbDialect = 0;
		reReadDbOwner = true;
		tableNames.clear();
		dialectSpoken = 0;
		dbName.clear();
		db = nullptr;
		return SKIP;
	}

	Session::State Session::newInput(const std::string& file)
	{
		if (file.empty())
			return ERR;

		// A relative name is relative to the script that names it.
		std::string path = file;

		if (file[0] != '/' && !inputs.empty() && !inputs.back().isStdin)
			path = directoryOf(inputs.back().fileName) + file;

		const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);

		if (fd < 0)
		{
			errLine("Unable to open " + file);
			return FAIL;
		}

		Input input;
		input.reader = std::make_unique<LineReader>(fd, true);
		input.fileName = path;
		input.displayName = file;
		inputs.push_back(std::move(input));
		inputFile = true;
		return SKIP;
	}

	Session::State Session::newOutput(const std::string& file)
	{
		if (!file.empty())
		{
			std::FILE* fp = std::fopen(file.c_str(), "a");

			if (!fp)
			{
				errLine("Unable to open " + file);
				return FAIL;
			}

			// what isql left unflushed stays with its stream
			if (outChannel == stdoutChannel)
				pendingStdout += std::exchange(pendingOut, {});
			else if (!pendingOut.empty())
				writePending();

			flushOutput();
			outFile = std::make_unique<FileChannel>(fp, true);
			outChannel = outFile.get();

			if (mergeStderr)
				errChannel = outChannel;

			if (mergeDiagnostic)
				diagChannel = outChannel;
		}
		else if (outChannel != stdoutChannel)
		{
			// back to stdout
			if (!pendingOut.empty())
				writePending();

			outChannel = stdoutChannel;
			outFile.reset();
			pendingOut = std::exchange(pendingStdout, {});

			if (mergeStderr)
				errChannel = outChannel;

			if (mergeDiagnostic)
				diagChannel = outChannel;
		}

		return SKIP;
	}

	Session::State Session::shell(const std::string& command)
	{
		flushOutput();
		stderrChannel->flush();
		const int rc = std::system(command.empty() ? "$SHELL" : command.c_str());
		return rc ? FAIL : SKIP;
	}

	Session::State Session::showVersion()
	{
		class Callback final : public fb::IVersionCallbackImpl<Callback, fb::CheckStatusWrapper>
		{
		public:
			explicit Callback(Session& session)
				: session{session}
			{
			}

			void callback(fb::CheckStatusWrapper*, const char* text) override
			{
				session.out(text);
				session.out("\n");
			}

		private:
			Session& session;
		};

		outf("ISQL Version: %s\n", lib.version().c_str());
		out("Server version:\n");

		bool failedToGet = !db;

		if (db)
		{
			Callback callback{*this};
			lib.util->getFbVersion(&status, db, &callback);
			failedToGet = failed();
		}

		if (failedToGet)
			errLine("Cannot get server version without database connection");

		status.init();
		return SKIP;
	}

	bool Session::startTransaction(fb::ITransaction*& transaction, unsigned length, const unsigned char* tpb)
	{
		if (db && !transaction)
		{
			transaction = db->startTransaction(&status, length, tpb);

			if (errmsg())
				return false;
		}

		return db != nullptr;
	}

	// M__trans: the transaction of the user's statements.
	bool Session::startUserTransaction()
	{
		if (db && !userTransaction && keepTranParams)
		{
			userTransaction = db->execute(&status, nullptr, static_cast<unsigned>(tranParams.length()),
				tranParams.c_str(), sqlDialect, nullptr, nullptr, nullptr, nullptr);

			if (errmsg())
				return false;

			return db != nullptr;
		}

		return startTransaction(userTransaction, 0, nullptr);
	}

	// D__trans: DDL runs here under SET AUTODDL, and is committed at once.
	bool Session::startDdlTransaction()
	{
		return startTransaction(ddlTransaction, sizeof(DDL_TPB), DDL_TPB);
	}

	// fbTrans: started for a frontend command that reads metadata, committed
	// when the command is done.
	bool Session::frontendTransaction()
	{
		return startTransaction(feTransaction, 0, nullptr);
	}

	bool Session::commit(fb::ITransaction*& transaction)
	{
		transaction->commit(&status);

		if (errmsg())
		{
			transaction->rollback(&status);

			if (!failed())
				transaction = nullptr;

			return false;
		}

		transaction = nullptr;
		return true;
	}

	// Before leaving a database or starting SET TRANSACTION: an interactive
	// user is asked, a script's work is rolled back.
	Session::State Session::endTransaction()
	{
		State ret = CONT;

		if (userTransaction)
		{
			bool commitWork = false;

			if (interactive)
			{
				prompt = "Commit current transaction (y/n)?";
				const bool answered = readLine();
				column = -1;
				commitWork = answered && !currentLine.empty() && (currentLine[0] == 'y' || currentLine[0] == 'Y');
			}

			if (db && userTransaction)
			{
				errLine(commitWork ? "Committing." : "Rolling back work.");

				if (commitWork)
					userTransaction->commit(&status);
				else
					userTransaction->rollback(&status);

				if (errmsg())
					ret = FAIL;
				else
					userTransaction = nullptr;
			}
		}

		if (db && ddlTransaction)
		{
			ddlTransaction->commit(&status);

			if (errmsg())
				ret = FAIL;
			else
				ddlTransaction = nullptr;
		}

		return ret;
	}

	// SET TRANSACTION ...: the statement itself starts the user transaction.
	Session::State Session::newTransaction(const std::string& text)
	{
		if (!dbCheck())
			return FAIL;

		if (endTransaction() == FAIL)
			return FAIL;

		userTransaction = db->execute(&status, nullptr, 0, text.c_str(), sqlDialect, nullptr, nullptr, nullptr, nullptr);

		if (errmsg())
		{
			userTransaction = nullptr;
			return FAIL;
		}

		if (keepTranParams)
			tranParams = text;

		return SKIP;
	}
}  // namespace fbq
