#pragma once
#include "Transport.h"
#include <Messenger.h>
#include <mutex>
#include <thread>

namespace mesh {
constexpr uint32 kUpdate = 'amUp';
struct Event {
	enum What {
		Devices,
		Status,
		Ready,
		Updated,
		Received,
		Accepted,
		Ack,
		Failed,
		Done,
		Reply,
		History
	} what;
	string info;
	Node node;
	Entry entry;
	std::vector<Endpoint> devices;
	std::deque<Entry> history;
};

class Worker {
public:
	using Job = std::function<void(Session&)>;
	explicit Worker(BMessenger window)
	    : window(window)
	{
	}
	~Worker();
	void start(Endpoint ep, bool browse = false);
	void submit(Job job);
	void cancel() { stop = true; }
	std::deque<Event> updates();
	void clear(const string& id);
	void send(const string& id, const string& body, bool command);
	void refresh();
	void change(Bytes command, string success, bool reload = true, uint8_t response = 0);

private:
	void post(Event e);
	void run(Endpoint ep);
	void store();
	void load();
	void record(Entry e);
	BMessenger window;
	std::mutex lock;
	std::deque<Job> jobs;
	std::deque<Event> events;
	std::thread thread;
	Cancel stop { false };
	string path;
	std::deque<Entry> history;
	uint32_t lastSend = 0;
	bool historyChanged = false;
};
}
