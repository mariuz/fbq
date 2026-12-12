// What only matters at a terminal: line editing with a history, and Ctrl-C
// that cancels the running statement instead of ending the program.
#include "session.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>

#ifdef FBQ_HAVE_READLINE
#include <readline/history.h>
#include <readline/readline.h>
#endif

namespace fbq
{
	namespace
	{
		// the session Ctrl-C talks to: the one of a run with a single session
		std::atomic<Session*> interruptTarget{nullptr};
	}  // namespace

	bool lineEditingAvailable()
	{
#ifdef FBQ_HAVE_READLINE
		return true;
#else
		return false;
#endif
	}

	// A line from the terminal, edited by the user.  False at end of input.
	bool readTerminalLine(const char* prompt, std::string& line)
	{
#ifdef FBQ_HAVE_READLINE
		char* const text = ::readline(prompt);

		if (!text)
			return false;

		line = text;

		if (*text)
			::add_history(text);

		std::free(text);
		return true;
#else
		(void) prompt;
		(void) line;
		return false;
#endif
	}

	// The client library catches SIGINT and asks whether it may shut down.
	// The answer is no: the running statement is cancelled, and the session
	// goes on (at a terminal) or ends with a rollback (reading a script), as
	// isql does.
	int Session::interruptCallback(const int reason, const int, void*)
	{
		if (reason != fb_shutrsn_signal)
			return 0;

		Session* const session = interruptTarget.load();

		if (!session)
			return 0;

		bool flag = true;

		if (fb::IAttachment* const attachment = session->db)
		{
			fb::IStatus* const raw = session->lib.master->getStatus();
			fb::CheckStatusWrapper status{raw};
			attachment->cancelOperation(&status, fb_cancel_raise);
			flag = !(status.getState() & fb::IStatus::STATE_ERRORS);
			raw->dispose();
		}

		if (flag)
		{
			if (session->interactive)
				session->interruptFlag = true;
			else
				session->abortFlag = true;
		}

		// not zero: do not proceed with the shutdown
		return 1;
	}

	void Session::catchInterrupt()
	{
		if (!lib.shutdownCallback)
			return;

		interruptTarget = this;
		ISC_STATUS_ARRAY vector = {};
		lib.shutdownCallback(vector, &Session::interruptCallback, fb_shut_confirmation, nullptr);
	}

	void Session::releaseInterrupt()
	{
		Session* expected = this;
		interruptTarget.compare_exchange_strong(expected, nullptr);
	}
}  // namespace fbq
