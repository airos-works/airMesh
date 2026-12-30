#include "Pairing.h"
#include "Transport.h"
#include "Gatt.h"
#include <LEBondStore.h>
#include <LELog.h>
#include <Looper.h>
#include <Message.h>
#include <Messenger.h>
#include <bluetooth/LocalDevice.h>
#include <bluetooth/L2CAP/btL2CAP.h>
#include <bluetoothserver_p.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstring>

namespace mesh {
using namespace Bluetooth;

static LocalDevice* adapter()
{
	// The kit owns LocalDevice (private destructor).
	static LocalDevice* local = nullptr;
	if (!BMessenger(BLUETOOTH_SIGNATURE).IsValid())
		throw Error("Turn on Bluetooth in system preferences, then scan again.");
	if (!local)
		local = LocalDevice::GetLocalDevice();
	if (!local)
		throw Error("No Bluetooth adapter available. Check Bluetooth preferences.");
	return local;
}

struct Scanner : BLooper {
	struct Peer : Advertisement {
		Endpoint endpoint;
		int signal = 127;
	};
	std::map<string, Peer> found;
	std::atomic_bool failed { false };

	void MessageReceived(BMessage* m) override
	{
		if (m->what == BT_MSG_LE_SCAN_ERROR)
			failed = true;
		if (m->what != BT_MSG_LE_ADVERTISEMENT)
			return BLooper::MessageReceived(m);
		const void *raw, *address;
		ssize_t n, size;
		if (m->FindData("address", B_RAW_TYPE, &address, &size) != B_OK || size != 6
		    || m->FindData("data", B_RAW_TYPE, &raw, &n) != B_OK || n <= 0)
			return;
		auto a = (const uint8*)address;
		auto d = (const uint8*)raw;
		string id = hex(Bytes(a, a + 6), 0, 6);
		uint8 type = m->GetUInt8("address_type", 0);
		if (type > 1)
			return;
		auto& peer = found[id + char(type)];
		peer.parse(Bytes(d, d + n));
		peer.endpoint.address = id;
		peer.endpoint.type = type;
		peer.signal = m->GetInt8("rssi", 127);
	}
};

std::vector<Endpoint> scan(const Cancel& stop)
{
	auto local = adapter();
	auto address = local->GetBluetoothAddress();
	BMessenger server(BLUETOOTH_SIGNATURE);
	auto scanner = new Scanner;
	if (scanner->Run() < 0) {
		delete scanner;
		throw Error("Cannot start scanner");
	}
	auto control = [&](uint32 op) {
		BMessage q(op), r;
		q.AddInt32("hci_id", local->ID());
		q.AddMessenger("listener", BMessenger(scanner));
		return server.SendMessage(&q, &r, 2000000, 2000000) == B_OK
		    && r.GetInt32("status", B_ERROR) == B_OK;
	};
	bool started = control(BT_MSG_LE_SCAN_START);
	for (int i = 0; started && i < 60 && !stop && !scanner->failed; ++i)
		snooze(100000);
	control(BT_MSG_LE_SCAN_STOP);
	scanner->Lock();
	auto results = std::move(scanner->found);
	bool failed = scanner->failed;
	scanner->Quit();
	if (!started || failed)
		throw Error("Bluetooth scan failed. Check the adapter and retry.");
	std::vector<LEBondedDevice> bonds;
	char dir[1024];
	if (DefaultLEBondDirectory(dir, sizeof(dir)) == B_OK)
		ListLEBonds(dir, bonds);
	std::vector<Endpoint> items;
	for (auto& pair : results) {
		auto& p = pair.second;
		if (!p.uart && p.name.find("MeshCore") == string::npos)
			continue;
		auto& ep = p.endpoint;
		Bytes a = unhex(ep.address, 6);
		char mac[18];
		ep.label
		    = (p.name.empty() ? "UART radio" : p.name) + "  ·  " + LEAddressString(a.data(), mac);
		if (p.signal != 127)
			ep.label += "  ·  " + std::to_string(p.signal) + " dBm";
		for (auto& b : bonds)
			if (b.peerAddressType == ep.type && !memcmp(b.localAddress, address.b, 6)
			    && !memcmp(b.peerAddress, a.data(), 6))
				ep.bonded = true;
		items.push_back(ep);
	}
	return items;
}

struct BLE : Transport {
	LEEncryptedLink link;
	RadioLink freshLink;
	const Cancel& stop;
	int fd = -1;
	Gatt gatt;
	std::deque<Bytes> inbox;
	explicit BLE(const Cancel& cancel)
	    : stop(cancel)
	{
	}
	~BLE()
	{
		if (fd >= 0)
			close(fd);
	}

