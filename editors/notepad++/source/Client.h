#ifndef HSLNPP_CLIENT_H
#define HSLNPP_CLIENT_H

#include <LanguageServer/JSON.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <functional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using lsp::Json;

// Runs hsl-lsp and sends whatever it says to the window with a Message* in lParam
class Client {
public:
	using Reply = std::function<void(const Json& result)>;
	struct Message {
		int Generation;
		bool OnEnded;
		Json Contents;
	};

	std::function<void(const std::string& method, const Json& params)> OnNotification;
	std::function<void()> OnEnded; // Only if the server stopped by itself

	bool Start(const std::wstring& program, Json settings, HWND window, UINT message);
	void Stop();
	bool IsRunning() const {
		return Process != nullptr;
	}
	long long SendRequest(
		const std::string& method, Json params, Reply reply); // Returns 0 if the server isn't running
	long long GetNextID() const {
		return LastID + 1;
	}
	void SendNotification(const std::string& method, Json params);
	void Receive(Message* message); // Also deletes the message
	~Client() {
		Stop();
	}

private:
	HANDLE Process = nullptr, Job = nullptr, Input = nullptr, Output = nullptr;
	std::thread Reader;
	int Generation = 0;
	long long LastID = 0;
	bool Initialized = false;
	std::unordered_map<long long, Reply> Replies;
	std::vector<std::string> Waiting; // Sent once the server is initialized
	void Write(const std::string& text);
	void Send(const Json& message);
};

#endif /* HSLNPP_CLIENT_H */
