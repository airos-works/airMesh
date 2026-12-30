#pragma once
#include "Mesh.h"
#include <atomic>
#include <memory>

namespace mesh {
struct Endpoint {
	enum Kind { BluetoothLE, USB, TCP } kind = BluetoothLE;
	string address, label;
	int port = 5000, type = 0, pin = -1;
	bool bonded = false;
};
using Report = std::function<void(string)>;
using Cancel = std::atomic_bool;
std::vector<Endpoint> scan(const Cancel& cancel);
std::vector<Endpoint> serialPorts();
std::unique_ptr<Transport> connectBLE(const Endpoint&, const Cancel&, Report);
std::unique_ptr<Transport> connectStream(const Endpoint&, const Cancel&);
}
