// fbq - an isql-compatible script runner for Firebird, on fb-cpp.
//
//   fbq [isql options] [<database>]            one script, like isql
//   fbq -j N [isql options] -i a.sql -i b.sql  several scripts, N at a time
//   fbq --cells [options] <database>           the cell protocol (cells.cpp)
#include "cells.h"
#include "session.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace fbq;

namespace
{
	enum Switch
	{
		SW_NONE,
		SW_EXTRACTALL,
		SW_AUTOTERM,
		SW_BAIL,
		SW_CACHE,
		SW_CHARSET,
		SW_DATABASE,
		SW_ECHO,
		SW_EXTRACT,
		SW_FETCHPASS,
		SW_INPUT,
		SW_MERGE,
		SW_MERGE2,
		SW_NOAUTOCOMMIT,
		SW_NODBTRIGGERS,
		SW_NOWARN,
		SW_OUTPUT,
		SW_PAGE,
		SW_PASSWORD,
		SW_QUIET,
		SW_ROLE,
		SW_ROLE2,
		SW_SEARCH_PATH,
		SW_SQLDIALECT,
		SW_TERM,
		SW_USER,
		SW_VERSION,
		SW_HELP
	};

	enum ArgKind
	{
		ARG_NONE,
		ARG_INTEGER,
		ARG_STRING
	};

	struct SwitchEntry
	{
		Switch id;
		const char* name;
		unsigned minLength;
		ArgKind arg;
	};

	// isql's switch table, in isql's order: a switch may be shortened down
	// to its minimum length, and the first entry it is a prefix of wins.
	const SwitchEntry SWITCHES[] = {
		{SW_EXTRACTALL, "ALL", 1, ARG_NONE},
		{SW_AUTOTERM, "AUTOTERM", 5, ARG_NONE},
		{SW_BAIL, "BAIL", 1, ARG_NONE},
		{SW_CACHE, "CACHE", 1, ARG_INTEGER},
		{SW_CHARSET, "CHARSET", 2, ARG_STRING},
		{SW_DATABASE, "DATABASE", 1, ARG_STRING},
		{SW_ECHO, "ECHO", 1, ARG_NONE},
		{SW_EXTRACT, "EXTRACT", 2, ARG_NONE},
		{SW_FETCHPASS, "FETCH_PASSWORD", 1, ARG_STRING},
		{SW_INPUT, "INPUT", 1, ARG_STRING},
		{SW_MERGE, "MERGE", 1, ARG_NONE},
		{SW_MERGE2, "M2", 2, ARG_NONE},
		{SW_NOAUTOCOMMIT, "NOAUTOCOMMIT", 1, ARG_NONE},
		{SW_NODBTRIGGERS, "NODBTRIGGERS", 3, ARG_NONE},
		{SW_NOWARN, "NOWARNINGS", 3, ARG_NONE},
		{SW_OUTPUT, "OUTPUT", 1, ARG_STRING},
		{SW_PAGE, "PAGELENGTH", 3, ARG_INTEGER},
		{SW_PASSWORD, "PASSWORD", 1, ARG_STRING},
		{SW_QUIET, "QUIET", 1, ARG_NONE},
		{SW_ROLE, "ROLE", 1, ARG_STRING},
		{SW_ROLE2, "R2", 2, ARG_STRING},
		{SW_SEARCH_PATH, "SEARCH_PATH", 2, ARG_STRING},
		{SW_SQLDIALECT, "SQLDIALECT", 1, ARG_INTEGER},
		{SW_SQLDIALECT, "SQL_DIALECT", 1, ARG_INTEGER},
		{SW_TERM, "TERMINATOR", 1, ARG_STRING},
		{SW_USER, "USER", 1, ARG_STRING},
		{SW_EXTRACT, "X", 1, ARG_NONE},
		{SW_VERSION, "Z", 1, ARG_NONE},
		{SW_HELP, "?", 1, ARG_NONE},
	};

