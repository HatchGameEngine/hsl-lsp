#include <LanguageServer/EngineAPI.h>
#include <LanguageServer/Server.h>
#include <Main.h>

#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

extern const unsigned char HSL_API[];
extern const size_t HSL_API_SIZE;

static std::mutex Lock;
static std::condition_variable Arrived;
static std::deque<std::string> Messages;
static bool Ended = false;

static bool ReadServerMessage(std::string& out) {
	size_t length = 0;
	for (std::string line;;) {
		const int character = getchar();
		if (character == EOF) {
			return false;
		}
		if (character != '\n') {
			line += (char)character;
			continue;
		}
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		if (line.empty()) {
			break;
		}
		for (char& letter : line) {
			if (letter >= 'A' && letter <= 'Z') {
				letter |= 32;
			}
		}
		if (line.compare(0, 15, "content-length:") == 0) {
			length = strtoul(line.c_str() + 15, nullptr, 10);
		}
		line.clear();
	}
	if (length > (256u << 20)) {
		return false;
	}
	out.resize(length);
	return fread(out.data(), 1, length, stdin) == length;
}
static void ReadMessages() {
	for (;;) {
		std::string message;
		const bool more = ReadServerMessage(message);
		std::lock_guard<std::mutex> guard(Lock);
		if (more) {
			Messages.push_back(std::move(message));
		}
		else {
			Ended = true;
		}
		Arrived.notify_one();
		if (!more) {
			return;
		}
	}
}
static void SendToEditor(const std::string& message) {
	printf("Content-Length: %zu\r\n\r\n", message.size());
	fwrite(message.data(), 1, message.size(), stdout);
	fflush(stdout);
}

int main(int argc, char* argv[]) {
	if (argc == 4 && strcmp(argv[1], "--make-api") == 0) {
		try {
			const lsp::EngineAPI api = lsp::ReadEngine(argv[2]);
			FILE* file = fopen(argv[3], "wb");
			if (!file || fwrite(api.Text.data(), 1, api.Text.size(), file) != api.Text.size() || fclose(file) != 0) {
				fprintf(stderr, "Couldn't write %s\n", argv[3]);
				return 1;
			}
			fprintf(stderr, "%d API items and %d constants\n", api.ItemCount, api.ConstantCount);
			return 0;
		}
		catch (const std::exception& error) {
			fprintf(stderr, "%s\n", error.what());
			return 1;
		}
	}
	if (argc > 1 && strcmp(argv[1], "--stdio") != 0) {
		fprintf(stderr,
			"hsl-lsp: a language server for the Hatch Scripting Language.\n\n"
			"  hsl-lsp --make-api <HatchGameEngine folder> <file>   Write the API data for that version of the engine\n");
		return 1;
	}
#ifdef _WIN32
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
#endif
	hsl::InitSubsystems();
	int result;
	{
		lsp::Server server(std::string((const char*)HSL_API, HSL_API_SIZE), SendToEditor);
		std::thread(ReadMessages).detach();
		bool busy = true;
		while (!server.HasExited()) {
			std::string message;
			{
				std::unique_lock<std::mutex> guard(Lock);
				if (!busy) {
					Arrived.wait(guard, [] {
						return Ended || !Messages.empty();
					});
				}
				if (Messages.empty() && Ended) {
					break;
				}
				if (!Messages.empty()) {
					message = std::move(Messages.front());
					Messages.pop_front();
				}
			}
			if (message.empty()) {
				busy = server.DoWork();
			}
			else {
				server.Receive(message);
				busy = true;
			}
		}
		result = server.GetExitCode();
	}
	fflush(stdout);
	_Exit(result); // The other thread is still waiting for the editor
}
