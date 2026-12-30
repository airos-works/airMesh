#include "Gatt.h"
#include <cstring>

namespace mesh {
static bool uart(const Bytes& b, size_t p, int id)
{
	const uint8_t uuid[] = { 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5,
		uint8_t(id), 0, 0x40, 0x6e };
	return p + 16 <= b.size() && memcmp(b.data() + p, uuid, 16) == 0;
}

void Advertisement::parse(const Bytes& b)
{
	for (size_t i = 0; i < b.size() && b[i] && i + b[i] < b.size(); i += b[i] + 1) {
		int type = b[i + 1];
		if (type == 9 || (type == 8 && name.empty()))
			name = text(b, i + 2, b[i] - 1);
		if (type == 6 || type == 7) {
			for (size_t p = i + 2; p + 16 <= i + b[i] + 1; p += 16)
				uart |= mesh::uart(b, p, 1);
		}
	}
}

void Gatt::write(uint16_t handle, const Bytes& value)
{
	Bytes request { 0x12 };
	put(request, handle, 2);
	request.insert(request.end(), value.begin(), value.end());
	if (exchange(request) != Bytes { 0x13 })
		throw Error("Radio refused Bluetooth write. Check pairing.");
}

void Gatt::subscribe()
{
	// Read By Group Type, Read By Type, then Find Information. A different
	// UUID width starts a new ATT page. Never assume fixed attribute handles.
	auto browse = [&](int first, int last, int opcode, int type, auto visit) {
		while (first <= last) {
			Bytes q { uint8_t(opcode) };
			put(q, first, 2);
			put(q, last, 2);
			if (type)
				put(q, type, 2);
			auto b = exchange(q);
			if (b.size() == 5 && b[0] == 1 && b[1] == opcode && b[4] == 10)
				break;
			if (b.size() < 3 || b[0] != opcode + 1)
				throw Error("GATT discovery failed. Check pairing.");
			size_t width = type ? b[1] : b[1] == 1 ? 4 : b[1] == 2 ? 18 : 0;
			if (!width || (b.size() - 2) % width)
				throw Error("Invalid GATT attribute list.");
			for (size_t p = 2; p < b.size(); p += width) {
				int handle = read(b, p, 2);
				if (handle < first || handle > last)
					throw Error("Invalid GATT handle.");
				first = handle + 1;
				if (visit(b, p, width))
					return;
			}
		}
	};
	int first = 0, last = 0;
	browse(1, 65535, 0x10, 0x2800, [&](auto& b, size_t p, int w) {
		if (w != 20 || !uart(b, p + 4, 1))
			return false;
		first = read(b, p, 2);
		last = read(b, p + 2, 2);
		return true;
	});
	if (!first)
		throw Error("No MeshCore UART service. Check the firmware role.");
	int end = last;
	browse(first, last, 8, 0x2803, [&](auto& b, size_t p, int w) {
		if (tx && end == last)
			end = read(b, p, 2) - 1;
		if (w == 21 && uart(b, p + 5, 2) && (b[p + 2] & 8))
			rx = read(b, p + 3, 2);
		if (w == 21 && uart(b, p + 5, 3) && (b[p + 2] & 16))
			tx = read(b, p + 3, 2);
		return false;
	});
	if (!rx || !tx || tx >= end)
		throw Error("Missing UART characteristics.");
	browse(tx + 1, end, 4, 0, [&](auto& b, size_t p, int w) {
		if (w != 4 || read(b, p + 2, 2) != 0x2902)
			return false;
		cccd = read(b, p, 2);
		return true;
	});
	if (!cccd)
		throw Error("Missing notification descriptor.");
	write(cccd, { 1, 0 });
}
}
