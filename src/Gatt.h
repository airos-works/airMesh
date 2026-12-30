#pragma once
#include "Mesh.h"

namespace mesh {
struct Advertisement {
	bool uart = false;
	string name;
	void parse(const Bytes& data);
};

// Nordic UART Service. ATT UUIDs and handles are little endian.
struct Gatt {
	std::function<Bytes(const Bytes&)> exchange;
	uint16_t rx = 0, tx = 0, cccd = 0;
	void subscribe();
	void write(uint16_t handle, const Bytes& value);
};
}
