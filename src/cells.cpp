// fbq --cells : the cell protocol, a persistent statement runner.
//
// One process, one attachment, many cells.  A cell is read from stdin up to a
// line holding only the separator; its answer is written to stdout and closed
// by the same separator line, flushed.  A driving script therefore pays the
// process start, the attach and the authentication handshake ONCE, where
// `isql` per statement pays them every time.
//
// A cell is either ONE statement (no terminator needed) or a directive:
//   \commit  \rollback          end the current transaction
//   \autocommit on|off          commit after every statement (default on)
//   \reconnect                  a fresh attachment: session state is gone
//   \describe on|off            print each column's name and type first
//   \quit
#include "cells.h"

#include "fb-cpp/fb-cpp.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

using namespace fbcpp;

namespace
{
	struct Options
	{
		std::string database;
		std::string user = "SYSDBA";
		std::string password = "masterkey";
		std::string charset;
		std::string role;
		std::string separator = "\x1e";
		std::string nullText = "<null>";
		std::string columnSeparator = "|";
		std::string client = "fbclient";
	};

	const char* envOr(const char* name, const char* fallback)
	{
		const char* v = std::getenv(name);
		return v && *v ? v : fallback;
	}

	int usage()
	{
		std::fputs(
			"usage: fbq --cells [options] <database>\n"
			"  -u <user>      user name      (default $ISC_USER or SYSDBA)\n"
			"  -p <password>  password       (default $ISC_PASSWORD or masterkey)\n"
			"  -c <charset>   connection character set\n"
			"  -r <role>      role\n"
			"  -s <text>      cell separator line (default the ASCII RS byte, 0x1e)\n"
			"  -n <text>      how a NULL prints  (default <null>)\n"
			"  -d <text>      column separator   (default |)\n"
			"  -l <library>   client library     (default fbclient)\n"
			"Cells are read from stdin; see README.md.\n",
			stderr);
		return 2;
	}

	std::string format(const char* spec, double v)
	{
		char buffer[64];
		std::snprintf(buffer, sizeof(buffer), spec, v);
		return buffer;
	}

	std::string trim(const std::string& s)
	{
		const auto b = s.find_first_not_of(" \t\r\n");
		if (b == std::string::npos)
			return {};
		return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
	}

	class Session
	{
	public:
		explicit Session(const Options& options)
			: options{options},
			  client{options.client}
		{
			connect();
		}

		// One cell.  Returns false when the session should end.
		bool run(const std::string& text)
		{
			const auto cell = trim(text);

			try
			{
				if (cell.empty())
					;
				else if (cell[0] == '\\')
				{
					if (!directive(cell))
						return false;
				}
				else
					statement(cell);
			}
			catch (const std::exception& e)
			{
				// The statement failed: say so, and leave the transaction
				// as the server left it - under autocommit, rolled back.
				std::printf("ERR\n%s\n", e.what());

				if (autocommit)
					endTransaction(false);
			}

			return true;
		}

	private:
		void connect()
		{
			transaction.reset();
			attachment.reset();

			auto attachmentOptions = AttachmentOptions().setUserName(options.user).setPassword(options.password);

			if (!options.charset.empty())
				attachmentOptions.setConnectionCharSet(options.charset);

			if (!options.role.empty())
				attachmentOptions.setRole(options.role);

			attachment = std::make_unique<Attachment>(client, options.database, attachmentOptions);
		}

		Transaction& currentTransaction()
		{
			if (!transaction)
				transaction = std::make_unique<Transaction>(*attachment);

			return *transaction;
		}

		void endTransaction(bool commit)
		{
			if (!transaction)
				return;

			auto ending = std::move(transaction);

			try
			{
				if (commit)
					ending->commit();
				else
					ending->rollback();
			}
			catch (const std::exception& e)
			{
				std::printf("ERR\n%s\n", e.what());
			}
		}

