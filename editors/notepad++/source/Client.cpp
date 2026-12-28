#include "Client.h"
#include <memory>

static bool ReadBytes(HANDLE pipe, char* buffer, size_t size) {
	while (size) {
		DWORD got = 0;
		if (!ReadFile(pipe, buffer, (DWORD)std::min<size_t>(size, 1 << 20), &got, nullptr) || !got) {
			return false;
		}

		buffer += got;
		size -= got;
	}

	return true;
}
static bool ReadServerMessage(HANDLE pipe, std::string& out) {
	size_t length = 0;
	for (std::string line;;) {
		char character;
		if (!ReadBytes(pipe, &character, 1)) {
			return false;
		}

		if (character != '\n') {
			line += character;
			continue;
		}

		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}

		if (line.empty()) {
			break;
		}

		if (_strnicmp(line.c_str(), "Content-Length:", 15) == 0) {
			length = strtoul(line.c_str() + 15, nullptr, 10);
		}

		line.clear();
	}

	if (length > 256u << 20) {
		return false;
	}

	out.resize(length);
	return ReadBytes(pipe, out.data(), length);
}
static void CloseAndClear(HANDLE& handle) {
	if (handle) {
		CloseHandle(handle);
	}

	handle = nullptr;
}

bool Client::Start(const std::wstring& program, Json settings, HWND window, UINT message) {
	Stop();
	SECURITY_ATTRIBUTES inherit = {sizeof inherit, nullptr, TRUE};
	HANDLE theirInput = nullptr;
	HANDLE theirOutput = nullptr;

	if (!CreatePipe(&theirInput, &Input, &inherit, 1 << 16) || !CreatePipe(&Output, &theirOutput, &inherit, 1 << 16)) {
		CloseAndClear(theirInput);
		Stop();
		return false;
	}

	SetHandleInformation(Input, HANDLE_FLAG_INHERIT, 0);
	SetHandleInformation(Output, HANDLE_FLAG_INHERIT, 0);

	// The server should only inherit these two handles
	HANDLE theirs[] = {theirInput, theirOutput};
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
	std::vector<char> memory(size);
	STARTUPINFOEXW info = {};
	info.StartupInfo.cb = sizeof info;
	info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	info.StartupInfo.hStdInput = theirInput;
	info.StartupInfo.hStdOutput = theirOutput;
	info.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)memory.data();
	InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size);
	UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, theirs, sizeof theirs, nullptr, nullptr);
	std::wstring command = L"\"" + program + L"\"";
	std::wstring folder = program.substr(0, program.rfind(L'\\'));
	PROCESS_INFORMATION started = {};
	BOOL success = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE,
		CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, folder.c_str(), &info.StartupInfo, &started);
	DeleteProcThreadAttributeList(info.lpAttributeList);
	CloseAndClear(theirInput);
	CloseAndClear(theirOutput);

	if (!success) {
		Stop();
		return false;
	}

	Process = started.hProcess;
	// Closes the server with Notepad++ even if it crashes
	Job = CreateJobObjectW(nullptr, nullptr);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
	AssignProcessToJobObject(Job, Process);
	ResumeThread(started.hThread);
	CloseHandle(started.hThread);

	Reader = std::thread([pipe = Output, window, message, now = Generation] {
		for (;;) {
			auto arrived = std::make_unique<Message>(Message{now, false, {}});
			try {
				std::string text;
				arrived->OnEnded = !ReadServerMessage(pipe, text);

				if (!arrived->OnEnded) {
					arrived->Contents = lsp::JsonReader(text).Read();
				}
			}
			catch (...) {
				arrived->OnEnded = true;
			}

			bool last = arrived->OnEnded;
			if (PostMessageW(window, message, 0, (LPARAM)arrived.get())) {
				arrived.release();
			}

			if (last) {
				return;
			}
		}
	});

	using namespace lsp;
	Json yes = CreateBool(true);
	Json general = CreateObject({{"positionEncodings", CreateArray({CreateString("utf-8")})}});
	Json completion = CreateObject({{"completionItem", CreateObject({{"snippetSupport", yes}})}});
	Json symbols = CreateObject({{"hierarchicalDocumentSymbolSupport", yes}});
	Json capabilities =
		CreateObject({{"general", general}, {"textDocument", CreateObject({{"completion", completion}, {"documentSymbol", symbols}})}});
	long long id = ++LastID;
	Replies[id] = [this](const Json&) {
		Initialized = true;
		SendNotification("initialized", lsp::CreateObject());

		for (const std::string& text : std::exchange(Waiting, {})) {
			Write(text);
		}
	};
	std::string text;
	WriteJson(CreateObject({{"jsonrpc", CreateString("2.0")}, {"id", CreateNumber(id)}, {"method", CreateString("initialize")},
				  {"params",
					  CreateObject({{"processId", CreateNumber(GetCurrentProcessId())}, {"capabilities", capabilities},
						  {"initializationOptions", std::move(settings)}})}}),
		text);
	Write(text);

	return true;
}
void Client::Stop() {
	if (Process && Initialized) {
		SendRequest("shutdown", {}, [](const Json&) {});
		SendNotification("exit", {});
		WaitForSingleObject(Process, 500);
	}

	Generation++;
	Initialized = false;
	Replies.clear();
	Waiting.clear();
	CloseAndClear(Input);

	if (Process && WaitForSingleObject(Process, 0) != WAIT_OBJECT_0) {
		TerminateProcess(Process, 1);
	}

	if (Reader.joinable()) {
		Reader.join();
	}

	CloseAndClear(Output);
	CloseAndClear(Process);
	CloseAndClear(Job);
}
void Client::Write(const std::string& text) {
	std::string all = "Content-Length: " + std::to_string(text.size()) + "\r\n\r\n" + text;
	for (size_t written = 0; written < all.size();) {
		DWORD done = 0;
		if (!WriteFile(Input, all.data() + written, (DWORD)std::min<size_t>(all.size() - written, 1 << 20), &done, nullptr) || !done) {
			return;
		}

		written += done;
	}
}
void Client::Send(const Json& message) {
	if (!Process) {
		return;
	}

	std::string text;
	WriteJson(message, text);

	if (Initialized) {
		Write(text);
	}
	else {
		Waiting.push_back(std::move(text));
	}
}
void Client::SendNotification(const std::string& method, Json params) {
	Send(lsp::CreateObject({{"jsonrpc", lsp::CreateString("2.0")}, {"method", lsp::CreateString(method)}, {"params", std::move(params)}}));
}
long long Client::SendRequest(const std::string& method, Json params, Reply reply) {
	if (!Process) {
		return 0;
	}

	long long id = ++LastID;
	Replies[id] = std::move(reply);
	Send(lsp::CreateObject({{"jsonrpc", lsp::CreateString("2.0")}, {"id", lsp::CreateNumber(id)}, {"method", lsp::CreateString(method)},
		{"params", std::move(params)}}));
	return id;
}
void Client::Receive(Message* message) {
	std::unique_ptr<Message> received(message);
	if (received->Generation != Generation) {
		return; // Leftover from an old server
	}

	if (received->OnEnded) {
		Initialized = false;
		Stop();

		if (OnEnded) {
			OnEnded();
		}

		return;
	}

	std::string method = received->Contents.GetText("method");
	if (!method.empty()) {
		static const Json none;
		const Json* params = received->Contents.Get("params");

		if (!received->Contents.Get("id") && OnNotification) {
			OnNotification(method, params ? *params : none);
		}

		return;
	}

	auto waitingReply = Replies.find(received->Contents.GetNumber("id"));
	if (waitingReply == Replies.end()) {
		return;
	}

	Reply reply = std::move(waitingReply->second);
	Replies.erase(waitingReply);
	const Json* result = received->Contents.Get("result");
	reply(result ? *result : Json());
}
