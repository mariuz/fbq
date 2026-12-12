// BLOBDUMP, BLOBVIEW and EDIT: the commands that write a file and may hand
// it to an editor.
#include "session.h"

#include <cstdio>
#include <cstdlib>

#include <unistd.h>

namespace fbq
{
	namespace
	{
		// As the client library's gds__edit: $VISUAL, $EDITOR or vi.
		void editFile(const std::string& path)
		{
			const char* editor = std::getenv("VISUAL");

			if (!editor || !*editor)
				editor = std::getenv("EDITOR");

			if (!editor || !*editor)
				editor = "vi";

			const std::string command = std::string{editor} + " \"" + path + "\"";
			[[maybe_unused]] const int rc = std::system(command.c_str());
		}

		// A new empty file for the editor; its name, empty on failure.
		std::string tempFile(const char* prefix)
		{
			const char* dir = std::getenv("TMPDIR");
			std::string path = std::string{dir && *dir ? dir : "/tmp"} + "/" + prefix + "XXXXXX";
			const int fd = ::mkstemp(path.data());

			if (fd < 0)
				return {};

			::close(fd);
			return path;
		}
	}  // namespace

	// BLOBDUMP <id> <file>: the blob as it is, to the file.
	// BLOBVIEW <id>: the blob as text, in the editor.
	Session::State Session::blobEdit(const Command& command)
	{
		if (!dbCheck())
			return FAIL;

		unsigned high = 0, low = 0;
		std::sscanf(command.arg.c_str(), "%x:%x", &high, &low);

		if (high == 0 && low == 0)
			return ERR;

		ISC_QUAD id;
		id.gds_quad_high = static_cast<ISC_LONG>(high);
		id.gds_quad_low = low;

		if (!command.hasArg)
		{
			const std::string path = tempFile("fbq_blob_");

			if (path.empty())
			{
				errLine("Unable to open a temporary file");
				return ERR;
			}

			State ret = SKIP;
			lib.util->dumpBlob(&status, &id, db, userTransaction, path.c_str(), FB_TRUE);

			if (errmsg())
				ret = ERR;
			else
			{
				flushOutput();
				stderrChannel->flush();
				editFile(path);
			}

			::unlink(path.c_str());
			return ret;
		}

		if (command.arg2.empty())
			return ERR;

		lib.util->dumpBlob(&status, &id, db, userTransaction, command.arg2.c_str(), FB_FALSE);
		return errmsg() ? ERR : SKIP;
	}

	// EDIT <file>: the file in the editor, then read as INPUT <file> would.
	// EDIT: the same with the statements typed so far in this session.
	Session::State Session::edit(const Command& command)
	{
		std::string path = command.arg;

		if (path.empty())
		{
			if (historyFile.empty())
				historyFile = tempFile("fb_query_");

			std::FILE* file = historyFile.empty() ? nullptr : std::fopen(historyFile.c_str(), "w");

			if (!file)
			{
				errLine("Unable to open " + historyFile);
				return ERR;
			}

			for (const auto& statement : history)
			{
				std::fputs(statement.c_str(), file);
				std::fputc('\n', file);
			}

			std::fclose(file);
			path = historyFile;
		}
		else if (::access(path.c_str(), R_OK) != 0)
		{
			errLine("Unable to open " + path);
			return ERR;
		}

		flushOutput();
		stderrChannel->flush();
		editFile(path);

		if (newInput(path) != SKIP)
			return ERR;

		column = -1;
		return SKIP;
	}
}  // namespace fbq
