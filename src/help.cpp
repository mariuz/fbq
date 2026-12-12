// HELP and HELP SET: isql's own text, on standard output.
#include "session.h"

#include <utility>

namespace fbq
{
	namespace
	{
		const char* const HELP_TEXT =
			"Frontend commands:\n"
			"BLOBDUMP <blobid> <file>   -- dump BLOB to a file\n"
			"BLOBVIEW <blobid>          -- view BLOB in text editor\n"
			"EDIT     [<filename>]      -- edit SQL script file and execute\n"
			"EDIT                       -- edit current command buffer and execute\n"
			"EXPLAIN                    -- explain a query access plan\n"
			"HELP                       -- display this menu\n"
			"INput    <filename>        -- take input from the named SQL file\n"
			"OUTput   [<filename>]      -- write output to named file\n"
			"OUTput                     -- return output to stdout\n"
			"SET      <option>          -- (Use HELP SET for complete list)\n"
			"SHELL    <command>         -- execute Operating System command in sub-shell\n"
			"SHOW     <object> [<name>] -- display system information\n"
			"    <object> = CHECK, COLLATION, DATABASE, DOMAIN, EXCEPTION, FILTER, FUNCTION,\n"
			"               GENERATOR, GRANT, INDEX, PACKAGE, PROCEDURE, ROLE, SQL DIALECT,\n"
			"               SYSTEM, TABLE, TRIGGER, VERSION, USERS, VIEW, WIRE_STATISTICS\n"
			"EXIT                       -- exit and commit changes\n"
			"QUIT                       -- exit and roll back changes\n"
			"\n"
			"All commands may be abbreviated to letters in CAPitals\n";

		const char* const HELP_SET_TEXT =
			"Set commands:\n"
			"    SET                    -- display current SET options\n"
			"    SET AUTOddl            -- toggle autocommit of DDL statements\n"
			"    SET AUTOTERM           -- toggle auto statement terminator\n"
			"    SET BAIL               -- toggle bailing out on errors in non-interactive mode\n"
			"    SET BLOB [ALL|<n>]     -- display BLOBS of subtype <n> or ALL\n"
			"    SET BLOB               -- turn off BLOB display\n"
			"    SET COUNT              -- toggle count of selected rows on/off\n"
			"    SET MAXROWS [<n>]      -- limit select stmt to <n> rows, zero is no limit\n"
			"    SET ECHO               -- toggle command echo on/off\n"
			"    SET EXPLAIN            -- toggle display of query access plan in the explained form\n"
			"    SET HEADING            -- toggle display of query column titles\n"
			"    SET KEEP_TRAN_params   -- toggle to keep or not to keep text of following successful SET "
			"TRANSACTION statement\n"
			"    SET LIST               -- toggle column or table display format\n"
			"    SET NAMES <csname>     -- set name of runtime character set\n"
			"    SET PER_TABle_stats    -- toggle display of detailed per-table statistics\n"
			"    SET PLAN               -- toggle display of query access plan\n"
			"    SET PLANONLY           -- toggle display of query plan without executing\n"
			"    SET SQL DIALECT <n>    -- set sql dialect to <n>\n"
			"    SET STATs              -- toggle display of performance statistics\n"
			"    SET TIME               -- toggle display of timestamp with DATE values\n"
			"    SET TERM <string>      -- change statement terminator string\n"
			"    SET WIDTH <col> [<n>]  -- set/unset print width to <n> for column <col>\n"
			"    SET WIRE_stats         -- toggle display of wire (network) statistics\n"
			"\n"
			"All commands may be abbreviated to letters in CAPitals\n";
	}  // namespace

	// isql writes the help to stdout even while OUTPUT names a file.
	Session::State Session::help(const Command& command)
	{
		if (outChannel != stdoutChannel)
		{
			outChannel->flush();

			if (!pendingStdout.empty())
				stdoutChannel->write(std::exchange(pendingStdout, {}));
		}
		else if (!pendingOut.empty())
			writePending();

		stdoutChannel->write(command.arg == "SET" ? HELP_SET_TEXT : HELP_TEXT);
		stdoutChannel->flush();
		return SKIP;
	}
}  // namespace fbq