	const char* const USAGE =
		"usage:    fbq [options] [<database>]\n"
		"	-a(ll)                  extract metadata incl. legacy non-SQL tables\n"
		"	-autot(erm)             use auto statement terminator (set autoterm on)\n"
		"	-b(ail)                 bail on errors (set bail on)\n"
		"	-c(ache) <num>          number of cache buffers\n"
		"	-ch(arset) <charset>    connection charset (set names)\n"
		"	-d(atabase) <database>  database name to put in script creation\n"
		"	-e(cho)                 echo commands (set echo on)\n"
		"	-ex(tract)              extract metadata\n"
		"	-f(etch_password)       fetch password from file\n"
		"	-i(nput) <file>         input file (set input); may be repeated\n"
		"	-m(erge)                merge standard error\n"
		"	-m2                     merge diagnostic\n"
		"	-n(oautocommit)         no autocommit DDL (set autoddl off)\n"
		"	-nod(btriggers)         do not run database triggers\n"
		"	-now(arnings)           do not show warnings\n"
		"	-o(utput) <file>        output file (set output)\n"
		"	-pag(elength) <size>    page length\n"
		"	-p(assword) <password>  connection password\n"
		"	-q(uiet)                do not show the message \"Use CONNECT...\"\n"
		"	-r(ole) <role>          role name\n"
		"	-r2 <role>              role (uses quoted identifier)\n"
		"	-(se)arch_path <path>   set schema search path\n"
		"	-s(qldialect) <dialect> SQL dialect (set sql dialect)\n"
		"	-t(erminator) <term>    command terminator (set term)\n"
		"	-u(ser) <user>          user name\n"
		"	-x                      extract metadata\n"
		"	-z                      show program and server version\n"
		"fbq only:\n"
		"	-j <n>                  run the input files <n> at a time, one attachment each\n"
		"	-- <file>...            more input files\n"
		"	--out-ext <ext>         with several input files: stdout of <file> goes to <file><ext>\n"
		"	--client <library>      client library to load (default fbclient)\n"
		"	--cells ...             the cell protocol; see fbq --cells -h\n";

	struct Run
	{
		IsqlOptions options;
		std::vector<std::string> scripts;
		unsigned jobs = 0;  // 0: -j not given
		std::string outExt;
		std::string client = "fbclient";

		enum
		{
			NO_EXTRACT,
			EXTRACT_SQL,
			EXTRACT_ALL
		} extract = NO_EXTRACT;
		std::string targetDb;
	};