	Bytes packet(int ms)
	{
		if (stop)
			throw Error("Disconnected");
		pollfd p { fd, POLLIN, 0 };
		int ready = poll(&p, 1, ms);
		if (!ready || (ready < 0 && errno == EINTR))
			return { };
		uint8 buf[517];
		ssize_t n = ready < 0 ? -1 : recv(fd, buf, sizeof(buf), 0);
		if (n <= 0)
			throw Error("Bluetooth link lost");
		if (buf[0] != 0x1b && buf[0] != 0x1d)
			return Bytes(buf, buf + n);
		if (n > 3 && (buf[1] | (buf[2] << 8)) == gatt.tx) {
			if (inbox.size() >= 512)
				throw Error("Bluetooth inbox overflow");
			inbox.emplace_back(buf + 3, buf + n);
		}
		return { };
	}

	void open(const Endpoint& ep, Report report)
	{
		auto peer = unhex(ep.address, 6);
		auto local = adapter();
		auto address = local->GetBluetoothAddress();
		if (ep.pin >= 0) {
			report("Pairing with radio…");
			auto result = freshLink.PairRadio(
			    ep.pin, local->ID(), address.b, peer.data(), ep.type, nullptr);
			if (result.status != B_OK)
				throw Error(result.detail);
		} else {
			report("Opening encrypted link…");
			if (link.ConnectBonded(local->ID(), address.b, peer.data(), ep.type) != B_OK)
				throw Error("Cannot reconnect. Wake the radio, close other clients or pair again "
				            "with a PIN.");
		}
		if (stop)
			throw Error("Disconnected");
		fd = socket(AF_BLUETOOTH, SOCK_SEQPACKET, BLUETOOTH_PROTO_L2CAP);
		sockaddr_l2cap remote { };
		remote.l2cap_len = sizeof(remote);
		remote.l2cap_family = AF_BLUETOOTH;
		remote.l2cap_psm = B_L2CAP_LE_ATT_CID;
		if (ep.pin >= 0)
			memcpy(remote.l2cap_bdaddr.b, peer.data(), 6);
		else
			link.ConnectionAddress(remote.l2cap_bdaddr.b);
		uint16 mtu = B_L2CAP_LE_ATT_MAXIMUM_MTU;
		timeval timeout { 5, 0 };
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
		if (fd < 0 || setsockopt(fd, BLUETOOTH_PROTO_L2CAP, B_L2CAP_LE_ATT_MTU, &mtu, sizeof(mtu))
		    || connect(fd, (sockaddr*)&remote, sizeof(remote)))
			throw Error("Cannot open Bluetooth data channel. Update air/OS and try again.");
		socklen_t len = sizeof(mtu);
		if (getsockopt(fd, BLUETOOTH_PROTO_L2CAP, B_L2CAP_LE_ATT_MTU, &mtu, &len) || mtu < 179)
			throw Error("Bluetooth MTU too small for full MeshCore frames (179 required).");
		gatt.exchange = [this](const Bytes& q) {
			if (::send(fd, q.data(), q.size(), 0) != ssize_t(q.size()))
				throw Error("Bluetooth write failed");
			bigtime_t until = system_time() + 5000000;
			while (system_time() < until) {
				auto b = packet(100);
				if (!b.empty())
					return b;
			}
			throw Error("Bluetooth request timed out");
		};
		gatt.subscribe();
	}
	void send(const Bytes& b) override { gatt.write(gatt.rx, b); }
	Bytes receive(int ms) override
	{
		if (inbox.empty())
			packet(ms);
		if (inbox.empty())
			return { };
		auto b = std::move(inbox.front());
		inbox.pop_front();
		return b;
	}
};

std::unique_ptr<Transport> connectBLE(const Endpoint& ep, const Cancel& cancel, Report report)
{
	auto transport = std::make_unique<BLE>(cancel);
	transport->open(ep, report);
	return transport;
}
}
