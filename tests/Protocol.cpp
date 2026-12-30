#include "Gatt.h"
#include <cassert>
#include <cstdio>

using namespace mesh;

template <typename F> void fails(F fn)
{
	try {
		fn();
		assert(false);
	} catch (const Error&) {
	}
}

struct Radio : Transport {
	std::deque<Bytes> replies;
	Bytes command;
	void send(const Bytes& b) override { command = b; }
	Bytes receive(int) override
	{
		assert(!replies.empty());
		auto b = replies.front();
		replies.pop_front();
		return b;
	}
};

static void protocol()
{
	Radio radio;
	std::vector<Entry> received;
	uint32_t ack = 0;
	Session s { radio, [&](Entry e) { received.push_back(e); },
		[&](auto token, auto) { ack = token; }, [](string) { } };
	Bytes self(58);
	self[0] = 5;
	self.insert(self.end(), { 'T', 'a', 'g' });
	Bytes device { 13, 14, 175, 40 };
	device.resize(82);
	radio.replies = { self, device };
	s.discover();
	assert(s.node.name == "Tag" && s.node.slots == 40 && s.node.capacity == 350);
	assert(radio.command == Bytes({ 22, 3 }));
	auto peer = contact(string(64, 'a'), "Riley", 1);
	peer[0] = 3;
	auto group = channel(5, "#test", "");
	assert(hex(group, 34, 16) == "9cd8fcf22a47333b591d96a2b848b73f");
	group[0] = 18;
	radio.replies = { { 2, 1, 0, 0, 0 }, { 0x83 }, peer, { 4, 0, 0, 0, 0 } };
	for (int i = 0; i < 40; ++i)
		radio.replies.push_back(i == 5 ? group : Bytes { 1, 2 });
	s.sync();
	assert(s.waiting && s.node.targets.size() == 2);
	auto& recipient = s.node.targets.at(string(64, 'a'));
	auto& topic = s.node.targets.begin()->second;
	assert(recipient.name == "Riley" && topic.slot == 5);
	radio.replies
	    = { { 16, 252, 0, 0, 170, 170, 170, 170, 170, 170, 255, 0, 42, 0, 0, 0, 'h', 'i' },
		      { 8, 5, 2, 0, 1, 0, 0, 0, 's' }, { 0x82, 12, 0, 0, 0, 5, 0, 0, 0 }, { 10 } };
	s.drain();
	assert(received.size() == 2 && received[0].id == recipient.id);
	assert(received[0].when == 42 && received[0].body == "hi"
	    && received[0].status.find("-1.00") != string::npos);
	assert(received[1].id == topic.id && received[1].body == "s" && ack == 12 && !s.waiting);
	radio.replies = { { 0x83 }, { 6, 1, 9, 0, 0, 0, 100, 0, 0, 0 }, { 0 } };
	auto e = s.send(recipient, "Hello", 0x12345678);
	assert(s.waiting && e.ack == 9 && e.timeout == 100 && radio.command.size() == 18);
	assert(radio.command[0] == 2 && read(radio.command, 3) == 0x12345678
	    && read(radio.command, 7) == 0xaaaaaaaa);
	e = s.send(topic, "yes", 10);
	assert(!e.ack && radio.command == Bytes({ 3, 0, 5, 10, 0, 0, 0, 'y', 'e', 's' }));
	fails([&] { s.send(topic, string(154, 'a') + "é", 11); });
	fails([&] { s.send(recipient, string(161, 'a'), 11); });
	radio.replies = { { 1, 3 } };
	fails([&] { s.send(topic, "test", 23); });
	assert(s.node.limit(topic) == 155);
	radio.replies = { { 16, 0 } };
	fails([&] { s.drain(); });
	radio.replies = { { 5, 0 } };
	fails([&] { s.discover(); });
	fails([] { channel(1, "bad", "invalid"); });
	fails([] { mesh::radio("nan", "125", "7", "5", false); });
	assert(mesh::radio("915.8", "62.5", "9", "5", true).back() == 1);
}

static void bluetooth()
{
	Bytes uuid { 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 1, 0, 0x40,
		0x6e };
	Bytes adv { 2, 1, 6, 17, 7 };
	adv.insert(adv.end(), uuid.begin(), uuid.end());
	Advertisement a;
	a.parse(adv);
	a.parse({ 4, 9, 'T', 'a', 'g' });
	assert(a.uart && a.name == "Tag");
	Bytes service { 17, 20, 10, 0, 30, 0 };
	service.insert(service.end(), uuid.begin(), uuid.end());
	Bytes chars { 9, 21, 11, 0, 16, 12, 0 };
	uuid[12] = 3;
	chars.insert(chars.end(), uuid.begin(), uuid.end());
	chars.insert(chars.end(), { 15, 0, 12, 16, 0 });
	uuid[12] = 2;
	chars.insert(chars.end(), uuid.begin(), uuid.end());
	std::deque<Bytes> replies { { 17, 6, 1, 0, 9, 0, 0, 24 }, service, chars, { 1, 8, 16, 0, 10 },
		{ 5, 1, 13, 0, 2, 41 }, { 19 }, { 19 } };
	Gatt gatt { [&](auto& q) {
		assert(!replies.empty());
		if (q[0] == 4)
			assert(q == Bytes({ 4, 13, 0, 14, 0 }));
		if (q[0] == 18 && q[1] == 13)
			assert(q == Bytes({ 18, 13, 0, 1, 0 }));
		auto b = replies.front();
		replies.pop_front();
		return b;
	} };
	gatt.subscribe();
	assert(gatt.rx == 16 && gatt.tx == 12 && gatt.cccd == 13);
	gatt.write(gatt.rx, { 10 });
	assert(replies.empty());
	Gatt invalid { [](auto&) { return Bytes { 17, 6, 0, 0, 0, 0, 0, 0 }; } };
	fails([&] { invalid.subscribe(); });
}

int main()
{
	assert(telemetry({ 139, 0, 0, 0, 0, 0, 0, 0, 1, 116, 1, 144, 2, 103, 255, 241 })
	    == "Sensor 1    4 V\nSensor 2    -1.5 °C\n");
	fails([] { telemetry({ 139, 0, 0, 0, 0, 0, 0, 0, 1, 136, 0 }); });
	assert(frame({ 10 }) == Bytes({ '<', 1, 0, 10 }));
	Decoder d;
	d.buffer = { '?', '>', 255, 255, '>', 2, 0, 13 };
	assert(d.next().empty());
	d.buffer.insert(d.buffer.end(), { 3, '>', 1, 0, 10 });
	assert(d.next() == Bytes({ 13, 3 }) && d.next() == Bytes({ 10 }) && d.next().empty());
	protocol();
	bluetooth();
	puts("Companion framing, discovery, messaging, push, validation and GATT tests passed");
}
