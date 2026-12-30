#include "Transport.h"
#include <SerialPort.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <termios.h>
#include <cstring>

namespace mesh {
std::vector<Endpoint> serialPorts()
{
	BSerialPort serial;
	std::vector<Endpoint> ports;
	auto count = serial.CountDevices();
	for (int32 i = 0; i < count; ++i) {
		char name[256];
		if (serial.GetDeviceName(i, name, sizeof(name)) == B_OK)
			ports.push_back({ Endpoint::USB, name, name });
	}
	return ports;
}

struct Stream : Transport {
	const Cancel& stop;
	BSerialPort serial;
	bool usb = false;
	int fd = -1;
	Decoder decoder;

	explicit Stream(const Cancel& cancel)
	    : stop(cancel)
	{
	}
	~Stream()
	{
		if (fd >= 0 && !usb)
			close(fd);
	}

	bool wait(short mode, int ms)
	{
		if (stop)
			throw Error("Disconnected");
		pollfd p { fd, mode, 0 };
		int ready = poll(&p, 1, ms);
		if (ready < 0 && errno == EINTR)
			return false;
		if (ready < 0 || (ready && !(p.revents & mode)))
			throw Error("Connection lost");
		return ready;
	}

	void open(const Endpoint& ep)
	{
		if (ep.kind == Endpoint::USB) {
			usb = true;
			fd = serial.Open(ep.address.c_str());
			if (fd < 0)
				throw Error(string("Cannot open serial port. ") + strerror(fd));
			serial.SetFlowControl(B_NOFLOW_CONTROL);
			serial.SetDataBits(B_DATA_BITS_8);
			serial.SetParityMode(B_NO_PARITY);
			serial.SetStopBits(B_STOP_BITS_1);
			serial.SetDataRate(B_115200_BPS);
			serial.SetDTR(true);
			serial.SetBlocking(false);
			// MeshCore frames contain arbitrary bytes, including CR and LF.
			termios raw;
			if (tcgetattr(fd, &raw) != 0)
				throw Error("Cannot read serial settings");
			raw.c_iflag = 0;
			raw.c_oflag = 0;
			raw.c_lflag = 0;
			raw.c_cflag |= CREAD;
			if (tcsetattr(fd, TCSANOW, &raw) != 0)
				throw Error("Cannot set raw serial mode");
			snooze(500000);
			return;
		}
		addrinfo hints { }, *list = nullptr;
		hints.ai_socktype = SOCK_STREAM;
		if (ep.address.empty()
		    || getaddrinfo(ep.address.c_str(), std::to_string(ep.port).c_str(), &hints, &list))
			throw Error("Check the companion host name or IP address.");
		std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(list, freeaddrinfo);
		for (auto a = list; a && !stop; a = a->ai_next) {
			fd = socket(a->ai_family, SOCK_STREAM, 0);
			if (fd < 0)
				continue;
			fcntl(fd, F_SETFL, O_NONBLOCK);
			if (connect(fd, a->ai_addr, a->ai_addrlen) == 0)
				return;
			if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
				for (int i = 0; i < 50 && !stop; i++) {
					pollfd p { fd, POLLOUT, 0 };
					if (poll(&p, 1, 100) <= 0)
						continue;
					int err = -1;
					socklen_t len = sizeof(err);
					if (!getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) && !err)
						return;
					break;
				}
			}
			close(fd);
			fd = -1;
		}
		throw Error("Cannot reach companion. Check the address and port.");
	}

	void send(const Bytes& payload) override
	{
		auto b = frame(payload);
		for (size_t p = 0; p < b.size();) {
			if (!wait(POLLOUT, 2000))
				throw Error("Write timed out");
			ssize_t n = ::write(fd, b.data() + p, b.size() - p);
			if (n <= 0)
				throw Error("Cannot write to radio");
			p += n;
		}
	}

	Bytes receive(int ms) override
	{
		auto b = decoder.next();
		if (!b.empty() || !wait(POLLIN, ms))
			return b;
		uint8_t data[1024];
		ssize_t n = ::read(fd, data, sizeof(data));
		if (n < 0 && (errno == EAGAIN || errno == EINTR))
			return { };
		if (n <= 0)
			throw Error("Radio disconnected");
		decoder.buffer.insert(decoder.buffer.end(), data, data + n);
		return decoder.next();
	}
};

std::unique_ptr<Transport> connectStream(const Endpoint& ep, const Cancel& stop)
{
	auto stream = std::make_unique<Stream>(stop);
	stream->open(ep);
	return stream;
}
}
