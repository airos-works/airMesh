#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace mesh {
using Bytes = std::vector<uint8_t>;
using std::string;
using Error = std::runtime_error;
struct Rejected : Error {
	int code;
	explicit Rejected(const string& reason, int code = 0)
	    : Error(reason)
	    , code(code)
	{
	}
};

uint32_t read(const Bytes& data, size_t start, size_t count = 4);
void put(Bytes& data, uint32_t value, size_t count = 4);
string text(const Bytes& data, size_t start, size_t count = 176);
string hex(const Bytes& data, size_t start, size_t count);
Bytes unhex(const string& input, size_t size);
string telemetry(const Bytes& data);
Bytes channel(int slot, const string& name, const string& secret);
Bytes contact(const string& key, const string& name, uint8_t type);
Bytes radio(const string& frequency, const string& bandwidth, const string& sf, const string& cr,
    bool repeat);
int integer(const string& value, int min, int max);
Bytes frame(const Bytes& payload);

struct Decoder {
	Bytes buffer;
	Bytes next();
};

struct Transport {
	virtual ~Transport() = default;
	virtual void send(const Bytes&) = 0;
	virtual Bytes receive(int milliseconds) = 0; // empty on timeout only
};

struct Target {
	string id, name, key;
	int slot = -1, type = 0;
	Bytes record;
	bool group() const { return slot >= 0; }
	bool favorite() const { return !record.empty() && (record[34] & 1); }
};

struct Node {
	string id, name, hardware, firmware;
	int power = 0, maxPower = 0, version = 0, slots = 0, capacity = 0;
	uint32_t frequency = 0, bandwidth = 0;
	int sf = 0, cr = 0, location = 0;
	bool repeat = false;
	int32_t lat = 0, lon = 0;
	int battery = 0;
	uint32_t used = 0, total = 0;
	string stats;
	std::map<string, Target> targets;
	std::map<string, Bytes> adverts;
	int limit(const Target& to) const;
	Bytes message(const Target& to, const string& body, uint32_t when, bool command = false) const;
	string prefix(const string& key) const;
};

struct Entry {
	string id, body, status;
	uint32_t when = 0, ack = 0, timeout = 0;
	bool outgoing = false;
};

struct Session {
	Transport& link;
	std::function<void(const Entry&)> incoming;
	std::function<void(uint32_t, uint32_t)> confirmed;
	std::function<void(const string&)> notice;
	Node node;
	bool waiting = false, stale = false;
	string telemetryTarget;
	std::function<void(string)> reading;
	Bytes request(const Bytes& command, uint8_t expected = 0);
	void push(const Bytes& packet);
	void discover();
	void sync();
	void diagnose();
	void drain();
	Entry send(const Target&, const string&, uint32_t when, bool command = false);
};
}