		bool directive(const std::string& cell)
		{
			const auto space = cell.find_first_of(" \t");
			const auto name = cell.substr(1, space == std::string::npos ? space : space - 1);
			const auto arg = space == std::string::npos ? std::string{} : trim(cell.substr(space));
			const auto flag = [&](bool& target) {
				if (arg == "on")
					target = true;
				else if (arg == "off")
					target = false;
				else
					std::printf("ERR\n\\%s takes on or off\n", name.c_str());
			};

			if (name == "commit")
				endTransaction(true);
			else if (name == "rollback")
				endTransaction(false);
			else if (name == "autocommit")
				flag(autocommit);
			else if (name == "describe")
				flag(describe);
			else if (name == "reconnect")
				connect();
			else if (name == "quit")
				return false;
			else
				std::printf("ERR\nunknown directive \\%s\n", name.c_str());

			return true;
		}

		void statement(const std::string& sql)
		{
			auto& tra = currentTransaction();

			{
				Statement stmt{*attachment, tra, sql};
				const auto& columns = stmt.getOutputDescriptors();

				if (describe && !columns.empty())
				{
					for (std::size_t i = 0; i < columns.size(); ++i)
					{
						const auto& c = columns[i];
						std::printf("%s%s:%u:%d:%u", i ? options.columnSeparator.c_str() : "# ", c.alias.c_str(),
							static_cast<unsigned>(c.originalType), c.scale, c.length);
					}

					std::fputc('\n', stdout);
				}

				if (stmt.execute(tra) && !columns.empty())
				{
					do
					{
						for (unsigned i = 0; i < columns.size(); ++i)
						{
							if (i)
								std::fputs(options.columnSeparator.c_str(), stdout);

							std::optional<std::string> value;

							try
							{
								// An approximate value prints with every digit that
								// distinguishes it (the shortest text is not needed,
								// the same text for the same bits is).
								if (columns[i].adjustedType == DescriptorAdjustedType::DOUBLE)
								{
									if (const auto v = stmt.getDouble(i))
										value = format("%.17g", *v);
								}
								else if (columns[i].adjustedType == DescriptorAdjustedType::FLOAT)
								{
									if (const auto v = stmt.getFloat(i))
										value = format("%.9g", static_cast<double>(*v));
								}
								else
									value = stmt.getString(i);
							}
							catch (const std::exception&)
							{
								// a type fb-cpp does not render as text (a BLOB id)
								value = stmt.isNull(i) ? std::optional<std::string>{} : std::optional<std::string>{"<?>"};
							}

							std::fputs(value ? value->c_str() : options.nullText.c_str(), stdout);
						}

						std::fputc('\n', stdout);
					} while (stmt.fetchNext());
				}
			}

			if (autocommit)
				endTransaction(true);
		}

		const Options& options;
		Client client;
		std::unique_ptr<Attachment> attachment;
		std::unique_ptr<Transaction> transaction;
		bool autocommit = true;
		bool describe = false;
	};
}  // namespace

int fbq::cellsMain(int argc, char** argv)
{
	Options options;
	options.user = envOr("ISC_USER", "SYSDBA");
	options.password = envOr("ISC_PASSWORD", "masterkey");

	for (int i = 0; i < argc; ++i)
	{
		const std::string arg = argv[i];
		const auto value = [&]() -> std::string {
			if (i + 1 >= argc)
			{
				std::exit(usage());
			}
			return argv[++i];
		};

		if (arg == "-u")
			options.user = value();
		else if (arg == "-p")
			options.password = value();
		else if (arg == "-c")
			options.charset = value();
		else if (arg == "-r")
			options.role = value();
		else if (arg == "-s")
			options.separator = value();
		else if (arg == "-n")
			options.nullText = value();
		else if (arg == "-d")
			options.columnSeparator = value();
		else if (arg == "-l")
			options.client = value();
		else if (!arg.empty() && arg[0] == '-')
			return usage();
		else
			options.database = arg;
	}

	if (options.database.empty())
		return usage();

	try
	{
		Session session{options};
		std::string cell, line;

		while (std::getline(std::cin, line))
		{
			if (line != options.separator)
			{
				cell += line;
				cell += '\n';
				continue;
			}

			const bool more = session.run(cell);
			cell.clear();
			std::printf("%s\n", options.separator.c_str());
			std::fflush(stdout);

			if (!more)
				break;
		}
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "fbq: %s\n", e.what());
		return 1;
	}

	return 0;
}
