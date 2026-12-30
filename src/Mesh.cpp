#include "Mesh.h"

#include <openssl/sha.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <cstdlib>

namespace mesh {
using std::to_string;
using Clock = std::chrono::steady_clock;

static void require(bool ok, const char* reason = "Incomplete MeshCore response")
{
	if (!ok)
		throw Error(reason);
}

uint32_t read(const Bytes& b, size_t p, size_t n)
{
	require(n <= 4 && p <= b.size() && n <= b.size() - p);
	uint32_t value = 0;
	for (size_t i = 0; i < n; ++i)
		value |= uint32_t(b[p + i]) << (8 * i);
	return value;
}

void put(Bytes& b, uint32_t value, size_t n)
{
	for (size_t i = 0; i < n; ++i, value >>= 8)
		b.push_back(value & 255);
}

string text(const Bytes& b, size_t p, size_t n)
{
	require(p <= b.size());
	string s;
	while (p < b.size() && n-- && b[p]) {
		uint8_t c = b[p++];
		s += c < 32 && c != '\n' ? ' ' : char(c);
	}
	return s;
}

string hex(const Bytes& b, size_t p, size_t n)
{
	require(p <= b.size() && n <= b.size() - p);
	const char* digits = "0123456789abcdef";
	string s;
	while (n--) {
		s += digits[b[p] >> 4];
		s += digits[b[p++] & 15];
	}
	return s;
}

Bytes unhex(const string& input, size_t n)
{
	require(input.size() == 2 * n,
	    n == 16 ? "Enter 32 hex digits for the channel key." : "Enter a 64-digit public key.");
	Bytes b;
	for (size_t i = 0; i < input.size(); i += 2) {
		auto digit = [](char c) {
			if (c >= '0' && c <= '9')
				return c - '0';
			if (c >= 'a' && c <= 'f')
				return c - 'a' + 10;
			if (c >= 'A' && c <= 'F')
				return c - 'A' + 10;
			throw Error("Keys use only digits and letters A to F.");
		};
		b.push_back(16 * digit(input[i]) + digit(input[i + 1]));
	}
	return b;
}

static Bytes digest(const string& s)
{
	Bytes b(32);
	require(SHA256((const uint8_t*)s.data(), s.size(), b.data()), "Could not identify channel.");
	return b;
}

Bytes channel(int slot, const string& name, const string& secret)
{
	require(slot >= 0 && slot < 255 && name.size() <= 31,
	    "Check slot and channel name (31 bytes max).");
	Bytes b { 32, uint8_t(slot) };
	b.insert(b.end(), name.begin(), name.end());
	b.resize(34);
	Bytes key;
	if (name.empty() && secret.empty())
		key.resize(16);
	else {
		require(!name.empty(), "Enter a channel name.");
		if (secret.empty() && name == "Public")
			key = unhex("8b3387e9c5cdea6ac9e5edbaa115cd72", 16);
		else if (secret.empty() && name.front() == '#')
			key = digest(name);
		else
			key = unhex(secret, 16);
		require(std::any_of(key.begin(), key.begin() + 16, [](auto c) { return c != 0; }),
		    "Choose a nonzero key.");
	}
	b.insert(b.end(), key.begin(), key.begin() + 16);
	return b;
}

Bytes contact(const string& key, const string& name, uint8_t type)
{
	require(!name.empty() && name.size() <= 31 && type >= 1 && type <= 4,
	    "Check name (1–31 bytes) and type (1–4).");
	Bytes b = unhex(key, 32);
	b.insert(b.begin(), 9);
	b.insert(b.end(), { type, 0, 255 });
	b.resize(100);
	b.insert(b.end(), name.begin(), name.end());
	b.resize(144);
	return b;
}

int integer(const string& s, int min, int max)
{
	char* end;
	long n = strtol(s.c_str(), &end, 10);
	if (s.empty() || *end || n < min || n > max)
		throw Error("Enter a whole number from " + to_string(min) + " to " + to_string(max) + ".");
	return n;
}

Bytes radio(const string& frequency, const string& bandwidth, const string& sf, const string& cr,
    bool repeat)
{
	auto scaled = [](const string& s, double low, double high) {
		char* end;
		double n = strtod(s.c_str(), &end);
		require(!*end && n >= low && n <= high, "Check frequency in MHz and bandwidth in kHz.");
		return lround(n * 1000);
	};
	Bytes b { 11 };
	put(b, scaled(frequency, 150, 2500));
	put(b, scaled(bandwidth, 7, 500));
	b.push_back(integer(sf, 5, 12));
	b.push_back(integer(cr, 5, 8));
	b.push_back(repeat);
	return b;
}

Bytes frame(const Bytes& payload)
{
	require(!payload.empty() && payload.size() <= 176, "Invalid command length.");
	Bytes b { '<' };
	put(b, payload.size(), 2);
	b.insert(b.end(), payload.begin(), payload.end());
	return b;
}

Bytes Decoder::next()
{
	while (!buffer.empty()) {
		buffer.erase(buffer.begin(), std::find(buffer.begin(), buffer.end(), '>'));
		if (buffer.size() < 3)
			break;
		size_t n = read(buffer, 1, 2);
		if (!n || n > 176) {
			buffer.erase(buffer.begin());
			continue;
		}
		if (buffer.size() < n + 3)
			break;
		Bytes b(buffer.begin() + 3, buffer.begin() + 3 + n);
		buffer.erase(buffer.begin(), buffer.begin() + 3 + n);
		return b;
	}
	return { };
}

int Node::limit(const Target& to) const
{
	return to.group() ? 158 - int(name.size()) : 160;
}

string Node::prefix(const string& key) const
{
	string result;
	for (auto& pair : targets) {
		if (!pair.second.group() && pair.first.compare(0, 12, key, 0, 12) == 0) {
			if (!result.empty())
				return { };
			result = pair.first;
		}
	}
	return result;
}

Bytes Node::message(const Target& to, const string& body, uint32_t when, bool command) const
{
	require(!body.empty() && int(body.size()) <= limit(to), "Check the message length.");
	Bytes b { uint8_t(to.group() ? 3 : 2), uint8_t(command ? 1 : 0),
		uint8_t(to.group() ? to.slot : 0) };
	put(b, when);
	if (!to.group()) {
		require(prefix(to.id) == to.id, "Missing or ambiguous recipient key.");
		auto key = unhex(to.id, 32);
		b.insert(b.end(), key.begin(), key.begin() + 6);
	}
	b.insert(b.end(), body.begin(), body.end());
	return b;
}

// Cayenne LPP sensor values are big endian, unlike the enclosing frame.
string telemetry(const Bytes& b)
{
	std::ostringstream out;
	size_t p = 8;
	auto take = [&](unsigned n, bool sign = false) -> int64_t {
		require(p + n <= b.size(), "Incomplete sensor reading");
		int64_t v = sign && (b[p] & 128) ? -1 : 0;
		while (n--)
			v = v * 256 + b[p++];
		return v;
	};
	while (p + 1 < b.size()) {
		unsigned channel = b[p++], type = b[p++];
		if (!type && !channel)
			break;
		out << "Sensor " << channel << "    ";
		switch (type) {
		case 0:
		case 1:
		case 102:
		case 142:
			out << (take(1) ? "On" : "Off");
			break;
		case 2:
		case 3:
			out << take(2, true) / 100.;
			break;
		case 100:
		case 133:
			out << take(4);
			break;
		case 101:
			out << take(2) << " lux";
			break;
		case 103:
			out << take(2, true) / 10. << " °C";
			break;
		case 104:
			out << take(1) / 2. << "% humidity";
			break;
		case 113:
		case 134:
			for (int i = 0; i < 3; ++i)
				out << take(2, true) / (type == 113 ? 1000. : 100.) << "  ";
			out << (type == 113 ? "g" : "°/s");
			break;
		case 115:
			out << take(2) / 10. << " hPa";
			break;
		case 116:
			out << take(2) / 100. << " V";
			break;
		case 117:
			out << take(2) / 1000. << " A";
			break;
		case 118:
			out << take(4) << " Hz";
			break;
		case 120:
			out << take(1) << "%";
			break;
		case 121:
			out << take(2, true) << " m altitude";
			break;
		case 125:
			out << take(2) << " ppm";
			break;
		case 128:
			out << take(2) << " W";
			break;
		case 130:
			out << take(4) / 1000. << " m";
			break;
		case 131:
			out << take(4) / 1000. << " kWh";
			break;
		case 132:
			out << take(2) << "°";
			break;
		case 136:
			out.precision(8);
			out << take(3, true) / 10000. << ", " << take(3, true) / 10000. << "  "
			    << take(3, true) / 100. << " m";
			break;
		default:
			out << "Unknown reading type " << type;
			return out.str();
		}
		out << "\n";
	}
	return out.str().empty() ? "No sensor readings" : out.str();
}

void Session::push(const Bytes& b)
{
	if (b.empty())
		return;
	switch (b[0]) {
	case 0x8b:
		if (reading && b.size() >= 8 && hex(b, 2, 6) == telemetryTarget) {
			telemetryTarget.clear();
			try {
				reading(telemetry(b));
			} catch (const Error& e) {
				notice(e.what());
			}
		}
		break;
	case 0x82:
		if (b.size() >= 9)
			confirmed(read(b, 1), read(b, 5));
		break;
	case 0x83:
		waiting = true;
		break;
	case 0x8a:
		if (b.size() >= 144 && node.adverts.size() < 512)
			node.adverts[hex(b, 1, 32)] = b;
		stale = true;
		break;
	case 0x80:
	case 0x81:
	case 0x8f:
		stale = true;
		break;
	case 0x90:
		notice("Contact storage full");
		break;
	case 0x85:
		notice("Login accepted");
		break;
	case 0x86:
		notice("Login refused");
		break;
	}
}

Bytes Session::request(const Bytes& command, uint8_t expected)
{
	link.send(command);
	auto deadline = Clock::now() + std::chrono::seconds(8);
	for (;;) {
		if (Clock::now() >= deadline)
			throw Error("Radio timed out. Check companion firmware and reconnect.");
		Bytes b = link.receive(120);
		if (b.empty())
			continue;
		if (b[0] >= 128) {
			if (b[0] == expected && expected == 0x8b && b.size() >= 8
			    && hex(b, 2, 6) == node.id.substr(0, 12))
				return b;
			push(b);
			continue;
		}
		if (b[0] == 1 || b[0] == 15) {
			const char* reasons[] = { "Command failed", "Unsupported command", "Not found",
				"Radio queue or storage full", "Radio busy", "Storage error", "Invalid value" };
			int code = b.size() > 1 && b[1] < 7 ? b[1] : 0;
			if (b[0] == 15)
				throw Rejected("Disabled by firmware");
			throw Rejected(reasons[code], code);
		}
		if (command[0] == 4 && b[0] == 2) {
			require(b.size() >= 5);
		} else if (command[0] == 4 && b[0] == 3) {
			require(b.size() >= 144);
			Target t;
			t.id = hex(b, 1, 32);
			t.type = b[33];
			t.record = b;
			t.name = text(b, 100, 32);
			if (t.name.empty())
				t.name = t.id.substr(0, 12);
			node.targets[t.id] = t;
			deadline = Clock::now() + std::chrono::seconds(8);
		} else if (expected == b[0]
		    || (command[0] == 10
		        && (b[0] == 7 || b[0] == 8 || b[0] == 16 || b[0] == 17 || b[0] == 27)))
			return b;
		else
			throw Error("Unexpected companion response. Reconnect to resync.");
	}
}

void Session::discover()
{
	Bytes b = request({ 1, 0, 0, 0, 0, 0, 0, 0, 'a', 'i', 'r', 'M', 'e', 's', 'h' }, 5);
	require(b.size() >= 58);
	node.power = int8_t(b[2]);
	node.maxPower = b[3];
	node.id = hex(b, 4, 32);
	node.lat = read(b, 36);
	node.lon = read(b, 40);
	node.location = b[45];
	node.frequency = read(b, 48);
	node.bandwidth = read(b, 52);
	node.sf = b[56];
	node.cr = b[57];
	node.name = text(b, 58, 32);
	b = request({ 22, 3 }, 13);
	require(b.size() >= 4 && b[3] > 0, "Companion protocol v3 or later is required.");
	node.version = b[1];
	node.capacity = b[2] * 2;
	node.slots = b[3];
	if (b.size() >= 60)
		node.hardware = text(b, 20, 40);
	if (b.size() >= 80)
		node.firmware = text(b, 60, 20);
	node.repeat = b.size() > 80 && b[80];
}

void Session::sync()
{
	stale = false;
	node.targets.clear();
	request({ 4 }, 4);
	for (auto& t : node.targets)
		node.adverts.erase(t.first);
	for (int i = 0; i < node.slots; i++) {
		Bytes b;
		try {
			b = request({ 31, uint8_t(i) }, 18);
		} catch (const Rejected& e) {
			if (e.code == 2)
				continue;
			throw;
		}
		require(b.size() >= 50 && b[1] == i);
		Target t;
		t.slot = i;
		t.name = text(b, 2, 32);
		if (t.name.empty()
		    && std::all_of(b.begin() + 34, b.begin() + 50, [](auto c) { return !c; }))
			continue;
		if (t.name.empty())
			t.name = "Channel " + to_string(i);
		t.key = hex(b, 34, 16);
		t.id = "#" + hex(digest(t.key), 0, 16);
		node.targets[t.id] = t;
	}
	waiting = true;
}

void Session::diagnose()
{
	Bytes b = request({ 20 }, 12);
	node.battery = read(b, 1, 2);
	if (b.size() >= 11) {
		node.used = read(b, 3);
		node.total = read(b, 7);
	}
	if (node.version < 8)
		return;
	try {
		b = request({ 56, 0 }, 24);
		auto up = read(b, 4);
		auto r = request({ 56, 1 }, 24);
		auto p = request({ 56, 2 }, 24);
		require(r.size() >= 6);
		char summary[256];
		snprintf(summary, sizeof(summary),
		    "Uptime %uh %um   ·   %u received   ·   %u sent\n"
		    "Noise %d dBm   ·   RSSI %d dBm   ·   SNR %.2f dB",
		    up / 3600, up / 60 % 60, read(p, 2), read(p, 6), int16_t(read(r, 2, 2)), int8_t(r[4]),
		    int8_t(r[5]) / 4.);
		node.stats = summary;
	} catch (const Rejected&) {
		node.stats.clear();
	}
}

void Session::drain()
{
	// Yield between batches so the UI can send commands during a backlog.
	for (int i = 0; i < 12; ++i) {
		waiting = false;
		auto b = request({ 10 }, 10);
		if (b[0] == 10)
			return;
		waiting = true;
		if (b[0] == 27) {
			notice("Received a binary channel datagram");
			continue;
		}
		bool v3 = b[0] >= 16;
		bool group = b[0] == 8 || b[0] == 17;
		size_t p = v3 ? 4 : 1;
		require(b.size() >= p + (group ? 7 : 12));
		Entry e;
		if (group) {
			for (auto& t : node.targets)
				if (t.second.slot == b[p])
					e.id = t.first;
			if (e.id.empty())
				e.id = "Slot " + to_string(b[p]);
			++p;
		} else {
			string key = hex(b, p, 6);
			e.id = node.prefix(key);
			if (e.id.empty())
				e.id = key;
			p += 6;
		}
		int path = b[p++], type = b[p++];
		e.when = read(b, p);
		p += 4;
		if (type == 2 && p + 4 <= b.size()) {
			e.body = "[" + hex(b, p, 4) + "] ";
			p += 4;
		}
		e.body += text(b, p);
		e.status
		    = path == 255 ? "Direct" : to_string(path & 63) + ((path & 63) == 1 ? " hop" : " hops");
		if (v3) {
			char signal[32];
			snprintf(signal, sizeof(signal), "   %.2f dB", int8_t(b[1]) / 4.);
			e.status += signal;
		}
		incoming(e);
	}
}

Entry Session::send(const Target& to, const string& body, uint32_t when, bool command)
{
	auto b = request(node.message(to, body, when, command), to.group() ? 0 : 6);
	Entry e { to.id, body, "Sent to radio", when, 0, 0, true };
	if (!to.group()) {
		e.ack = read(b, 2);
		e.timeout = read(b, 6);
		if (e.ack)
			e.status = "Awaiting confirmation";
	}
	return e;
}
}
