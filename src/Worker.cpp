#include "Worker.h"
#include <File.h>
#include <FindDirectory.h>
#include <Message.h>
#include <Path.h>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>

namespace mesh {
Worker::~Worker()
{
	cancel();
	if (thread.joinable())
		thread.join();
}

void Worker::post(Event e)
{
	bool wake;
	{
		std::lock_guard<std::mutex> guard(lock);
		wake = events.empty();
		events.push_back(std::move(e));
	}
	if (wake) {
		BMessage notify(kUpdate);
		window.SendMessage(&notify, (BHandler*)nullptr, 1000000);
	}
}

std::deque<Event> Worker::updates()
{
	std::deque<Event> out;
	std::lock_guard<std::mutex> guard(lock);
	out.swap(events);
	return out;
}

void Worker::submit(Job job)
{
	std::lock_guard<std::mutex> guard(lock);
	jobs.push_back(std::move(job));
}

void Worker::load()
{
	history.clear();
	historyChanged = false;
	lastSend = 0;
	BFile f(path.c_str(), B_READ_ONLY);
	BMessage data;
	if (f.InitCheck() != B_OK || data.Unflatten(&f) != B_OK)
		return;
	BMessage row;
	for (int i = 0; i < 2000 && data.FindMessage("entry", i, &row) == B_OK; ++i) {
		Entry e { row.GetString("id", ""), row.GetString("body", ""), row.GetString("status", ""),
			row.GetUInt32("when", 0), 0, 0, row.GetBool("out", false) };
		if (e.status == "Awaiting confirmation")
			e.status = "Unconfirmed";
		history.push_back(e);
		if (e.outgoing && e.when <= time(nullptr) + 60)
			lastSend = std::max(lastSend, e.when);
	}
}

void Worker::store()
{
	if (!historyChanged)
		return;
	BMessage data;
	for (const auto& e : history) {
		BMessage row;
		row.AddString("id", e.id.c_str());
		row.AddString("body", e.body.c_str());
		row.AddString("status", e.status.c_str());
		row.AddUInt32("when", e.when);
		row.AddBool("out", e.outgoing);
		data.AddMessage("entry", &row);
	}
	string tmp = path + ".new";
	BFile f(tmp.c_str(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	if (f.InitCheck() != B_OK || f.SetPermissions(0600) != B_OK || data.Flatten(&f) != B_OK
	    || rename(tmp.c_str(), path.c_str()) != 0)
		post({ Event::Failed, "Could not save message history." });
	else
		historyChanged = false;
}

void Worker::record(Entry e)
{
	history.push_back(e);
	historyChanged = true;
	if (history.size() > 2000)
		history.pop_front();
	post({ e.outgoing ? Event::Accepted : Event::Received, "", { }, e });
}

void Worker::clear(const string& id)
{
	submit([=](Session&) {
		historyChanged = true;
		history.erase(
		    std::remove_if(history.begin(), history.end(), [&](auto& e) { return e.id == id; }),
		    history.end());
		store();
		post({ Event::History, "", { }, { }, { }, history });
	});
}

void Worker::send(const string& id, const string& body, bool command)
{
	submit([=](Session& s) {
		auto i = s.node.targets.find(id);
		if (i == s.node.targets.end())
			throw Rejected("Recipient unavailable. Check your contacts.");
		uint32_t when = std::max(lastSend + 1, uint32_t(time(nullptr)));
		Entry e = s.send(i->second, body, when, command);
		lastSend = when;
		record(e);
		store();
	});
}

void Worker::refresh()
{
	submit([=](Session& s) {
		string original = s.node.id;
		s.discover();
		if (s.node.id != original)
			throw Error("Radio changed");
		s.sync();
		s.diagnose();
		post({ Event::Updated, "Radio refreshed", s.node });
	});
}

void Worker::change(Bytes command, string success, bool reload, uint8_t response)
{
	submit([=](Session& s) {
		// Do not apply a queued mutation to a slot that has changed owners.
		if (command[0] == 32) {
			Bytes slot;
			try {
				slot = s.request({ 31, command[1] }, 18);
			} catch (const Rejected& e) {
				if (e.code != 2)
					throw;
				slot = { 18, command[1] };
				slot.resize(50);
			}
			if (slot.size() < 50 || slot[1] != command[1])
				throw Rejected("Cannot verify channel slot");
			bool empty = text(slot, 2, 32).empty() && hex(slot, 34, 16) == string(32, '0');
			bool remove = command[2] == 0;
			if (!remove && !empty)
				throw Rejected("Slot occupied. Refresh and try again.");
			if (remove) {
				bool same = false;
				for (auto& t : s.node.targets)
					if (t.second.slot == command[1] && t.second.key == hex(slot, 34, 16))
						same = true;
				if (!same)
					throw Rejected("Channel changed. Refresh and try again.");
			}
		}
		if (command[0] == 39 && command.size() == 36)
			s.telemetryTarget = hex(command, 4, 6);
		auto b = s.request(command, response);
		if (response == 0x8b) {
			try {
				post({ Event::Reply, telemetry(b) });
			} catch (const Error& e) {
				post({ Event::Failed, e.what() });
			}
			return;
		}
		if (response == 29)
			post({ Event::Reply, text(b, 1) });
		else if (reload) {
			string original = s.node.id;
			s.discover();
			if (s.node.id != original)
				throw Error("Radio changed");
			s.sync();
			post({ Event::Updated, success, s.node });
		} else
			post({ Event::Status, success });
	});
}

void Worker::start(Endpoint ep, bool browse)
{
	if (thread.joinable())
		thread.join();
	jobs.clear();
	stop = false;
	thread = std::thread([this, ep, browse]() mutable {
		string reason;
		try {
			if (browse) {
				auto devices = ep.kind == Endpoint::USB ? serialPorts() : scan(stop);
				if (!stop)
					post({ Event::Devices, "", { }, { }, devices });
			} else
				run(ep);
		} catch (const std::exception& e) {
			reason = e.what();
		} catch (...) {
			reason = "Bluetooth is unavailable.";
		}
		post({ Event::Done, stop ? "Disconnected" : reason });
	});
}

void Worker::run(Endpoint ep)
{
	string identity;
	auto report = [this](string info) { post({ Event::Status, info }); };
	int failures = 0;
	while (!stop) {
		try {
			auto link = ep.kind == Endpoint::BluetoothLE ? connectBLE(ep, stop, report)
			                                             : connectStream(ep, stop);
			ep.pin = -1;
			Session s { *link, [this](const Entry& e) { record(e); },
				[this](uint32_t ack, uint32_t ms) {
				    if (!ack)
					    return;
				    for (auto i = history.rbegin(); i != history.rend(); ++i) {
					    if (i->ack != ack)
						    continue;
					    i->status = "Delivered in " + std::to_string(ms) + " ms";
					    i->ack = 0;
					    historyChanged = true;
					    post({ Event::Ack, "", { }, *i });
					    store();
					    break;
				    }
				},
				report };
			s.reading = [this](string text) { post({ Event::Reply, text }); };
			report("Reading radio identity…");
			s.discover();
			if (!identity.empty() && identity != s.node.id)
				throw Rejected("Radio identity changed. Connect manually.");
			report("Syncing contacts and channels…");
			s.sync();
			s.diagnose();
			BPath dir;
			if (find_directory(B_USER_SETTINGS_DIRECTORY, &dir) != B_OK)
				throw Rejected("No user settings directory");
			dir.Append("airMesh");
			mkdir(dir.Path(), 0700);
			identity = s.node.id;
			dir.Append(identity.c_str());
			path = dir.Path();
			load();
			post({ Event::Ready, "", s.node, { }, { }, history });
			auto pollAt = system_time() + 30000000;
			auto syncAt = system_time() + 5000000;
			auto statsAt = system_time() + 120000000;
			while (!stop) {
				Job job;
				{
					std::lock_guard<std::mutex> guard(lock);
					if (!jobs.empty()) {
						job = std::move(jobs.front());
						jobs.pop_front();
					}
				}
				if (job) {
					try {
						job(s);
					} catch (const Rejected& e) {
						post({ Event::Failed, e.what() });
					}
				}
				auto now = system_time();
				if (now >= pollAt) {
					s.waiting = true;
					pollAt = now + 30000000;
					failures = 0;
				}
				if (s.stale && now >= syncAt) {
					s.sync();
					syncAt = system_time() + 15000000;
					post({ Event::Updated, "", s.node });
				}
				if (now >= statsAt) {
					s.diagnose();
					statsAt = system_time() + 120000000;
					post({ Event::Updated, "", s.node });
				}
				if (s.waiting) {
					try {
						s.drain();
					} catch (...) {
						store();
						throw;
					}
					store();
				} else
					s.push(link->receive(100));
				for (auto& e : history) {
					if (e.ack && e.status == "Awaiting confirmation"
					    && time(nullptr) >= e.when + e.timeout / 1000 + 3) {
						e.status = "Unconfirmed";
						post({ Event::Ack, "", { }, e });
					}
				}
			}
		} catch (const Rejected&) {
			throw;
		} catch (const Error&) {
			if (stop || identity.empty() || ++failures > 3)
				throw;
			post({ Event::Failed, "Link lost. Reconnecting…" });
			for (int i = 0; i < (10 << failures) && !stop; ++i)
				snooze(100000);
			std::lock_guard<std::mutex> guard(lock);
			jobs.clear(); // never replay an uncertain send
		}
	}
}
}
