// Where the text goes.
//
// isql flushes after every printf.  fbq keeps what it writes in memory and
// hands it over in large pieces; the only thing a reader can observe is the
// ORDER of stdout and stderr text when both end up in the same place, so a
// write to stderr first flushes what stdout still holds.
#ifndef FBQ_OUTPUT_H
#define FBQ_OUTPUT_H

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace fbq
{
	class Channel
	{
	public:
		virtual ~Channel() = default;
		virtual void write(std::string_view text) = 0;

		virtual void flush()
		{
		}
	};

	// A stdio stream, buffered here.
	class FileChannel final : public Channel
	{
	public:
		explicit FileChannel(std::FILE* file, bool owned = false)
			: file{file},
			  owned{owned}
		{
		}

		FileChannel(const FileChannel&) = delete;
		FileChannel& operator=(const FileChannel&) = delete;

		~FileChannel() override
		{
			flush();

			if (owned)
				std::fclose(file);
		}

		void write(std::string_view text) override
		{
			buffer.append(text);

			if (buffer.size() >= LIMIT)
				flush();
		}

		void flush() override
		{
			if (!buffer.empty())
			{
				std::fwrite(buffer.data(), 1, buffer.size(), file);
				buffer.clear();
			}

			std::fflush(file);
		}

	private:
		static constexpr std::size_t LIMIT = 256 * 1024;

		std::FILE* file;
		bool owned;
		std::string buffer;
	};

	// What one script of a parallel run wrote, in order, with the stream
	// each piece was meant for.
	struct Capture
	{
		struct Chunk
		{
			bool error;
			std::string text;
		};

		std::vector<Chunk> chunks;
	};

	class CaptureChannel final : public Channel
	{
	public:
		CaptureChannel(Capture& capture, bool error)
			: capture{capture},
			  error{error}
		{
		}

		void write(std::string_view text) override
		{
			if (capture.chunks.empty() || capture.chunks.back().error != error)
				capture.chunks.push_back({error, {}});

			capture.chunks.back().text.append(text);
		}

	private:
		Capture& capture;
		bool error;
	};
}  // namespace fbq

#endif