	std::string upper(std::string text)
	{
		std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return std::toupper(c); });
		return text;
	}

	const SwitchEntry* findSwitch(const std::string& arg)
	{
		const auto name = upper(arg.substr(1));

		if (name.empty())
			return nullptr;

		for (const auto& entry : SWITCHES)
		{
			if (name.length() >= entry.minLength && std::string_view{entry.name}.substr(0, name.length()) == name)
				return &entry;
		}

		return nullptr;
	}

	// -ch: [schema.]name, each part quoted or folded to upper case.
	void parseCharset(const std::string& text, std::string& schema, std::string& name)
	{
		std::vector<std::string> parts(1);
		bool quoted = false, valid = true;

		for (std::size_t i = 0; i < text.size(); ++i)
		{
			const char c = text[i];

			if (quoted)
			{
				if (c == '"')
				{
					if (i + 1 < text.size() && text[i + 1] == '"')
						parts.back() += text[++i];
					else
						quoted = false;
				}
				else
					parts.back() += c;
			}
			else if (c == '"' && parts.back().empty())
				quoted = true;
			else if (c == '.')
				parts.emplace_back();
			else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$')
				parts.back() += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
			else
				valid = false;
		}

		if (!valid || quoted || parts.size() > 2 || parts.back().empty())
		{
			// isql's fallback, for aliases such as utf-8
			schema.clear();
			name = upper(text);
			return;
		}

		name = parts.back();
		schema = parts.size() == 2 ? parts.front() : std::string{};
	}

	bool fetchPassword(const std::string& file, std::string& password)
	{
		std::FILE* fp = file == "stdin" ? stdin : std::fopen(file.c_str(), "r");

		if (!fp)
		{
			std::fprintf(stderr, "could not open password file %s, errno %d\n", file.c_str(), errno);
			return false;
		}

		char line[256] = "";
		const bool ok = std::fgets(line, sizeof(line), fp) != nullptr;

		if (fp != stdin)
			std::fclose(fp);

		if (!ok)
		{
			std::fprintf(stderr, "could not read password file %s, errno %d\n", file.c_str(), errno);
			return false;
		}

		password = line;

		while (!password.empty() && (password.back() == '\n' || password.back() == '\r'))
			password.pop_back();

		if (password.empty())
		{
			std::fprintf(stderr, "empty password file %s\n", file.c_str());
			return false;
		}

		return true;
	}

	// The command line, as isql reads it.  False: print the usage, exit 1.
	bool parseArguments(int argc, char** argv, Run& run)
	{
		auto& o = run.options;
		bool used[SW_HELP + 1] = {};

		for (int i = 1; i < argc; ++i)
		{
			const std::string arg = argv[i];

			// fbq's own
			if (arg == "--")
			{
				for (++i; i < argc; ++i)
					run.scripts.emplace_back(argv[i]);

				break;
			}

			if (arg == "--out-ext" || arg == "--client" || arg == "-j" || arg == "-J")
			{
				if (i + 1 >= argc || !*argv[i + 1])
				{
					std::fprintf(stderr, "missing argument for switch \"%s\"\n", arg.c_str());
					return false;
				}

				const std::string value = argv[++i];

				if (arg == "--out-ext")
					run.outExt = value;
				else if (arg == "--client")
					run.client = value;
				else
				{
					char* end;
					const long jobs = std::strtol(value.c_str(), &end, 10);

					if (*end || jobs < 1 || jobs > 1024)
					{
						std::fprintf(stderr, "value \"%s\" for switch \"%s\" is out of range\n", value.c_str(),
							arg.c_str());
						return false;
					}

					run.jobs = static_cast<unsigned>(jobs);
				}

				continue;
			}

			if (arg.empty() || arg[0] != '-')
			{
				if (!o.database.empty())
				{
					std::fprintf(stderr, "more than one database name: \"%s\", \"%s\"\n", o.database.c_str(),
						arg.c_str());
					return false;
				}

				o.database = arg;
				continue;
			}

			const SwitchEntry* const entry = findSwitch(arg);

			if (!entry)
			{
				std::fprintf(stderr, "Unknown switch: %s\n", arg.c_str());
				return false;
			}

			// -i may be repeated: that is how several scripts are given
			if (used[entry->id] && entry->id != SW_INPUT)
			{
				std::fprintf(stderr, "switch \"%s\" or its equivalent used more than once\n", arg.c_str());
				return false;
			}

			used[entry->id] = true;

			std::string value;
			int number = 0;

			if (entry->arg != ARG_NONE)
			{
				if (++i >= argc || !*argv[i])
				{
					std::fprintf(stderr, "missing argument for switch \"%s\"\n", arg.c_str());
					return false;
				}

				value = argv[i];

				if (entry->arg == ARG_INTEGER)
				{
					char* end;
					const long parsed = std::strtol(value.c_str(), &end, 10);

					if (*end)
					{
						std::fprintf(stderr, "argument \"%s\" for switch \"%s\" is not an integer\n", value.c_str(),
							arg.c_str());
						return false;
					}

					if (parsed < INT_MIN || parsed > INT_MAX)
					{
						std::fprintf(stderr, "value \"%s\" for switch \"%s\" is out of range\n", value.c_str(),
							arg.c_str());
						return false;
					}

					number = static_cast<int>(parsed);
				}
			}

			switch (entry->id)
			{
				case SW_EXTRACT:
					run.extract = Run::EXTRACT_SQL;
					break;

				case SW_EXTRACTALL:
					run.extract = Run::EXTRACT_ALL;
					break;

				case SW_AUTOTERM:
					o.autoTerm = true;
					break;

				case SW_BAIL:
					o.bail = true;
					break;

				case SW_CACHE:
					if (number <= 0)
					{
						std::fprintf(stderr, "value \"%s\" for switch \"%s\" is out of range\n", value.c_str(),
							arg.c_str());
						return false;
					}

					o.numBuffers = number;
					o.hasNumBuffers = true;
					break;

				case SW_CHARSET:
					parseCharset(value, o.charsetSchema, o.charset);
					o.hasCharset = true;
					break;

				case SW_DATABASE:
					// the name for the CREATE DATABASE of an extract
					run.targetDb = value;
					break;

				case SW_ECHO:
					o.echo = true;
					break;

				case SW_FETCHPASS:
					if (!fetchPassword(value, o.password))
						return false;

					o.hasPassword = true;
					break;

				case SW_INPUT:
					run.scripts.push_back(value);
					break;

				case SW_MERGE:
					o.mergeStderr = true;
					break;

				case SW_MERGE2:
					o.mergeDiagnostic = true;
					break;

				case SW_NOAUTOCOMMIT:
					o.autoDdl = false;
					break;

				case SW_NODBTRIGGERS:
					o.noDbTriggers = true;
					break;

				case SW_NOWARN:
					o.warnings = false;
					break;

				case SW_OUTPUT:
					o.outputFile = value;
					break;

				case SW_PAGE:
					if (number < 0)
					{
						std::fprintf(stderr, "value \"%s\" for switch \"%s\" is out of range\n", value.c_str(),
							arg.c_str());
						return false;
					}

					// -pag 0 is SET HEADING OFF
					if (number == 0)
						o.heading = false;

					o.pageLength = number;
					break;

				case SW_PASSWORD:
					o.password = value;
					o.hasPassword = true;
					break;

				case SW_QUIET:
					o.quiet = true;
					break;

				case SW_ROLE:
					o.role = value;
					o.hasRole = true;
					break;

				case SW_ROLE2:
					o.role = "\"" + value + "\"";
					o.hasRole = true;
					break;

				case SW_SEARCH_PATH:
					o.searchPath = value;
					o.hasSearchPath = true;
					break;

				case SW_SQLDIALECT:
					if (number < 1 || number > 3)
						return false;

					o.sqlDialect = number;
					o.requestedDialect = number;

					// A client dialect of 2 still creates dialect 3 databases,
					// and (as in isql) merges stderr into stdout.
					if (number == 2)
					{
						o.mergeStderr = true;
						o.requestedDialect = 3;
					}
					break;

				case SW_TERM:
					o.autoTerm = false;
					o.term = value;
					break;

				case SW_USER:
					o.user = value;
					o.hasUser = true;
					break;

				case SW_VERSION:
					o.versionInfo = true;
					break;

				case SW_HELP:
				case SW_NONE:
					return false;
			}
		}

		return true;
	}

	void emit(const Capture& capture, std::FILE* outFile)
	{
		for (const auto& chunk : capture.chunks)
		{
			std::FILE* const target = chunk.error ? stderr : outFile;
			std::fwrite(chunk.text.data(), 1, chunk.text.size(), target);
			std::fflush(target);
		}
	}

	// Several scripts: each on its own attachment, `jobs` at a time.  What
	// a script prints is kept until every script before it has been
	// written, so the result does not depend on the scheduling.
	int runScripts(ClientLibrary& lib, const Run& run)
	{
		const std::size_t total = run.scripts.size();
		const unsigned jobs = std::max<unsigned>(1, std::min<std::size_t>(run.jobs ? run.jobs : 1, total));

		struct Result
		{
			Capture capture;
			int exitCode = 0;
			bool done = false;
		};

		std::vector<Result> results(total);
		std::atomic<std::size_t> next{0};
		std::mutex mutex;
		std::condition_variable finished;

		const auto worker = [&]() {
			for (std::size_t index; (index = next.fetch_add(1)) < total;)
			{
				auto& result = results[index];
				int exitCode = 1;

				{
					CaptureChannel outChannel{result.capture, false};
					CaptureChannel errChannel{result.capture, true};

					try
					{
						Session session{lib, run.options, outChannel, errChannel};

						if (session.openInput(run.scripts[index]))
							exitCode = session.run();
					}
					catch (const std::exception& e)
					{
						errChannel.write(std::string{"fbq: "} + e.what() + "\n");
					}
				}

				{
					std::lock_guard lock{mutex};
					result.exitCode = exitCode;
					result.done = true;
				}

				finished.notify_one();
			}
		};

		std::vector<std::thread> threads;

		for (unsigned i = 0; i < jobs; ++i)
			threads.emplace_back(worker);

		int exitCode = 0;

		for (std::size_t index = 0; index < total; ++index)
		{
			auto& result = results[index];

			{
				std::unique_lock lock{mutex};
				finished.wait(lock, [&]() { return result.done; });
			}

			std::FILE* outFile = stdout;

			if (!run.outExt.empty())
			{
				const auto name = run.scripts[index] + run.outExt;
				outFile = std::fopen(name.c_str(), "w");

				if (!outFile)
				{
					std::fprintf(stderr, "Unable to open %s\n", name.c_str());
					outFile = stdout;
					exitCode = 1;
				}
			}

			emit(result.capture, outFile);

			if (outFile != stdout)
				std::fclose(outFile);

			if (result.exitCode)
				exitCode = 1;

			result.capture.chunks.clear();
			result.capture.chunks.shrink_to_fit();
		}

		for (auto& thread : threads)
			thread.join();

		return exitCode;
	}
}  // namespace

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--cells") == 0)
		return cellsMain(argc - 2, argv + 2);

	Run run;

	if (!parseArguments(argc, argv, run))
	{
		std::fputs(USAGE, stderr);
		return 1;
	}

	try
	{
		ClientLibrary lib{run.client};

		if (run.extract != Run::NO_EXTRACT)
		{
			FileChannel outChannel{stdout};
			FileChannel errChannel{stderr};
			Session session{lib, run.options, outChannel, errChannel};
			return session.runExtract(run.extract == Run::EXTRACT_ALL, run.targetDb);
		}

		if (run.scripts.size() > 1 || (run.jobs && !run.scripts.empty()) || !run.outExt.empty())
		{
			if (run.scripts.empty())
			{
				std::fprintf(stderr, "fbq: --out-ext needs input files (-i <file>, or -- <file>...)\n");
				return 1;
			}

			if (!run.options.outputFile.empty())
			{
				std::fprintf(stderr, "fbq: -o cannot be used with several input files; see --out-ext\n");
				return 1;
			}

			return runScripts(lib, run);
		}

		FileChannel outChannel{stdout};
		FileChannel errChannel{stderr};
		Session session{lib, run.options, outChannel, errChannel};
		session.handleInterrupt = true;

		if (!run.scripts.empty() && !session.openInput(run.scripts.front()))
		{
			std::fputs(USAGE, stderr);
			return 1;
		}

		return session.run();
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "fbq: %s\n", e.what());
		return 1;
	}
}
